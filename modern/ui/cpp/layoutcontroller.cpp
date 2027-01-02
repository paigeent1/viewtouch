#include <QProcess>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QCoreApplication>
#endif
#include "layoutcontroller.hh"
#include "app/slow_log.hh"
#include <optional>

#include <QGuiApplication>

#include "net/build_info.hh"

#include <QCollator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QDate>
#include <QRegularExpression>
#include <QSaveFile>
#include <climits>
#include <QFontDatabase>
#include <QImage>
#include <QPainter>

#include "app/looks.hh"
#include <QUrl>

#include <QCoreApplication>
#include <QEvent>

#include "core/mfr_coupon.hh"
#include "core/card_swipe.hh"
#include "core/employee.hh"
#include "core/settings.hh"
#include "core/id_card.hh"
#include "core/receipt_ref.hh"
#include "app/menu_import.hh"
#include "layout/menu_screens.hh"
#include "layout/reflow.hh"
#include "layout/schema.hh"
#include "menuprint.hh"
#include "reportexport.hh"
#include "storage/layout_store.hh"

#include <QPointer>

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QSettings>

using namespace Qt::StringLiterals;
using vt::app::Navigator;
using vt::app::PosSession;
using vt::layout::Action;
using vt::layout::Layout;
using vt::layout::ZoneState;

Q_LOGGING_CATEGORY(lcLayout, "vt.layout")

namespace {

// Page id of the first push/replace jump, used to light index tabs.
QString primaryJumpTarget(const Layout &layout, const vt::layout::Zone &zone)
{
    for (const Action &a : zone.actions) {
        if (a.type() != u"jump")
            continue;
        const QString mode = a.data.value(u"mode").toString(u"push"_s);
        if (mode == u"push" || mode == u"replace")
            return layout.resolveTarget(a.data);
    }
    return {};
}

// Qualifier a zone sets ("no", "extra"...), used to light it while pending.
QString qualifierOf(const vt::layout::Zone &zone)
{
    for (const Action &a : zone.actions) {
        if (a.type() == u"qualifier")
            return a.str(u"qualifier");
    }
    return {};
}

QString homePageOf(const Layout &layout)
{
    if (const vt::layout::Page *p = layout.pageByRole(u"login"_s))
        return p->id;
    return layout.pages.isEmpty() ? QString() : layout.pages.first().id;
}

} // namespace

LayoutController::LayoutController(Layout layout, QObject *parent)
    : QObject(parent)
    , layout_(std::move(layout))
    , nav_(layout_)
{
    // The card reader asks the store for its connection token, and says how a card went.
    connect(&cardReader_, &CardReader::needToken, this, [this] {
        if (pos_)
            pos_->requestReaderToken();
        else
            cardReader_.provideToken({}, tr("Not connected to the store."));
    });
    connect(&cardReader_, &CardReader::finished, this, &LayoutController::cardTaken);
    // A card taken offline, once Stripe has it (or declined it): the store records it.
    connect(&cardReader_, &CardReader::forwarded, this, [this](const QVariantMap &r) {
        if (pos_)
            pos_->cardForwarded(r);
    });
    connect(&cardReader_, &CardReader::cancelRequested, this, [this] { if (pos_) pos_->cancelCounterCharge(); });
    connect(&cardReader_, &CardReader::testCardRequested, this, [this](bool decline) {
        if (pos_)
            pos_->presentTestCard(decline);
    });
    updateMealPeriod();
    mealTimer_.setInterval(60 * 1000);
    connect(&mealTimer_, &QTimer::timeout, this, &LayoutController::updateMealPeriod);
    mealTimer_.start();
    idleTimer_.setSingleShot(true);
    connect(&idleTimer_, &QTimer::timeout, this, &LayoutController::idleTimeout);
    sleepTimer_.setSingleShot(true);
    connect(&sleepTimer_, &QTimer::timeout, this, &LayoutController::sleepTimeout);
    if (QCoreApplication::instance())
        QCoreApplication::instance()->installEventFilter(this);
    // The screen turning off and on (a phone put away and taken out again).
    if (auto *gui = qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        connect(gui, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive)
                screenOn();
            else if (state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden)
                screenOff();
        });
    nav_.reset(homePageOf(layout_));
    refresh();
    startScreenSelfCheck();
}

bool LayoutController::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::TouchBegin:
    case QEvent::KeyPress:
    case QEvent::Wheel:
        restartIdle();
        if (!asleep_)   // asleep: the dim layer takes this touch and wakes it
            restartSleep();
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

void LayoutController::restartIdle()
{
    const int minutes = pos_ ? pos_->autoLogoutMinutes() : 0;
    const int ms = idleOverrideMs_ > 0 ? idleOverrideMs_ : minutes * 60 * 1000;
    if (ms <= 0 || !pos_ || !pos_->loggedIn()) {
        idleTimer_.stop();
        return;
    }
    idleTimer_.start(ms);
}

void LayoutController::restartSleep()
{
    const int minutes = pos_ ? pos_->screenSaverMinutes() : 0;
    const int ms = sleepOverrideMs_ > 0 ? sleepOverrideMs_ : minutes * 60 * 1000;
    if (ms <= 0) {
        sleepTimer_.stop();
        return;
    }
    sleepTimer_.start(ms);
}

namespace {
// The Label Utility's window is open on this computer (Linux: a process running vt_label_utility.py
// that isn't one of ViewTouch's own --print-job / --preview-job runs). Typing and clicking there
// isn't seen by ViewTouch, so the screen would go to sleep under it (owner 2026-11-19). Also a report's PDF
// that ViewTouch opened in its own Chromium window (exportReport: chromium --app=file://...): the register
// pulled itself back over it within 2 s, so the PDF flashed and vanished (owner 2026-12-02, BHDAN).
bool labelUtilityOpen()
{
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    const QDir proc(u"/proc"_s);
    const QStringList pids = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &pid : pids) {
        bool num = false;
        pid.toInt(&num);
        if (!num)
            continue;
        QFile f(u"/proc/"_s + pid + u"/cmdline"_s);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QByteArray cmd = f.read(4096);
        if (cmd.contains("vt_label_utility.py") && !cmd.contains("--print-job") && !cmd.contains("--preview-job"))
            return true;
        if (cmd.contains("chromium") && cmd.contains("--app=file://"))
            return true;
    }
#endif
    return false;
}
}   // namespace

void LayoutController::sleepTimeout()
{
    // Screens people watch stay on: kitchen, bar and expo; the kiosk has its own pictures.
    const vt::layout::Page *page = activeLayout().page(pageId());
    const bool watched = page && page->kind == u"kitchen";
    const bool kiosk = pos_ && pos_->selfOrderInfo().value(u"on"_s).toBool();
    if (watched || kiosk || editing() || labelUtilityOpen()) {
        restartSleep();
        return;
    }
    asleep_ = true;
    emit asleepChanged();
}

void LayoutController::wake()
{
    if (!asleep_)
        return;
    asleep_ = false;
    emit asleepChanged();
    restartSleep();
}

void LayoutController::screenOff()
{
    if (!offSince_.isValid())
        offSince_.start();
}

void LayoutController::screenOn()
{
    if (!offSince_.isValid())
        return;
    const qint64 offMs = offSince_.elapsed();
    offSince_.invalidate();
    const int lockAfter = pos_ ? pos_->phoneLockSeconds() : -1;
    if (formFactor_ != u"phone" || lockAfter < 0 || !pos_ || !pos_->loggedIn() || editing())
        return;
    if (offMs < qint64(lockAfter) * 1000)
        return;
    pos_->invoke(u"logout"_s, {});   // their check comes back when they log in
    setStatus(tr("Type your PIN to go on"));
}

bool LayoutController::labelUtilityOpen() const
{
    return QProcess::execute(u"pgrep"_s, {u"-f"_s, u"vt[_-]label[_-]utility"_s}) == 0;
}

void LayoutController::idleTimeout()
{
    // The label utility is open (by its file name or the /usr/local/bin/vt-label-utility launcher): stay logged in.
    if (QProcess::execute(u"pgrep"_s, {u"-f"_s, u"vt[_-]label[_-]utility"_s}) == 0) {
        restartIdle();
        return;
    }
    // Not while a page is being edited (the editor guards its own changes).
    if (!pos_ || !pos_->loggedIn() || editing())
        return;
    pos_->invoke(u"logout"_s, {});
    setStatus(tr("Logged out after no use"));
}

LayoutController::~LayoutController()
{
    delete editor_.data();
}

QString LayoutController::mealPeriodAt(QTime time)
{
    return QString::fromStdString(vt::core::mealPeriodAt(vt::core::defaultMealPeriods(), time.msecsSinceStartOfDay() / 60000));
}

QString LayoutController::mealPeriodAt(const QVariantList &periods, QTime time)
{
    std::vector<vt::core::MealPeriod> list;
    for (const QVariant &v : periods) {
        const QVariantMap m = v.toMap();
        list.push_back({m.value(u"id"_s).toString().toStdString(), {}, m.value(u"start"_s).toInt()});
    }
    return QString::fromStdString(vt::core::mealPeriodAt(list, time.msecsSinceStartOfDay() / 60000));
}

void LayoutController::setMealPeriod(const QString &period)
{
    mealPeriodFixed_ = true;
    nav_.setMealPeriod(period);
    emit mealPeriodChanged();
}

void LayoutController::updateMealPeriod()
{
    if (mealPeriodFixed_)
        return;
    const QTime now = QTime::currentTime();
    const QString before = nav_.mealPeriod();
    nav_.setMealPeriod(pos_ ? mealPeriodAt(pos_->mealPeriods(), now) : mealPeriodAt(now));
    if (nav_.mealPeriod() != before)
        emit mealPeriodChanged();
}

void LayoutController::setStore(vt::storage::LayoutStore *store)
{
    if (!store) {
        saver_ = {};
        return;
    }
    saver_ = [store](const Layout &layout, QString *error) { return store->save(layout, error); };
}

void LayoutController::replaceLayout(Layout layout)
{
    layout_ = std::move(layout);
    emit menuScreensChanged();
    if (lookedLayout_)
        updateTerminalLook();   // the new pages, in this screen's look
    if (editing_) {
        setStatus(tr("Pages were changed on another terminal. Saving your edits will replace them."));
        return;
    }
    nav_.setHome(loginPage());
    ensureCurrentPageExists();
    refresh();
    emit pageChanged();
}

void LayoutController::setPos(PosSession *pos)
{
    if (pos_ == pos)
        return;
    if (pos_)
        disconnect(pos_, nullptr, this, nullptr);
    pos_ = pos;
    if (pos_) {
        connect(pos_, &PosSession::notice, this, &LayoutController::setStatus);
        connect(pos_, &PosSession::onlineChanged, this, &LayoutController::sendUnsentCards);
        connect(pos_, &PosSession::loggedInChanged, this, &LayoutController::onLoggedInChanged);
        connect(pos_, &PosSession::checkClosed, this, [this] { navigate(Navigator::Mode::Home); });
        // ITEM RETURN left the sale owing the customer: from the Retail screen to Pay (the page its
        // SUB TOTAL (PAY) key opens), to give the refund there (owner 2026-11-22).
        connect(pos_, &PosSession::refundToGive, this, [this] {
            const vt::layout::Page *here = currentPage();
            if (editing() || !here || retailPage().isEmpty() || here->id != retailPage())
                return;
            const QString settle = activeLayout().page(u"settle"_s) ? u"settle"_s : rolePage(u"settle"_s);
            if (!settle.isEmpty())
                navigate(Navigator::Mode::Push, settle);
        });
        connect(pos_, &PosSession::qualifierChanged, this, &LayoutController::refresh);
        connect(pos_, &PosSession::adminChanged, this, [this] {
            vt::app::SlowLog::markCurrent(u"refresh"_s);   // (a slow save's line: this screen's own part)
            cardReader_.setKind(pos_->terminalCardReader());   // Manager -> Terminals: this screen's reader
            applyCustomerDisplay();   // Manager -> Terminals: the guest's screen on the second HDMI
            if (pos_->terminalLook() != lookedId_)
                updateTerminalLook();   // Manager -> Terminals: this screen's look
            restAtLoginPage();      // a terminal just set to (or from) Time Clock
            followFloorPlan();      // a manager chose tonight's floor plan
            installStoreFonts();   // before pages and font lists look for them
            updateMealPeriod();
            updateFormFactor();
            if (!asleep_)
                restartSleep();   // the setting may have changed
            refresh();   // sold-out marks
            if (editor_)
                editor_->setMealPeriods(pos_->mealPeriods());
            vt::app::SlowLog::markCurrent(u"screen pages"_s);
        });
        // Whoever is editing must stay allowed to: logging out, being
        // deactivated or losing the role closes the editor (unsaved edits
        // are dropped, as in the legacy system).
        connect(pos_, &PosSession::sessionChanged, this, [this] {
            if (pos_->terminalLook() != lookedId_)
                updateTerminalLook();   // someone with their own look logged in, or out
            cardReader_.setCounter(pos_->counterCharge());   // a reader beside the screen, at work
            // The connection token the reader asked for.
            const QVariantMap token = pos_->readerToken();
            if (const int seq = token.value(u"seq"_s).toInt(); seq > readerTokenSeq_) {
                readerTokenSeq_ = seq;
                cardReader_.provideToken(token.value(u"token"_s).toString(), token.value(u"error"_s).toString());
            }
            if (editing_ && !pos_->can(QString::fromLatin1(vt::core::perm::EditLayout))) {
                leaveEditMode(false);
                setStatus(tr("Edit mode closed: the page editor needs a manager logged in."));
            }
        });
    }
    cardReader_.setKind(pos_ ? pos_->terminalCardReader() : QString());
    loadUnsentCards();   // left from before the app last closed
    sendUnsentCards();
    updateMealPeriod();
    updateFormFactor();
    emit posChanged();
    refresh();
    installStoreFonts();
    restartSleep();
    restAtLoginPage();   // a Time Clock terminal starts on its page
    updateTerminalLook();
}

void LayoutController::call(const QString &method, const QVariantList &args,
                            std::function<void(const QVariant &)> then)
{
    ++pending_;
    if (pending_ == 1)
        emit busyChanged();
    // QPointer: a remote reply may arrive after this controller is gone.
    QPointer<LayoutController> self(this);
    pos_->invoke(method, args, [self, then = std::move(then)](const QVariant &result) {
        if (!self)
            return;
        if (--self->pending_ == 0)
            emit self->busyChanged();
        if (then)
            then(result);
    });
}

void LayoutController::restAtLoginPage()
{
    // Logged out and resting on the login or Time Clock page: the one this terminal uses.
    if (!pos_ || pos_->loggedIn() || editing())
        return;
    // Only toward the Time Clock (a terminal set to it, resting on the login
    // page); someone who opened the Time Clock from the login page stays there.
    const QString want = loginPage();
    const vt::layout::Page *here = currentPage();
    const vt::layout::Page *target = activeLayout().page(want);
    if (!here || !target || here->id == want || target->role != u"timeClock" || here->role != u"login")
        return;
    nav_.reset(want);
    refresh();
    emit pageChanged();
}

QString LayoutController::loginPage() const
{
    // A Time Clock terminal (Manager -> Terminals): its page is where it rests.
    if (timeClockScreen_ || (pos_ && pos_->screenMode() == u"timeClock"))
        if (const vt::layout::Page *p = activeLayout().pageByRole(u"timeClock"_s))
            return p->id;
    return homePageOf(activeLayout());
}

QVariantList LayoutController::pageChoices(const QString &only) const
{
    const auto floor = [](const vt::layout::Page &p) {
        return p.variantOf.isEmpty()
            && (p.kind == u"tables" || std::ranges::any_of(p.zones, [](const vt::layout::Zone &z) {
                    // tables, or the seating screen (not Move Check's panel of plans)
                    return z.kind == u"table" || z.kind == u"tableMap" || z.kind == u"hostStand";
                }));
    };
    QVariantList out{QVariantMap{{u"value"_s, QString()}, {u"text"_s, QString()}}};
    for (const vt::layout::Page &p : activeLayout().pages)
        // "start": what a device may start on: floor plans, Open Checks, menus, tabs, deliveries.
        if (p.kind != u"template" && p.kind != u"library" && (only != u"floor" || floor(p))
            && (only != u"floorPlan" || (p.kind == u"tables" && p.variantOf.isEmpty()))
            && (only != u"start" || (p.variantOf.isEmpty() && (floor(p) || p.kind == u"items" || p.role == u"checkList"
                                                               || p.id == u"tabs" || p.id == u"deliveries" || p.id == u"retail-entry"))))
            out.append(QVariantMap{{u"value"_s, p.id}, {u"text"_s, p.name}});
    return out;
}

QString LayoutController::rolePage(const QString &role) const
{
    const vt::layout::Page *p = activeLayout().pageByRole(role);
    return p ? p->id : QString();
}

namespace {
// A floor plan a store can choose for tonight: a Tables page, not a phone or tablet version of one.
bool choosableFloorPlan(const vt::layout::Page &p)
{
    return p.kind == u"tables" && p.variantOf.isEmpty();
}
} // namespace

QString LayoutController::floorHome() const
{
    if (pos_) {
        const QString chosen = pos_->storeFloorPlan();
        // Deleted (or no longer a floor plan): the usual one, without a word.
        if (const vt::layout::Page *p = chosen.isEmpty() ? nullptr : activeLayout().page(chosen);
            p && choosableFloorPlan(*p))
            return p->id;
    }
    return rolePage(u"tables"_s);
}

QVariantList LayoutController::floorPlanChoices() const
{
    const QString usual = rolePage(u"tables"_s);
    const QString now = floorHome();
    QVariantList out{QVariantMap{{u"value"_s, QString()}, {u"text"_s, tr("Normal (as built)")}, {u"current"_s, now == usual}}};
    QVariantList plans;
    for (const vt::layout::Page &p : activeLayout().pages)
        if (choosableFloorPlan(p) && p.id != usual)   // the usual one is "Normal (as built)"
            plans.append(QVariantMap{{u"value"_s, p.id}, {u"text"_s, p.name.isEmpty() ? p.id : p.name},
                                     {u"current"_s, p.id == now}});
    QCollator byName;
    byName.setNumericMode(true);
    byName.setCaseSensitivity(Qt::CaseInsensitive);
    std::ranges::stable_sort(plans, [&](const QVariant &a, const QVariant &b) {
        return byName.compare(a.toMap().value(u"text"_s).toString(), b.toMap().value(u"text"_s).toString()) < 0;
    });
    return out + plans;
}

void LayoutController::chooseFloorPlan(const QString &pageId)
{
    if (!pos_)
        return closeFloorChooser();
    // The usual page itself is "Normal": the setting goes back to empty.
    const QString value = pageId == rolePage(u"tables"_s) ? QString() : pageId;
    floorChosenHere_ = true;   // this screen, resting on the old plan, shows the new one at once
    call(u"setFloorPlan"_s, {value}, [this](const QVariant &ok) {
        if (ok.toBool())
            closeFloorChooser();
        else
            floorChosenHere_ = false;
    });
}

void LayoutController::closeQuickLabel()
{
    if (!quickLabelOpen_)
        return;
    quickLabelOpen_ = false;
    emit quickLabelChanged();
}

bool LayoutController::pageHasTimes() const
{
    for (const Layout::PlacedZone &pz : shown().zones)
        for (const Action &a : pz.zone->actions)
            if (a.str(u"type") == u"command" && a.str(u"name") == u"times")
                return true;
    return false;
}

void LayoutController::openDutySheet(const QString &which)
{
    if (dutySheet_ == which)
        return;
    dutySheet_ = which;
    emit dutySheetChanged();
}

void LayoutController::closeTvPad()
{
    if (!tvPadOpen_)
        return;
    tvPadOpen_ = false;
    emit tvPadChanged();
}

bool LayoutController::tvPadTune(const QString &digits)
{
    static const QRegularExpression channel(u"^[0-9]{1,%1}$"_s.arg(kTvPadDigits));
    const QString typed = digits.trimmed();
    if (!tvPadOpen_)
        return false;
    if (!channel.match(typed).hasMatch()) {
        setStatus(typed.isEmpty() ? tr("Type the channel number first.")
                                  : tr("A channel is 1 to %1 digits.").arg(kTvPadDigits));
        return false;
    }
    const QString box = tvPadBox_;
    closeTvPad();
    // The channel buttons' own command: on a tablet it goes to the main computer, which works the TV.
    QVariantMap args{{u"box"_s, box}, {u"op"_s, u"tune"_s}, {u"val"_s, typed}};
    if (!tvPadIp_.isEmpty())
        args.insert(u"ip"_s, tvPadIp_);
    if (!tvPadKind_.isEmpty())
        args.insert(u"kind"_s, tvPadKind_);
    command(u"directv"_s, args);
    return true;
}

QString LayoutController::tvChannelName(const QString &digits) const
{
    // The DIRECTV pages' channels (seed/pages/directv-tune-*.json; vt-directv's CHANNELS).
    static const QHash<QString, QString> names = {
        {u"206"_s, u"ESPN"_s}, {u"209"_s, u"ESPN2"_s}, {u"219"_s, u"FS1"_s}, {u"212"_s, u"NFL Net"_s},
        {u"213"_s, u"MLB Net"_s}, {u"216"_s, u"NBA TV"_s}, {u"215"_s, u"NHL Net"_s}, {u"221"_s, u"CBS Sports"_s},
        {u"631"_s, u"YES Net"_s}, {u"639"_s, u"SNY"_s}, {u"634"_s, u"MSG"_s}, {u"628"_s, u"NESN"_s},
        {u"245"_s, u"TNT"_s}, {u"247"_s, u"TBS"_s}, {u"242"_s, u"USA"_s}, {u"218"_s, u"Golf"_s},
        {u"703"_s, u"RedZone"_s}, {u"610"_s, u"BTN"_s}, {u"202"_s, u"CNN"_s}, {u"360"_s, u"Fox News"_s},
    };
    return names.value(digits.trimmed());
}

void LayoutController::closeFloorChooser()
{
    if (!floorChooserOpen_)
        return;
    floorChooserOpen_ = false;
    emit floorChooserChanged();
}

void LayoutController::followFloorPlan()
{
    // Only a screen whose home is the floor plan: its own start page (the patio handheld, a job's) stays.
    // Nobody's screen changes under them: the new plan shows when they next go home.
    if (!pos_ || !pos_->loggedIn() || editing() || floorHomeId_.isEmpty() || nav_.home() != floorHomeId_)
        return;
    const QString floor = floorHome();
    if (floor.isEmpty() || floor == floorHomeId_)
        return;
    const bool onOld = nav_.current() == floorHomeId_;
    nav_.setHome(floor);
    floorHomeId_ = floor;
    // The manager who chose it, on the old plan with no check open: the new one now.
    if (std::exchange(floorChosenHere_, false) && onOld && !pos_->hasCheck())
        navigate(Navigator::Mode::Home);
}

void LayoutController::onLoggedInChanged(bool loggedIn)
{
    restartIdle();
    // A new store: the setup guide, for the first manager in, until it's finished.
    if (!loggedIn) {
        closeSetup();
        answerPrintAsk(0);
        closePdfView();   // a report isn't left on the sign-in screen
    } else if (pos_ && !editing() && pos_->can(QString::fromLatin1(vt::core::perm::Manager))
             && !pos_->setupInfo().value(u"done"_s).toBool())
        openSetup();
    // Logged in, "home" is their start page (theirs, or their job's), else the
    // floor (tables); logged out, it is the login page.
    const QString login = loginPage();
    // The floor: tonight's floor plan (Manager -> Choose Floor Plan), else the usual one.
    QString tables = floorHome();
    floorHomeId_ = tables;
    const QVariantMap prefs = pos_ ? pos_->userPrefs() : QVariantMap();
    if (const QString start = prefs.value(u"startPage"_s).toString();
        loggedIn && !start.isEmpty() && activeLayout().page(start))
        tables = start;
    // No Start screen for this terminal (Manager -> Terminals): back to the mode this screen was in
    // (Retail Mode after a timeout stays Retail Mode).
    if (loggedIn && retailMode_ && !prefs.value(u"deviceStart"_s).toBool() && !retailPage().isEmpty())
        tables = retailPage();
    const QString home = loggedIn && !tables.isEmpty() ? tables : login;
    nav_.reset(home);
    if (editing_ && editor_)
        editor_->setPageId(nav_.current());
    noteMode();
    refresh();
    emit pageChanged();
    // Back to the check they had open (Switch User): its order screen; a retail sale stays on the
    // Retail register, which shows it.
    const bool retailSale = home == retailPage() && pos_ && pos_->checkInfo().value(u"type"_s).toString() == u"quick";
    if (loggedIn && pos_ && pos_->hasCheck() && !editing() && !retailSale)
        navigate(Navigator::Mode::Index, {});
    // Opened for one thing (--after-login): there, once.
    if (loggedIn && !afterLogin_.isEmpty() && !editing()) {
        const QString page = std::exchange(afterLogin_, QString());
        if (page == u"setup")
            openSetup();
        else
            navigate(Navigator::Mode::Push, page);
    }
}

bool LayoutController::mayOpen(const QString &pageId)
{
    if (!pos_ || editing())
        return true;
    const vt::layout::Page *p = activeLayout().page(pageId);
    if (!p)
        return false;
    if (p->permission == u"public")
        return true;   // e.g. kitchen displays that nobody logs in to
    if (!pos_->loggedIn() && p->role != u"login") {
        setStatus(tr("Log in first."));
        return false;
    }
    // End of Day also opens for someone who may only close the day (the page asks for a manager).
    if (pageId == u"end-of-day" && pos_->can(u"day.close"_s))
        return true;
    if (!p->permission.isEmpty() && !pos_->can(p->permission)) {
        setStatus(tr("%1 cannot open %2.").arg(pos_->userName(), p->name));
        return false;
    }
    return true;
}

void LayoutController::selectTable(const QString &label)
{
    if (!pos_ || editing() || busy())
        return;
    call(u"selectTable"_s, {label}, [this](const QVariant &result) {
        switch (result.toInt()) {
        case PosSession::TableOpened:
            navigate(Navigator::Mode::Index);
            break;
        case PosSession::TableNeedsGuests:
            if (const QString page = rolePage(u"guestCount"_s); !page.isEmpty()) {
                navigate(Navigator::Mode::Push, page);
            } else {
                call(u"startCheck"_s, {u"dineIn"_s}, [this](const QVariant &ok) {
                    if (ok.toBool())
                        navigate(Navigator::Mode::Index);
                });
            }
            break;
        case PosSession::TableChooseCheck:
            // Several checks at the table: pick one from the (filtered) list.
            if (const QString page = rolePage(u"checkList"_s); !page.isEmpty())
                navigate(Navigator::Mode::Push, page);
            break;
        default:
            break;
        }
    });
}

void LayoutController::payTable(const QString &label)
{
    if (!pos_ || editing() || busy())
        return;
    call(u"selectTable"_s, {label}, [this, label](const QVariant &result) {
        switch (result.toInt()) {
        case PosSession::TableOpened:
            if (const QString settle = rolePage(u"settle"_s); !settle.isEmpty())
                navigate(Navigator::Mode::Push, settle);
            else
                navigate(Navigator::Mode::Index);
            break;
        case PosSession::TableChooseCheck:
            if (const QString page = rolePage(u"checkList"_s); !page.isEmpty())
                navigate(Navigator::Mode::Push, page);
            break;
        case PosSession::TableNeedsGuests:
            setStatus(tr("No check at %1.").arg(label));
            break;
        default:
            break;
        }
    });
}

void LayoutController::openCheck(qint64 checkId)
{
    if (!pos_ || editing() || busy())
        return;
    call(u"openCheck"_s, {checkId}, [this](const QVariant &ok) {
        if (ok.toBool()) {
            if (nav_.previous() == u"retail-entry"_s) goBack();
            else navigate(Navigator::Mode::Index);
        }
    });
}

void LayoutController::login()
{
    if (pos_ && !editing())
        call(u"login"_s, {}, {});   // navigation follows loggedInChanged
}

bool LayoutController::requestEditMode()
{
    if (pos_ && !pos_->can(QString::fromLatin1(vt::core::perm::EditLayout))) {
        setStatus(pos_->loggedIn() ? tr("%1 may not edit pages.").arg(pos_->userName())
                                   : tr("Log in as a manager to edit pages."));
        return false;
    }
    // A phone (a handheld) shows pages; they're made on a bigger screen,
    // and reach the phones as soon as they're saved there.
    if (formFactor_ == u"phone") {
        setStatus(tr("Edit pages on a bigger screen (the main register or a tablet); phones show the changes right away."));
        return false;
    }
    enterEditMode();
    return true;
}

namespace {
QList<vt::app::Look> allLooks(vt::app::PosSession *pos);
}

const Layout &LayoutController::activeLayout() const
{
    if (editing_ && editor_)
        return editor_->layout();
    return lookedLayout_ ? *lookedLayout_ : layout_;
}

void LayoutController::updateTerminalLook()
{
    const QString id = pos_ ? pos_->terminalLook() : QString();
    std::optional<Layout> next;
    if (!id.isEmpty()) {
        const QList<vt::app::Look> looks = allLooks(pos_);
        if (const auto it = std::ranges::find_if(looks, [&](const vt::app::Look &l) { return l.id == id; }); it != looks.end()) {
            next = layout_;
            vt::app::applyLook(next->theme, *it);
        }
    }
    const bool was = lookedLayout_.has_value();
    lookedLayout_ = std::move(next);
    lookedId_ = id;
    if (was || lookedLayout_) {
        refresh();
        emit pageChanged();
    }
}

QString LayoutController::pageName() const
{
    const auto *p = currentPage();
    return p ? p->name : QString();
}

QString LayoutController::pageKind() const
{
    const auto *p = currentPage();
    return p ? p->kind : QString();
}

QSize LayoutController::canvasSize() const
{
    return shown().canvas;
}

// --- screens of different sizes ----------------------------------------------------

LayoutController::Shown LayoutController::shown() const
{
    const Layout &l = activeLayout();
    const QString id = nav_.current();
    const vt::layout::Page *page = l.page(id);
    Shown s{id, page ? page->canvas : QSize(1920, 1080), {}, {}};
    // The editor always works on the page as designed.
    if (page && formFactor_ == u"phone" && !editing() && page->variantOf.isEmpty()) {
        vt::layout::PhoneView v = vt::layout::phoneView(l, id);
        return {v.pageId, v.canvas, std::move(v.zones), std::move(v.moved)};
    }
    s.zones = l.effectiveZones(id);
    return s;
}

void LayoutController::setFormFactorOverride(const QString &formFactor)
{
    if (formFactor == u"timeClock") {   // not a page size: where it rests
        timeClockScreen_ = true;
        restAtLoginPage();
        return;
    }
    formFactorOverride_ = formFactor == u"auto" ? QString() : formFactor;
    updateFormFactor();
}

void LayoutController::setAutoFormFactor(bool on)
{
    autoFormFactor_ = on;
    updateFormFactor();
}

void LayoutController::windowResized(qreal width, qreal height)
{
    phoneSizedWindow_ = width > 0 && height > 0 && std::min(width, height) < 600;
    updateFormFactor();
}

void LayoutController::updateFormFactor()
{
    QString mode = formFactorOverride_;
    if (mode.isEmpty() && pos_)
        mode = pos_->screenMode();   // Manager -> Terminals
    if (mode != u"phone" && mode != u"standard")
        mode = autoFormFactor_ && phoneSizedWindow_ ? u"phone"_s : u"standard"_s;
    if (mode == formFactor_)
        return;
    formFactor_ = mode;
    emit formFactorChanged();
    refresh();
    emit pageChanged();
}

void LayoutController::exportReport(const QVariantMap &report, const QString &format)
{
    const QString dir = exportDir_.isEmpty() ? QDir::home().filePath(u"ViewTouch Exports"_s) : exportDir_;
    QString error;
    const QString file = format == u"pdf" ? exportReportPdf(report, dir, &error) : exportReportCsv(report, dir, &error);
    setStatus(file.isEmpty() ? tr("Could not save the report: %1").arg(error) : tr("Saved to %1").arg(file));
    if (!file.isEmpty() && format == u"pdf") {
        // A copy on the Pi's desktop, and shown here by ViewTouch itself. Not in a Chromium window: one left
        // open with the register over it stopped the touches (BHDAN 2026-12-22, twice).
        const QDir home = QDir::home();
        if (home.exists(u"Desktop"_s) && home.mkpath(u"Desktop/Reports"_s)) {
            const QString copy = home.filePath(u"Desktop/Reports/"_s + QFileInfo(file).fileName());
            QFile::remove(copy);
            QFile::copy(file, copy);
        }
        showPdf(file, report.value(u"title"_s).toString(), report.value(u"id"_s) == u"eod"_s);
    }
}

void LayoutController::showPdf(const QString &file, const QString &title, bool bothSides)
{
#if QT_CONFIG(process)
    const QString tool = QStandardPaths::findExecutable(u"pdftoppm"_s);
    if (tool.isEmpty())
        return;   // a tablet: saved, as before
    const auto dir = std::make_shared<QTemporaryDir>();
    if (!dir->isValid())
        return;
    pdfPages_ = dir;
    pdfView_ = {{u"file"_s, file}, {u"title"_s, title}, {u"pages"_s, QStringList()}, {u"bothSides"_s, bothSides}};
    emit pdfViewChanged();
    auto *p = new QProcess(this);   // away from the screen: it goes on answering
    const auto done = [this, p, dir](bool ok) {
        p->deleteLater();
        if (pdfPages_ != dir)
            return;   // closed, or another report since
        QStringList pages;
        for (const QFileInfo &f : QDir(dir->path()).entryInfoList({u"page*.jpg"_s}, QDir::Files, QDir::Name))
            pages << QUrl::fromLocalFile(f.filePath()).toString();
        if (ok && !pages.isEmpty())
            pdfView_.insert(u"pages"_s, pages);
        else
            pdfView_.insert(u"error"_s, tr("The PDF was saved, but it couldn't be shown here."));
        emit pdfViewChanged();
    };
    connect(p, &QProcess::finished, this, [done](int code, QProcess::ExitStatus status) {
        done(status == QProcess::NormalExit && code == 0);
    });
    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)   // the others end in finished()
            done(false);
    });
    p->start(tool, {u"-r"_s, u"130"_s, u"-jpeg"_s, file, dir->filePath(u"page"_s)});
#else
    Q_UNUSED(file)
    Q_UNUSED(title)
    Q_UNUSED(bothSides)
#endif
}

void LayoutController::closePdfView()
{
    if (pdfView_.isEmpty())
        return;
    pdfView_.clear();
    pdfPages_.reset();
    emit pdfViewChanged();
}

void LayoutController::printPdfView()
{
    QFile f(pdfView_.value(u"file"_s).toString());
    if (!pos_ || !f.open(QIODevice::ReadOnly))
        return;
    const QString title = pdfView_.value(u"title"_s).toString();
    printAsking(u"printPdfPages"_s, {QString::fromLatin1(f.readAll().toBase64()), title}, title,
                pdfView_.value(u"bothSides"_s).toBool() ? 2 : 1, false);
}

void LayoutController::printReport(const QString &id, double dayId, const QString &title)
{
    printAsking(u"printReport"_s, {id, qint64(dayId)}, title, id == u"eod" ? 2 : 1, false);
}

void LayoutController::printArchive(double seq, const QString &title)
{
    printAsking(u"printEodArchive"_s, {qint64(seq)}, title, 2, true);
}

void LayoutController::printAsking(const QString &method, const QVariantList &args, const QString &title, int usual,
                                   bool archive)
{
    if (!pos_)
        return;
    call(u"reportPrinterInfo"_s, {archive}, [this, method, args, title, usual](const QVariant &r) {
        const QVariantMap printer = r.toMap();
        if (!printer.value(u"fullPage"_s).toBool()) {   // a receipt printer: nothing to ask
            pos_->invoke(method, args);
            return;
        }
        printMethod_ = method;
        printArgs_ = args;
        printAsk_ = {{u"title"_s, title}, {u"printer"_s, printer.value(u"name"_s)}, {u"sides"_s, usual}};
        emit printAskChanged();
    });
}

void LayoutController::answerPrintAsk(int sides)
{
    if (printAsk_.isEmpty())
        return;
    printAsk_.clear();
    emit printAskChanged();
    if (pos_ && (sides == 1 || sides == 2))
        pos_->invoke(printMethod_, QVariantList(printArgs_) << sides);
    printArgs_.clear();
}

namespace {

MenuPrint menuToPrint(const PosSession &pos, const QVariantMap &o)
{
    MenuPrint m;
    m.title = o.value(u"title"_s, pos.storeName()).toString();
    m.subtitle = o.value(u"subtitle"_s).toString();
    m.columns = o.value(u"columns"_s, 2).toInt();
    m.pictures = o.value(u"pictures"_s, true).toBool();
    m.descriptions = o.value(u"descriptions"_s, true).toBool();
    m.page = QPageSize(o.value(u"paper"_s).toString() == u"a4" ? QPageSize::A4 : QPageSize::Letter);
    const QStringList only = o.value(u"categories"_s).toStringList();
    const bool soldOut = o.value(u"soldOut"_s, false).toBool();
    const QVariantList items = pos.menuItems();
    for (const QVariant &cv : pos.menuCategories()) {
        const QVariantMap c = cv.toMap();
        const QString id = c.value(u"id"_s).toString();
        if (!only.isEmpty() && !only.contains(id))
            continue;
        MenuPrintCategory cat;
        cat.name = c.value(u"name"_s).toString();
        cat.color = QColor(c.value(u"color"_s).toString());
        for (const QVariant &iv : items) {
            const QVariantMap i = iv.toMap();
            if (i.value(u"family"_s).toString() != id || i.value(u"modifier"_s).toBool())
                continue;
            if (!soldOut && !i.value(u"availableSet"_s, true).toBool())
                continue;
            MenuPrintItem item;
            item.name = i.value(u"name"_s).toString();
            item.description = i.value(u"description"_s).toString();
            item.section = i.value(u"section"_s).toString();
            const QVariantList sizes = i.value(u"sizes"_s).toList();
            for (const QVariant &sv : sizes) {
                const QVariantMap sz = sv.toMap();
                item.sizes << sz.value(u"name"_s).toString() + u" "_s + sz.value(u"priceText"_s).toString();
            }
            if (sizes.isEmpty() && i.value(u"priceValue"_s).toDouble() > 0) {   // free (water): no price
                item.price = i.value(u"regularPrice"_s).toString();
                if (i.value(u"byWeight"_s).toBool())
                    item.price += u" / "_s + i.value(u"unit"_s).toString();
            }
            if (m.pictures) {
                // A picture of its own (not an emoji drawn for it: those are for buttons).
                const QString ref = i.value(u"image"_s).toString();
                const QUrl url(pos.imageUrl(ref));
                if (!ref.isEmpty() && !ref.startsWith(u"store:emoji-"_s))
                    item.picture = QImage(url.isLocalFile() ? url.toLocalFile()
                                          : url.scheme() == u"qrc" ? u":"_s + url.path() : QString());
            }
            cat.items << item;
        }
        if (!cat.items.isEmpty())
            m.categories << cat;
    }
    return m;
}

} // namespace

QString LayoutController::printMenu(const QVariantMap &options)
{
    if (!pos_)
        return {};
    const QString dir = exportDir_.isEmpty() ? QDir::home().filePath(u"ViewTouch Exports"_s) : exportDir_;
    if (!QDir().mkpath(dir)) {
        setStatus(tr("Could not save the menu: %1").arg(tr("Cannot create %1").arg(dir)));
        return {};
    }
    const QString file = QDir(dir).filePath(u"menu-%1.pdf"_s.arg(QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss"_s)));
    QString error;
    if (!exportMenuPdf(menuToPrint(*pos_, options), file, &error)) {
        setStatus(tr("Could not save the menu: %1").arg(error));
        return {};
    }
    setStatus(tr("Saved to %1").arg(file));
    return file;
}

QString LayoutController::menuPreview(const QVariantMap &options, int width)
{
    if (!pos_)
        return {};
    const QImage img = ::menuPreview(menuToPrint(*pos_, options), std::clamp(width, 100, 2000));
    // A new name each time, so the screen shows the new one.
    static int serial = 0;
    const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(u"viewtouch-menu-preview"_s);
    QDir().mkpath(dir);
    const QString mine = u"page-%1-"_s.arg(QCoreApplication::applicationPid());
    for (const QString &old : QDir(dir).entryList({mine + u"*.png"_s}, QDir::Files))
        QFile::remove(QDir(dir).filePath(old));
    const QString file = QDir(dir).filePath(mine + QString::number(++serial) + u".png"_s);
    if (!img.save(file))
        return {};
    return QUrl::fromLocalFile(file).toString();
}

int LayoutController::menuPages(const QVariantMap &options)
{
    return pos_ ? menuPageCount(menuToPrint(*pos_, options)) : 0;
}

void LayoutController::chooseLine(qint64 lineId)
{
    if (!pos_ || busy())
        return;
    call(u"chooseLine"_s, {lineId}, [this](const QVariant &ok) {
        const QString page = rolePage(u"modifiers"_s);
        if (ok.toBool() && !page.isEmpty() && nav_.current() != page)
            navigate(Navigator::Mode::Push, page);
    });
}

void LayoutController::finishChoosing()
{
    if (!pos_ || busy())
        return;
    call(u"finishChoosing"_s, {}, [this](const QVariant &ok) {
        if (ok.toBool())
            goBack();
    });
}

QVariantList LayoutController::tables() const
{
    QVariantList out;
    QSet<QString> seen;
    // The pages in use (an edit being made, or this screen's look), not only the saved ones.
    for (const vt::layout::Page &p : activeLayout().pages) {
        for (const vt::layout::Zone &z : p.zones) {
            const QString name = z.label.trimmed();
            if (z.kind != u"table" || name.isEmpty() || seen.contains(name.toLower()))
                continue;
            seen.insert(name.toLower());
            out.append(QVariantMap{{u"name"_s, name}, {u"seats"_s, z.props.value(u"seats"_s).toInt()}});
        }
    }
    // By name, numbers as numbers (T2 before T10): the same order on every
    // screen, however many floor plans show them.
    QCollator byName;
    byName.setNumericMode(true);
    byName.setCaseSensitivity(Qt::CaseInsensitive);
    std::ranges::stable_sort(out, [&](const QVariant &a, const QVariant &b) {
        return byName.compare(a.toMap().value(u"name"_s).toString(), b.toMap().value(u"name"_s).toString()) < 0;
    });
    return out;
}

QString LayoutController::screenBuild() const
{
    const vt::net::AppBuild me = vt::net::appBuild();
    return vt::net::buildText(me.version, me.number, me.commit, me.modified) + u", "_s + me.platform;
}

QVariantList LayoutController::floorPlans() const
{
    const Layout &l = activeLayout();
    const auto hasTables = [&](const vt::layout::Page &p) {
        return p.variantOf.isEmpty() && p.kind != u"template" && p.kind != u"library"
            && std::ranges::any_of(l.effectiveZones(p.id), [](const Layout::PlacedZone &pz) { return pz.zone->kind == u"table"; });
    };
    QStringList order;
    // The store's floor plan (Manager -> Choose Floor Plan), as the Tables screen opens on, else the usual one.
    const vt::layout::Page *floor = l.page(floorHome());
    if (floor && hasTables(*floor)) {
        order << floor->id;
        // Its tabs: the plans it jumps to, left to right.
        QList<const vt::layout::Zone *> jumps;
        for (const Layout::PlacedZone &pz : l.effectiveZones(floor->id))
            if (const vt::layout::Page *to = l.page(primaryJumpTarget(l, *pz.zone)); to && hasTables(*to))
                jumps << pz.zone;
        std::ranges::stable_sort(jumps, [](const auto *a, const auto *b) {
            return std::pair(a->rect.y(), a->rect.x()) < std::pair(b->rect.y(), b->rect.x());
        });
        for (const vt::layout::Zone *z : jumps)
            if (const QString id = primaryJumpTarget(l, *z); !order.contains(id))
                order << id;
    }
    for (const vt::layout::Page &p : l.pages)
        if (hasTables(p) && !order.contains(p.id))
            order << p.id;
    QVariantList out;
    for (const QString &id : order)
        out.append(QVariantMap{{u"id"_s, id}, {u"name"_s, l.page(id)->name}});
    return out;
}

QVariantMap LayoutController::floorPlan(const QString &pageId) const
{
    QVariantList zones;
    QRect box;
    for (const Layout::PlacedZone &pz : activeLayout().effectiveZones(pageId)) {
        const vt::layout::Zone &z = *pz.zone;
        if (z.kind != u"table" && z.kind != u"decor")
            continue;
        box = box.united(z.rect);
        zones.append(QVariantMap{{u"kind"_s, z.kind}, {u"label"_s, z.label}, {u"x"_s, z.rect.x()}, {u"y"_s, z.rect.y()},
                                 {u"w"_s, z.rect.width()}, {u"h"_s, z.rect.height()}, {u"rot"_s, vt::layout::rotationOf(z)},
                                 {u"shape"_s, z.shape}, {u"props"_s, z.props.toVariantMap()}});
    }
    return {{u"x"_s, box.x()}, {u"y"_s, box.y()}, {u"w"_s, box.width()}, {u"h"_s, box.height()}, {u"zones"_s, zones}};
}

int LayoutController::pageGrid() const
{
    const auto *p = currentPage();
    return p ? std::max(1, p->grid) : 8;
}

QVariantMap LayoutController::background() const
{
    return activeLayout().resolveBackground(shown().pageId).toVariantMap();
}

void LayoutController::activate(const QString &zoneId)
{
    if (editing())
        return;   // the editor overlay owns touches
    clearExplanation();
    if (busy())
        return;   // still waiting for the server on the previous touch
    for (const Layout::PlacedZone &pz : shown().zones) {
        if (pz.zone->id != zoneId)
            continue;
        if (!pz.zone->enabled)
            return;
        runChain(pz.zone->actions, 0, nav_.current());
        return;
    }
    qCWarning(lcLayout) << "activate: no zone" << zoneId << "on page" << nav_.current();
}

void LayoutController::runChain(QList<Action> actions, int index, QString startPage)
{
    if (index >= actions.size())
        return;
    const Action action = actions.at(index);
    runAction(action, [this, actions = std::move(actions), index, startPage = std::move(startPage)](bool ok) {
        // A page change ends the chain: the rest belonged to the page left.
        if (!ok || nav_.current() != startPage || editing())
            return;
        runChain(actions, index + 1, startPage);
    });
}

void LayoutController::goBack()
{
    navigate(Navigator::Mode::Back);
}

void LayoutController::goHome()
{
    navigate(Navigator::Mode::Home);
}

bool LayoutController::jumpTo(const QString &pageId)
{
    if (!activeLayout().page(pageId))
        return false;
    return navigate(Navigator::Mode::Push, pageId) || nav_.current() == pageId;
}

void LayoutController::setMenuCategory(const QString &id)
{
    if (id == menuCategory_ && !menuGroup_.isValid())
        return;
    menuCategory_ = id;
    menuGroup_ = QVariant();
    emit menuCategoryChanged();
}

QVariantMap LayoutController::readMenuFile(const QUrl &file) const
{
    QFile f(file.isLocalFile() ? file.toLocalFile() : file.toString());
    if (f.size() > 4 * 1024 * 1024)
        return {{u"error"_s, tr("That file is too big for a menu.")}};
    if (!f.open(QIODevice::ReadOnly))
        return {{u"error"_s, tr("Can't open it: %1").arg(f.errorString())}};
    QByteArray bytes = f.readAll();
    // Another store's menu (Export...): shown like a spreadsheet's rows.
    if (const QJsonDocument doc = QJsonDocument::fromJson(bytes); doc.isObject()) {
        const QVariantMap menu = doc.object().toVariantMap();
        if (menu.value(u"format"_s) != u"viewtouch-menu"_s)
            return {{u"error"_s, tr("That isn't a ViewTouch menu file.")}};
        QHash<QString, QString> categoryName;
        for (const QVariant &c : menu.value(u"categories"_s).toList())
            categoryName.insert(c.toMap().value(u"id"_s).toString(), c.toMap().value(u"name"_s).toString());
        QVariantList items;
        for (const QVariant &v : menu.value(u"items"_s).toList()) {
            const QVariantMap i = v.toMap();
            if (i.value(u"modifier"_s).toBool())
                continue;
            const QString family = i.value(u"family"_s).toString();
            const QString image = i.value(u"image"_s).toString();
            items.append(QVariantMap{{u"name"_s, i.value(u"name"_s)}, {u"price"_s, i.value(u"price"_s).toDouble()},
                                     {u"category"_s, categoryName.value(family, family)},
                                     {u"photo"_s, image.startsWith(u"store:"_s)
                                                      && menu.value(u"pictures"_s).toMap().contains(image.mid(6))}});
        }
        return {{u"items"_s, items}, {u"menuFile"_s, menu}, {u"problems"_s, QStringList()},
                {u"from"_s, menu.value(u"store"_s)}};
    }
    if (bytes.startsWith("PK"))
        return {{u"error"_s, tr("That's a spreadsheet file: save it as CSV first (File → Save As → CSV).")}};
    // UTF-8, else Latin-1 (older spreadsheets).
    QString text = QString::fromUtf8(bytes);
    if (text.contains(QChar::ReplacementCharacter))
        text = QString::fromLatin1(bytes);
    vt::app::MenuImport read = vt::app::readMenuCsv(text);
    // Photos: picture files beside the spreadsheet (or a path), read here.
    const QDir beside = QFileInfo(f.fileName()).absoluteDir();
    QVariantList items;
    int photos = 0;
    for (const vt::app::ImportedItem &i : read.items) {
        QVariantMap row{{u"row"_s, i.row}, {u"name"_s, i.name}, {u"price"_s, i.price}, {u"category"_s, i.category},
                        {u"description"_s, i.description}, {u"onIt"_s, i.onIt},
                        {u"barcodes"_s, (i.barcode + u' ' + i.moreBarcodes).trimmed()}};
        // The rest only when the sheet has them (an older one's rows stay as they were).
        for (const auto &[key, value] : {std::pair{u"cost"_s, i.cost}, {u"number"_s, i.number}, {u"tax"_s, i.tax},
                                         {u"maker"_s, i.maker}, {u"productGroup"_s, i.productGroup},
                                         {u"subGroup"_s, i.subGroup}, {u"length"_s, i.length},
                                         {u"ringGauge"_s, i.ringGauge}, {u"ringGauge2"_s, i.ringGauge2},
                                         {u"abv"_s, i.abv}, {u"pourOz"_s, i.pourOz}})
            if (!value.isEmpty())
                row.insert(key, value);
        if (read.columns.contains(u"printer"_s))   // a "Prints to" column: blank is no printer (retail)
            row.insert(u"printer"_s, i.printer);
        if (!i.photo.isEmpty()) {
            QString path = QDir::isAbsolutePath(i.photo) ? i.photo : beside.filePath(i.photo);
            if (!QFileInfo::exists(path))   // "Tacos.JPG" for tacos.jpg
                for (const QString &n : beside.entryList(QDir::Files))
                    if (n.compare(QFileInfo(i.photo).fileName(), Qt::CaseInsensitive) == 0)
                        path = beside.filePath(n);
            QFile picture(path);
            if (vt::app::PosSession::storeImageRef(path).isEmpty())
                read.problems << tr("Row %1: %2 isn't a picture (PNG, JPEG, WebP…)").arg(i.row).arg(i.photo);
            else if (picture.size() > 8 * 1024 * 1024)
                read.problems << tr("Row %1: %2 is too big (8 MB at most)").arg(i.row).arg(i.photo);
            else if (!picture.open(QIODevice::ReadOnly))
                read.problems << tr("Row %1: no picture %2 next to the spreadsheet").arg(i.row).arg(i.photo);
            else {
                row.insert(u"photoName"_s, QFileInfo(path).fileName());
                row.insert(u"photoData"_s, QString::fromLatin1(picture.readAll().toBase64()));
                ++photos;
            }
        }
        items.append(row);
    }
    return {{u"items"_s, items}, {u"problems"_s, read.problems}, {u"columns"_s, read.columns}, {u"photos"_s, photos}};
}

QString LayoutController::emojiPicture(const QString &emoji)
{
    if (!pos_ || emoji.isEmpty())
        return {};
    QStringList code;
    for (const char32_t c : emoji.toUcs4())
        if (c != 0xfe0f)
            code << QString::number(c, 16);
    const QString name = u"emoji-"_s + code.join(u'-') + u".png"_s;
    QImage img(256, 256, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
        QFont f(u"Noto Color Emoji"_s);
        f.setFamilies({u"Noto Color Emoji"_s, u"Apple Color Emoji"_s, u"Segoe UI Emoji"_s, u"Noto Emoji"_s});
        f.setPixelSize(196);
        p.setFont(f);
        p.drawText(img.rect(), Qt::AlignCenter, emoji);
    }
    const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(u"viewtouch-pictures"_s);
    QDir().mkpath(dir);
    const QString path = QDir(dir).filePath(name);
    if (!img.save(path, "PNG"))
        return {};
    const QString ref = pos_->addImageFile(path);
    QFile::remove(path);
    return ref;
}

void LayoutController::exportMenu()
{
    if (!pos_)
        return;
    call(u"menuExport"_s, {}, [this](const QVariant &result) {
        const QVariantMap menu = result.toMap();
        if (menu.isEmpty())
            return;   // not allowed: already said
        const QString dir = exportDir_.isEmpty() ? QDir::home().filePath(u"ViewTouch Exports"_s) : exportDir_;
        QString store = menu.value(u"store"_s).toString();
        store.replace(QRegularExpression(u"[\\/:*?\"<>|]"_s), u"-"_s);
        const QString path = QDir(dir).filePath(u"Menu - %1 - %2.vtmenu.json"_s
                                                    .arg(store.isEmpty() ? u"ViewTouch"_s : store,
                                                         QDate::currentDate().toString(Qt::ISODate)));
        QSaveFile f(path);
        if (!QDir().mkpath(dir) || !f.open(QIODevice::WriteOnly)
            || f.write(QJsonDocument(QJsonObject::fromVariantMap(menu)).toJson()) < 0 || !f.commit()) {
            setStatus(tr("Could not save the menu: %1").arg(f.errorString()));
            return;
        }
        setStatus(tr("Saved to %1").arg(path));
    });
}

void LayoutController::exportChangeSet(const QString &id)
{
    if (!pos_)
        return;
    call(u"massChangeSetFile"_s, {id}, [this](const QVariant &result) {
        const QVariantMap set = result.toMap();
        if (set.isEmpty())
            return;   // not allowed, or gone: already said
        const QString dir = exportDir_.isEmpty() ? QDir::home().filePath(u"ViewTouch Exports"_s) : exportDir_;
        QString name = set.value(u"store"_s).toString() + u" - "_s + set.value(u"label"_s).toString();
        name.replace(QRegularExpression(u"[\\/:*?\"<>|%]"_s), u"-"_s);
        const QString path = QDir(dir).filePath(u"Changes - %1 - %2.vtchanges.json"_s
                                                    .arg(name.left(80).trimmed(), set.value(u"id"_s).toString()));
        QSaveFile f(path);
        if (!QDir().mkpath(dir) || !f.open(QIODevice::WriteOnly)
            || f.write(QJsonDocument(QJsonObject::fromVariantMap(set)).toJson()) < 0 || !f.commit()) {
            setStatus(tr("Could not save the changes: %1").arg(f.errorString()));
            return;
        }
        setStatus(tr("Saved to %1").arg(path));
    });
}

void LayoutController::exportBuydown(const QString &id)
{
    if (!pos_)
        return;
    call(u"buydownFile"_s, {id}, [this](const QVariant &result) {
        const QVariantMap file = result.toMap();
        if (file.isEmpty())
            return;   // not allowed, or gone: already said
        const QString dir = exportDir_.isEmpty() ? QDir::home().filePath(u"ViewTouch Exports"_s) : exportDir_;
        QString name = file.value(u"buydown"_s).toMap().value(u"name"_s).toString();
        name.replace(QRegularExpression(u"[\\/:*?\"<>|%]"_s), u"-"_s);
        const QString path = QDir(dir).filePath(u"Buydown - %1 - %2.vtbuydown.json"_s
                                                    .arg(name.left(80).trimmed(), QDate::currentDate().toString(Qt::ISODate)));
        QSaveFile f(path);
        if (!QDir().mkpath(dir) || !f.open(QIODevice::WriteOnly)
            || f.write(QJsonDocument(QJsonObject::fromVariantMap(file)).toJson()) < 0 || !f.commit()) {
            setStatus(tr("Could not save the buydown: %1").arg(f.errorString()));
            return;
        }
        setStatus(tr("Saved to %1").arg(path));
    });
}

QVariantMap LayoutController::readBuydownFile(const QUrl &file) const
{
    QFile f(file.isLocalFile() ? file.toLocalFile() : file.toString());
    if (f.size() > 16 * 1024 * 1024)
        return {{u"error"_s, tr("That file is too big for a buydown.")}};
    if (!f.open(QIODevice::ReadOnly))
        return {{u"error"_s, tr("Can't open it: %1").arg(f.errorString())}};
    const QVariantMap b = QJsonDocument::fromJson(f.readAll()).object().toVariantMap();
    if (b.value(u"format"_s) != u"viewtouch-buydown"_s && b.value(u"format"_s) != u"viewtouch-buydowns-ilsa"_s)
        return {{u"error"_s, tr("That isn't a ViewTouch buydown file.")}};
    return b;
}

QVariantMap LayoutController::readSystemDiscountFile(const QUrl &file) const
{
    QFile f(file.isLocalFile() ? file.toLocalFile() : file.toString());
    if (f.size() > 16 * 1024 * 1024)
        return {{u"error"_s, tr("That file is too big for system discounts.")}};
    if (!f.open(QIODevice::ReadOnly))
        return {{u"error"_s, tr("Can't open it: %1").arg(f.errorString())}};
    const QVariantMap d = QJsonDocument::fromJson(f.readAll()).object().toVariantMap();
    if (d.value(u"format"_s) != u"viewtouch-system-discounts"_s)
        return {{u"error"_s, tr("That isn't a ViewTouch system discount file.")}};
    return d;
}

QVariantMap LayoutController::readCsvFile(const QUrl &file) const
{
    QFile f(file.isLocalFile() ? file.toLocalFile() : file.toString());
    if (f.size() > 8 * 1024 * 1024)
        return {{u"error"_s, tr("That file is too big for a spreadsheet of costs.")}};
    if (!f.open(QIODevice::ReadOnly))
        return {{u"error"_s, tr("Can't open it: %1").arg(f.errorString())}};
    const QByteArray bytes = f.readAll();
    if (bytes.startsWith("PK"))   // an .xlsx: a zip, not text
        return {{u"error"_s, tr("That's an Excel file: save it as CSV (File → Save As → CSV) and choose that.")}};
    return {{u"text"_s, QString::fromUtf8(bytes)}};
}

QVariantMap LayoutController::readChangeSetFile(const QUrl &file) const
{
    QFile f(file.isLocalFile() ? file.toLocalFile() : file.toString());
    if (f.size() > 64 * 1024 * 1024)
        return {{u"error"_s, tr("That file is too big for a change set.")}};
    if (!f.open(QIODevice::ReadOnly))
        return {{u"error"_s, tr("Can't open it: %1").arg(f.errorString())}};
    const QVariantMap set = QJsonDocument::fromJson(f.readAll()).object().toVariantMap();
    if (set.value(u"format"_s) != u"viewtouch-change-set"_s)
        return {{u"error"_s, tr("That isn't a ViewTouch change set file.")}};
    return set;
}

namespace {

QString orders(const vt::layout::Zone &z)
{
    for (const vt::layout::Action &a : z.actions)
        if (a.type() == u"addItem")
            return a.str(u"item");
    return {};
}

} // namespace

QVariantList LayoutController::handBuiltPages(const QString &itemId) const
{
    QVariantList out;
    for (const vt::layout::Page &p : activeLayout().pages) {
        if (p.kind != u"items" && p.kind != u"custom" && p.kind != u"index")
            continue;
        const bool selfFilling = std::ranges::any_of(p.zones, [](const vt::layout::Zone &z) {
            return z.kind == u"menuGrid" || z.kind == u"menuCategories";
        });
        const bool itemButtons = std::ranges::any_of(p.zones, [](const vt::layout::Zone &z) { return !orders(z).isEmpty(); });
        if (selfFilling || !itemButtons)
            continue;
        const bool has = std::ranges::any_of(p.zones, [&](const vt::layout::Zone &z) { return orders(z) == itemId; });
        out.append(QVariantMap{{u"id"_s, p.id}, {u"name"_s, p.name}, {u"has"_s, has}});
    }
    return out;
}

bool LayoutController::addItemButton(const QString &pageId, const QString &itemId, const QString &label)
{
    if (!pos_ || !pos_->can(QString::fromLatin1(vt::core::perm::EditLayout))) {
        setStatus(tr("Changing pages needs a manager."));
        return false;
    }
    if (editing()) {
        setStatus(tr("Finish editing pages first."));
        return false;
    }
    Layout l = layout_;
    vt::layout::Page *p = l.page(pageId);
    if (!p)
        return false;
    // Like the page's usual item button (its most common size): its size,
    // shape and look, on the grid they're on, spaced as they are.
    QHash<QPair<int, int>, int> sizes;
    for (const vt::layout::Zone &z : p->zones)
        if (!orders(z).isEmpty())
            ++sizes[{z.rect.width(), z.rect.height()}];
    if (sizes.isEmpty())
        return false;
    QPair<int, int> common = sizes.keyBegin().operator*();
    for (auto it = sizes.cbegin(); it != sizes.cend(); ++it)
        if (it.value() > sizes.value(common))
            common = it.key();
    const QSize size(common.first, common.second);
    const vt::layout::Zone *like = nullptr;
    int left = INT_MAX, top = INT_MAX, gapX = INT_MAX, gapY = INT_MAX;
    for (const vt::layout::Zone &z : p->zones) {
        if (orders(z).isEmpty() || z.rect.size() != size)
            continue;
        if (!like)
            like = &z;
        left = std::min(left, z.rect.left());
        top = std::min(top, z.rect.top());
        for (const vt::layout::Zone &o : p->zones) {
            if (&o == &z || orders(o).isEmpty() || o.rect.size() != size)
                continue;
            if (o.rect.top() == z.rect.top() && o.rect.left() > z.rect.right())
                gapX = std::min(gapX, o.rect.left() - z.rect.left() - size.width());
            if (o.rect.left() == z.rect.left() && o.rect.top() > z.rect.bottom())
                gapY = std::min(gapY, o.rect.top() - z.rect.top() - size.height());
        }
    }
    if (gapX == INT_MAX) gapX = 16;
    if (gapY == INT_MAX) gapY = 16;
    const vt::layout::Page *tmpl = p->templateId.isEmpty() ? nullptr : l.page(p->templateId);
    const auto clear = [&](const QList<vt::layout::Zone> &zones, const QRect &r) {
        return std::ranges::none_of(zones, [&](const vt::layout::Zone &z) {
            return z.kind != u"comment" && z.rect.intersects(r);   // notes show only while editing
        });
    };
    // The next free place, row by row.
    QRect at;
    for (int y = top; y + size.height() <= p->canvas.height() && at.isNull(); y += size.height() + gapY)
        for (int x = left; x + size.width() <= p->canvas.width(); x += size.width() + gapX) {
            const QRect r(QPoint(x, y), size);
            if (clear(p->zones, r) && (!tmpl || clear(tmpl->zones, r))) {   // the order bar, the check
                at = r;
                break;
            }
        }
    if (at.isNull()) {
        setStatus(tr("%1 is full: make room in the page editor.").arg(p->name));
        return false;
    }
    vt::layout::Zone z = *like;
    z.label = label;
    z.rect = at;
    z.actions.clear();
    vt::layout::Action add;
    add.data = {{u"type"_s, u"addItem"_s}, {u"item"_s, itemId}};
    z.actions.append(add);
    QString id = u"item-"_s + itemId;
    for (int n = 2; p->zone(id); ++n)
        id = u"item-"_s + itemId + u'-' + QString::number(n);
    z.id = id;
    p->zones.append(z);
    if (saver_) {
        QString error;
        if (!saver_(l, &error)) {
            setStatus(tr("Could not save: %1").arg(error));
            return false;
        }
    }
    replaceLayout(l);
    setStatus(tr("%1 is on %2 now").arg(label, p->name));
    return true;
}

int LayoutController::removeItemButtons(const QString &itemId)
{
    if (!pos_ || editing() || itemId.isEmpty() || !pos_->can(QString::fromLatin1(vt::core::perm::EditLayout)))
        return 0;
    Layout l = layout_;
    int removed = 0;
    for (vt::layout::Page &p : l.pages)
        removed += int(p.zones.removeIf([&](const vt::layout::Zone &z) {
            // Only buttons that do nothing else.
            return orders(z) == itemId && z.actions.size() == 1;
        }));
    if (removed == 0)
        return 0;
    if (saver_) {
        QString error;
        if (!saver_(l, &error)) {
            setStatus(tr("Could not save: %1").arg(error));
            return 0;
        }
    }
    replaceLayout(l);
    return removed;
}

bool LayoutController::menuScreensHandBuilt() const
{
    return vt::layout::hasHandBuiltMenu(layout_);
}

bool LayoutController::switchToSelfFillingMenu()
{
    if (!vt::layout::hasHandBuiltMenu(layout_))
        return false;
    if (!requestEditMode())
        return false;
    const vt::layout::Layout before = editor_->layout();
    const vt::layout::Layout switched = vt::layout::withSelfFillingMenu(before);
    if (!editor_->editor().replaceLayout(switched, tr("Self-filling menu screens")))
        return false;
    // Shown: the first meal page that changed.
    for (const vt::layout::Page &p : switched.pages) {
        const vt::layout::Page *was = before.page(p.id);
        if (p.kind == u"index" && was && !(was->zones == p.zones)) {
            showPage(p.id);
            break;
        }
    }
    setStatus(tr("Your menu pages now fill themselves. Look them over, then Save (Undo puts them back)."));
    return true;
}

bool LayoutController::openCategoryGroup(const QString &categoryId, const QString &group)
{
    const bool opened = openCategory(categoryId);
    menuGroup_ = group;
    emit menuCategoryChanged();
    return opened;
}

void LayoutController::orderPour(const QString &itemId, const QVariantList &notes)
{
    if (editing() || busy())
        return;
    Action a;
    a.data = QJsonObject{{u"type"_s, u"addItem"_s}, {u"item"_s, itemId},
                         {u"notes"_s, QJsonArray::fromVariantList(notes)}};
    runAction(a, [](bool) {});
}

bool LayoutController::openCategory(const QString &categoryId)
{
    setMenuCategory(categoryId);
    QString page = rolePage(u"menu"_s);
    if (page.isEmpty())
        page = u"menu-all"_s;
    return jumpTo(page);
}

bool LayoutController::showPage(const QString &pageId)
{
    if (!activeLayout().page(pageId))
        return false;
    // The Customer Display page is the guest's screen: on this one only to edit it.
    if (pageId == u"customer-display" && !editing())
        return false;
    return navigate(Navigator::Mode::Replace, pageId) || nav_.current() == pageId;
}

bool LayoutController::selling() const
{
    const auto *page = currentPage();
    return page && (page->kind == u"index" || page->kind == u"items" || page->kind == u"modifier"
                    || page->kind == u"order" || page->kind == u"settle" || page->id == u"retail-entry"
                    || page->id.startsWith(u"retail-discount"_s) || page->id == u"split" || page->id == u"gift-card");
}

void LayoutController::refreshGuest()
{
    // The Customer Display page as designed (the editor's draft while editing): no phone layout,
    // no left-handed swap, no sold-out marks; its buttons don't run (the guest's screen).
    const Layout &l = activeLayout();
    static const QString id = u"customer-display"_s;
    const vt::layout::Page *page = l.page(id);
    QList<ZoneModel::Row> rows;
    if (page) {
        // Only what belongs on the guest's screen: the guest widgets and plain labels, pictures and
        // decorations. An order screen's widget there would work the cashier's check.
        static const QStringList guestKinds{u"guestOrder"_s, u"guestMessages"_s, u"guestMedia"_s, u"guestHeader"_s,
                                            u"label"_s, u"image"_s, u"button"_s, u"comment"_s, u"clock"_s, u"decor"_s};
        for (const Layout::PlacedZone &pz : l.effectiveZones(id)) {
            const vt::layout::Zone &z = *pz.zone;
            if (!guestKinds.contains(z.kind))
                continue;
            rows.append({
                {ZoneModel::ZoneIdRole, z.id},
                {ZoneModel::KindRole, z.kind},
                {ZoneModel::ZoneNameRole, z.name},
                {ZoneModel::LabelRole, z.label},
                {ZoneModel::ZoneXRole, z.rect.x()},
                {ZoneModel::ZoneYRole, z.rect.y()},
                {ZoneModel::ZoneWRole, z.rect.width()},
                {ZoneModel::ZoneHRole, z.rect.height()},
                {ZoneModel::ShapeRole, z.shape},
                {ZoneModel::BehaviorRole, z.behavior},
                {ZoneModel::ZoneEnabledRole, z.enabled},
                {ZoneModel::InheritedRole, pz.inherited},
                {ZoneModel::CurrentRole, false},
                {ZoneModel::HotkeyRole, QString()},
                {ZoneModel::GroupRole, z.group},
                {ZoneModel::ImagePathRole, z.imagePath},
                {ZoneModel::StyleNormalRole, l.resolveStyle(z, id, ZoneState::Normal).toVariantMap()},
                {ZoneModel::StyleSelectedRole, l.resolveStyle(z, id, ZoneState::Selected).toVariantMap()},
                {ZoneModel::StyleDisabledRole, l.resolveStyle(z, id, ZoneState::Disabled).toVariantMap()},
                {ZoneModel::PropsRole, z.props.toVariantMap()},
                {ZoneModel::SoldOutRole, false},
                {ZoneModel::ShowWhenRole, z.extra.value(u"showWhen").toObject().toVariantMap()},
                {ZoneModel::ItemIdRole, QString()},
                {ZoneModel::RotationRole, vt::layout::rotationOf(z)},
            });
        }
    }
    guestZones_.setRows(std::move(rows));
    const QSize canvas = page ? page->canvas : QSize();
    const QVariantMap bg = page ? l.resolveBackground(id).toVariantMap() : QVariantMap();
    if (canvas != guestCanvas_ || bg != guestBackground_) {
        guestCanvas_ = canvas;
        guestBackground_ = bg;
        emit guestPageChanged();
    }
}

// A zone's show/hide rules (its "showWhen"), as ZoneItem.qml applies them.
bool LayoutController::ruleShows(const QJsonObject &rule) const
{
    if (rule.isEmpty())
        return true;
    const QString login = rule.value(u"login").toString();
    const bool in = pos_ && pos_->loggedIn();
    if ((login == u"loggedIn" && !in) || (login == u"loggedOut" && in)
        || (login == u"manager" && !(pos_ && pos_->can(QString::fromLatin1(vt::core::perm::Manager)))))
        return false;
    const QString check = rule.value(u"check").toString();
    const bool open = pos_ && pos_->hasCheck();
    if ((check == u"open" && !open) || (check == u"none" && open))
        return false;
    const QString type = rule.value(u"checkType").toString();
    if (!type.isEmpty() && (!open || pos_->checkInfo().value(u"type"_s).toString() != type))
        return false;
    const QString period = rule.value(u"mealPeriod").toString();
    if (!period.isEmpty() && period != mealPeriod())
        return false;
    const QString screen = rule.value(u"screen").toString();
    return screen.isEmpty() || screen == formFactor();
}

bool LayoutController::triggerHotkey(const QString &key)
{
    if (key.isEmpty() || editing())
        return false;
    const auto zones = shown().zones;
    // Topmost zone wins, matching touch order.
    for (auto it = zones.rbegin(); it != zones.rend(); ++it) {
        if (it->zone->enabled && it->zone->hotkey.compare(key, Qt::CaseInsensitive) == 0
            && ruleShows(it->zone->extra.value(u"showWhen").toObject())) {
            activate(it->zone->id);
            return true;
        }
    }
    return false;
}

// --- edit mode -------------------------------------------------------------------

void LayoutController::enterEditMode()
{
    if (editing_)
        return;
    editor_ = new EditorController(layout_, this);
    editor_->setPos(pos_);
    if (pos_)
        editor_->setMealPeriods(pos_->mealPeriods());
    connect(editor_, &EditorController::layoutChanged, this, &LayoutController::onDraftChanged);
    connect(editor_, &EditorController::showPageRequested, this, &LayoutController::showPage);
    emit editorChanged();
    editing_ = true;
    nav_.setLayout(editor_->layout());
    editor_->setPageId(nav_.current());
    emit editingChanged();
    refresh();
    emit pageChanged();
}

bool LayoutController::saveEdits()
{
    if (!editing_ || !editor_)
        return false;
    const Layout draft = editor_->layout();
    if (saver_) {
        QString error;
        if (!saver_(draft, &error)) {
            setStatus(tr("Could not save: %1").arg(error));
            return false;
        }
    }
    // For the Changes report: the pages added, removed and changed.
    if (pos_) {
        QStringList added, removed, changed;
        for (const vt::layout::Page &p : draft.pages) {
            const vt::layout::Page *was = layout_.page(p.id);
            if (!was)
                added << p.name;
            else if (!(*was == p))
                changed << p.name;
        }
        for (const vt::layout::Page &p : layout_.pages)
            if (!draft.page(p.id))
                removed << p.name;
        if (layout_.theme != draft.theme)
            changed << tr("Theme");
        if (!added.isEmpty() || !removed.isEmpty() || !changed.isEmpty())
            pos_->logPageEdits(added, removed, changed);
    }
    layout_ = draft;
    emit menuScreensChanged();
    if (lookedLayout_)
        updateTerminalLook();
    editor_->editor().markClean();
    setStatus(saver_ ? tr("Saved") : tr("Applied (not saved to disk)"));
    return true;
}

bool LayoutController::leaveEditMode(bool save)
{
    if (!editing_)
        return true;
    if (save && editor_->dirty() && !saveEdits())
        return false;

    nav_.setLayout(layout_);
    // Left on a phone version: the page itself (a phone shows its version by itself).
    if (const vt::layout::Page *p = layout_.page(nav_.current()); p && !p->variantOf.isEmpty() && layout_.page(p->variantOf))
        nav_.jump(Navigator::Mode::Replace, p->variantOf);
    editing_ = false;
    emit editingChanged();   // editor panels unload while the editor still exists

    EditorController *old = editor_;
    disconnect(old, nullptr, this, nullptr);
    connect(old, &QObject::destroyed, this, &LayoutController::editorChanged);
    old->deleteLater();

    nav_.setHome(loginPage());
    ensureCurrentPageExists();
    // Left on the Customer Display page (the guest's screen, no buttons): back to the POS.
    if (nav_.current() == u"customer-display") {
        nav_.jump(Navigator::Mode::Back);
        if (nav_.current() == u"customer-display")
            nav_.jump(Navigator::Mode::Home);
    }
    refresh();
    emit pageChanged();
    return true;
}

void LayoutController::onDraftChanged()
{
    nav_.setHome(loginPage());
    ensureCurrentPageExists();
    refresh();
    emit pageChanged();
}

void LayoutController::ensureCurrentPageExists()
{
    if (!activeLayout().page(nav_.current()))
        nav_.jump(Navigator::Mode::Back);   // skips vanished pages, falls back home
    if (editing_ && editor_)
        editor_->setPageId(nav_.current());
}

// --- actions ---------------------------------------------------------------------

void LayoutController::openSetup()
{
    if (!pos_ || !pos_->can(QString::fromLatin1(vt::core::perm::Manager))) {
        setStatus(tr("The setup guide is for managers."));
        return;
    }
    if (!setupOpen_) {
        setupOpen_ = true;
        emit setupOpenChanged();
    }
}

void LayoutController::closeSetup()
{
    if (setupOpen_) {
        setupOpen_ = false;
        emit setupOpenChanged();
    }
}

QStringList LayoutController::fontFamilies() const
{
    return QFontDatabase::families();
}

void LayoutController::installStoreFonts()
{
    if (!pos_)
        return;
    bool added = false;
    for (const QVariant &v : pos_->storeImages()) {
        const QVariantMap f = v.toMap();
        const QString hash = f.value(u"hash"_s).toString();
        if (f.value(u"kind"_s).toString() != u"font" || installedFonts_.contains(hash))
            continue;
        // Its file here (a paired screen gets it from the store first).
        const QString url = pos_->imageUrl(f.value(u"ref"_s).toString());
        if (url.isEmpty())
            continue;
        QFile file(QUrl(url).toLocalFile());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        if (QFontDatabase::addApplicationFontFromData(file.readAll()) >= 0) {
            installedFonts_.insert(hash);
            added = true;
        }
    }
    if (added)
        emit fontsChanged();
}

namespace {
QList<vt::app::Look> allLooks(vt::app::PosSession *pos)
{
    QList<vt::app::Look> looks = vt::app::builtInLooks();
    if (!pos)
        return looks;
    const QString url = pos->imageUrl(u"logo:"_s);
    if (url.isEmpty())
        return looks;
    const QList<QColor> colors = vt::app::mainColors(QImage(QUrl(url).toLocalFile()));
    if (!colors.isEmpty()) {
        looks.prepend(vt::app::lookFromColors(colors, false));
        looks.prepend(vt::app::lookFromColors(colors, true));
    }
    return looks;
}
} // namespace

QVariantList LayoutController::looks() const
{
    QVariantList out;
    for (const vt::app::Look &l : allLooks(pos_))
        out.append(QVariantMap{{u"id"_s, l.id}, {u"name"_s, l.name},
                               {u"colors"_s, QStringList{l.background.name(), l.surface.name(), l.panel.name(),
                                                         l.text.name(), l.accent.name()}}});
    return out;
}

bool LayoutController::applyLook(const QString &id)
{
    const QList<vt::app::Look> looks = allLooks(pos_);
    const auto it = std::ranges::find_if(looks, [&](const vt::app::Look &l) { return l.id == id; });
    if (it == looks.end())
        return false;
    if (editing_ && editor_) {
        vt::layout::Theme theme = editor_->editor().layout().theme;
        vt::app::applyLook(theme, *it);
        const bool ok = editor_->editor().setTheme(theme, tr("Look: %1").arg(it->name));
        if (ok)
            setStatus(tr("Look: %1 (Save keeps it)").arg(it->name));
        return ok;
    }
    if (pos_ && !pos_->can(QString::fromLatin1(vt::core::perm::EditLayout))) {
        setStatus(tr("Changing the look needs a manager."));
        return false;
    }
    Layout changed = layout_;
    vt::app::applyLook(changed.theme, *it);
    if (saver_) {
        QString error;
        if (!saver_(changed, &error)) {
            setStatus(tr("Could not save: %1").arg(error));
            return false;
        }
    }
    replaceLayout(changed);
    setStatus(tr("Look: %1").arg(it->name));
    return true;
}

bool LayoutController::numberKey(const QString &key)
{
    const auto *page = currentPage();
    if (editing() || !pos_ || !pos_->loggedIn() || !page
        || (page->kind != u"index" && page->kind != u"items" && page->kind != u"modifier"))
        return false;
    if (key.size() == 1 && key[0].isDigit()) {
        if (typedNumber_.size() < 6)
            typedNumber_ += key;
    } else if (key == u"back" && !typedNumber_.isEmpty()) {
        typedNumber_.chop(1);
    } else if (key == u"escape" && !typedNumber_.isEmpty()) {
        typedNumber_.clear();
        setStatus(QString());
        return true;
    } else if (key == u"enter" && !typedNumber_.isEmpty()) {
        const QString number = std::exchange(typedNumber_, QString());
        // Asked of the menu itself (on a tablet: of the main computer), not the screens' item list.
        call(u"itemForCode"_s, {number, true}, [this, number](const QVariant &found) {
            if (const QString id = found.toMap().value(u"id"_s).toString(); !id.isEmpty())
                orderItem(id);
            else
                setStatus(tr("No item has number %1.").arg(number));
        });
        return true;
    } else {
        return false;
    }
    setStatus(typedNumber_.isEmpty() ? QString() : tr("#%1, then Enter").arg(typedNumber_));
    return true;
}

void LayoutController::scanned(const QString &code)
{
    // A card swiped on a USB magnetic stripe reader (gift cards, owner 2026-11-30): its number, as if typed or
    // scanned. A reader sending both tracks types it twice: the second within 2 seconds is dropped.
    QString c = code.trimmed();
    if (const std::string swiped = vt::core::cardFromSwipe(c.toStdString()); !swiped.empty()) {
        const qint64 at = QDateTime::currentMSecsSinceEpoch();
        const QString number = QString::fromStdString(swiped);
        if (number == lastSwipe_ && at - lastSwipeAt_ < 2000)
            return;
        lastSwipe_ = number;
        lastSwipeAt_ = at;
        c = number;
    }
    if (!c.isEmpty()) {   // for Site Setup's scanner test (the start of it only)
        // A code with letters is never a product here (UPCs are numbers): a license's small barcode is
        // its number, so it isn't shown.
        const bool letters = std::ranges::any_of(c, [](QChar ch) { return ch.isLetter(); });
        lastScan_ = vt::core::looksLikeIdCard(c.toStdString()) ? tr("A driver's license / ID (read OK)")
                    : letters ? tr("A code with letters (%n character(s): not shown)", nullptr, int(c.size()))
                              : c.left(48);
        lastScanAt_ = QDateTime::currentMSecsSinceEpoch();
        ++siteRevision_;
        emit siteChanged();
    }
    if (editing() || !pos_ || !pos_->loggedIn() || c.isEmpty())
        return;
    typedNumber_.clear();
    // The back of a driver's license: the ID check, never an item. Many licenses also carry a small
    // 1D barcode (Code 128/39) beside the big square one, and a scanner reading every kind (cigar
    // labels need them) sends both: a 1D code while an ID check waits, or within 3 seconds of a
    // license, is that one, and is dropped.
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (vt::core::looksLikeIdCard(c.toStdString())) {
        lastIdScanAt_ = nowMs;
        emit idCardScanned();   // closes an "Item not on file" the small barcode may have opened
        call(u"verifyAgeScan"_s, {c}, [](const QVariant &) {});
        return;
    }
    if (!pos_->ageAsk().isEmpty()) {
        // A license's small barcode is short; a long code is the big one, not read right.
        setStatus(c.size() > 60 ? tr("The ID didn't read right. Scan it again, or touch Won't scan.")
                                : tr("That's the small barcode: scan the big square barcode on the back of the ID."));
        return;
    }
    if (nowMs - lastIdScanAt_ < 3000)
        return;
    // A drawing's ticket ("DT482913"): did it win? Never an item.
    static const QRegularExpression ticket(u"^DT[0-9]{6}$"_s, QRegularExpression::CaseInsensitiveOption);
    if (ticket.match(c).hasMatch()) {
        call(u"contestCheckTicket"_s, {c}, [](const QVariant &) {});
        return;
    }
    // ITEM RETURN's window open: a receipt's barcode is the old sale (Find a Check, below); anything
    // else is the item coming back (its price shown, to change if it sold for another amount).
    const bool receiptCode = vt::core::parseReceiptReference(c.toStdString()).has_value();
    if (pos_->itemReturn().value(u"on"_s).toBool()) {
        if (!receiptCode) {
            call(u"itemReturnCode"_s, {c}, [](const QVariant &) {});
            return;
        }
        call(u"cancelItemReturn"_s, {}, [](const QVariant &) {});
    }
    // A receipt's barcode (Store Settings > Print a barcode on receipts: "R-5012", "RHCA-5012"): never an
    // item. On the order and Retail screens, Find a check and Look Up Checks it opens that check on
    // Find a check (Refund… there for a return); from another store it says where it's from.
    if (vt::core::parseReceiptReference(c.toStdString())) {
        const auto *here = currentPage();
        const auto zoneShown = [this](const QString &kind) {
            return std::ranges::any_of(shown().zones, [&](const Layout::PlacedZone &pz) { return pz.zone->kind == kind; });
        };
        const bool atRegister = here && (here->kind == u"index" || here->kind == u"items" || here->kind == u"modifier"
                                         || here->kind == u"order" || here->kind == u"settle" || here->id == u"retail-entry");
        const bool lookingUp = here && (here->id == u"find-check" || here->id == u"reprint-receipt" || here->id == u"receipt-lookup"
                                        || zoneShown(u"checkSearch"_s) || zoneShown(u"receiptLookup"_s));
        if (!atRegister && !lookingUp)
            return;   // as any scan there: nothing on the screen, nothing said
        call(u"openReceiptCode"_s, {c}, [this, zoneShown](const QVariant &ok) {
            if (!ok.toBool() || zoneShown(u"checkSearch"_s))
                return;
            if (activeLayout().page(u"find-check"_s))
                navigate(Navigator::Mode::Push, u"find-check"_s);
        });
        return;
    }
    // A manufacturer's coupon (GS1 coupon code, "8110..."): never an item. On the order, Retail and Pay screens
    // it's taken as a manufacturer coupon (its value from the barcode); elsewhere nothing (owner 2026-12-13).
    if (vt::core::parseMfrCoupon(c.toStdString())) {
        const auto *here = currentPage();
        const bool atRegister = here && (here->kind == u"index" || here->kind == u"items" || here->kind == u"modifier"
                                         || here->kind == u"order" || here->kind == u"settle" || here->id == u"retail-entry");
        if (atRegister)
            call(u"scanMfrCoupon"_s, {c}, [](const QVariant &) {});
        return;
    }
    // PRICE CHECK on: the code shows its item (and its box or singles); nothing is rung in.
    if (pos_->priceCheck().value(u"on"_s).toBool()) {
        call(u"priceCheckCode"_s, {c}, [](const QVariant &) {});
        return;
    }
    // Transfers shown: the scan goes on the transfer (or ticks a line off when receiving).
    if (std::ranges::any_of(shown().zones, [](const Layout::PlacedZone &pz) { return pz.zone->kind == u"transfers"; })) {
        pos_->invoke(u"transferScan"_s, {c});
        return;
    }
    // Receive retail shown: the scan goes on the invoice (a repeat scan: one more).
    if (std::ranges::any_of(shown().zones, [](const Layout::PlacedZone &pz) { return pz.zone->kind == u"retailReceiving"; })) {
        pos_->invoke(u"recvScan"_s, {c});
        return;
    }
    // Item Look Up shown: the scan is looked up there (it rings nothing by itself).
    if (std::ranges::any_of(shown().zones, [](const Layout::PlacedZone &pz) { return pz.zone->kind == u"itemLookup"; })) {
        keep(u"lookupScan"_s, c);
        return;
    }
    const auto *page = currentPage();
    // Scans count only where they mean something: Retail and the order screens (ring it in), Pay
    // (a coupon, a gift card), and screens with a search or a scan field (Gift Card, Find, the Item /
    // UPC Builder, labels, counts). Elsewhere (the floor plan, Manager...) they're ignored without a
    // word: no "not on file, add it?" over the tables.
    const bool sells = page && (page->kind == u"index" || page->kind == u"items" || page->kind == u"modifier"
                                || page->kind == u"order" || page->kind == u"settle" || page->id == u"retail-entry");
    bool searches = false;
    if (page && !sells) {
        static const QStringList scanZones{u"giftCard"_s, u"checkSearch"_s, u"customerLookup"_s, u"menuBuilder"_s,
                                           u"retailLabels"_s, u"stockCount"_s, u"receiveDelivery"_s, u"menuGrid"_s};
        static const QStringList scanPages{u"gift-card"_s, u"find-item"_s, u"menu-builder"_s, u"admin-menu"_s,
                                           u"find-check"_s, u"reprint-receipt"_s, u"labels"_s};
        searches = scanPages.contains(page->id);
        for (const Layout::PlacedZone &pz : shown().zones)
            searches = searches || scanZones.contains(pz.zone->kind);
    }
    if (!sells && !searches)
        return;   // silently: nothing on the screen, nothing said
    const bool ordering = page && (page->kind == u"index" || page->kind == u"items" || page->kind == u"modifier" || page->kind == u"order" || page->id == u"retail-entry");
    const bool retailEntry = page && page->id == u"retail-entry";
    // The item is looked up in the menu itself (on a tablet: by the main computer), so it's as quick
    // with a 30,000-item price book as with a bar menu, and tablets don't need the whole item list.
    call(u"itemForCode"_s, {c}, [this, c, ordering, retailEntry](const QVariant &found) {
        const QVariantMap m = found.toMap();
        if (m.isEmpty()) {
            notOnFile(c);
            return;
        }
        if (ordering) {
            const QString itemId = m.value(u"id"_s).toString();
            // The line keeps the code scanned (receipts print it); on the Retail screen the customer
            // has the item in hand, so it goes to no printer or station screen.
            pos_->invoke(u"noteScan"_s, {c, itemId, retailEntry});
            if (!pos_->hasCheck()) {
                call(u"quickOrder"_s, {}, [this, itemId](const QVariant &) { orderItem(itemId); });
            } else {
                orderItem(itemId);
            }
        } else {
            setStatus(tr("%1: ring it in on the order screen.").arg(m.value(u"name"_s).toString()));
        }
    });
}

// A scan that's no item: a coupon, a gift card, or "not on file".
void LayoutController::notOnFile(const QString &c)
{
    call(u"scanCode"_s, {c}, [this, c](const QVariant &kind) {
        const QString k = kind.toString();
        if (k == u"giftCard" && pageId() != u"gift-card" && activeLayout().page(u"gift-card"_s))
            navigate(Navigator::Mode::Push, u"gift-card"_s);
        else if (k == u"unrecognized" || k.isEmpty()) {
            // "Not on file: add it?" where it would be rung in, in the Item / UPC Builder and Find Item;
            // on a gift card screen it's a card that isn't valid.
            const auto *here = currentPage();
            const bool adds = here && (here->kind == u"index" || here->kind == u"items" || here->kind == u"modifier"
                                       || here->kind == u"order" || here->id == u"retail-entry"
                                       || here->id == u"menu-builder" || here->id == u"admin-menu"
                                       || here->id == u"find-item");
            const bool giftCards = here && (here->id == u"gift-card"
                                            || std::ranges::any_of(shown().zones, [](const Layout::PlacedZone &pz) {
                                                   return pz.zone->kind == u"giftCard"; }));
            const bool letters = std::ranges::any_of(c, [](QChar ch) { return ch.isLetter(); });
            if (QDateTime::currentMSecsSinceEpoch() - lastIdScanAt_ < 3000) {
                // A license's small barcode, answered after the license itself: nothing to add.
            } else if (letters) {
                // Never a product (the store's codes are all numbers); likely a license's small barcode,
                // which is the license number: not shown, and no "add this item?".
                setStatus(tr("That code isn't a product barcode."));
            } else if ((giftCards || (c == lastSwipe_ && QDateTime::currentMSecsSinceEpoch() - lastSwipeAt_ < 5000))
                       && activeLayout().page(u"gift-card"_s)) {
                // A card that was never sold (owner 2027-01-01): the Gift Card screen asks "Activate card?".
                // Scanned there, or swiped on the magnetic stripe reader on any screen that takes scans.
                pos_->invoke(u"lookupGiftCard"_s, {c, true});
                if (!giftCards)
                    navigate(Navigator::Mode::Push, u"gift-card"_s);
            } else if (giftCards) {
                setStatus(tr("%1 isn't a valid gift card.").arg(c));   // a gift card screen: no "add an item"
            } else if (adds) {
                setStatus(QString());
                emit unrecognizedBarcode(c);
            } else {
                setStatus(tr("%1 isn't on file.").arg(c));
            }
        }
    });
}

void LayoutController::submitScanAddPin(const QString &pin, const QString &code, const QString &itemType) {
    if (!pos_) return;
    pos_->invoke(u"verifyScanAddPin"_s, {pin}, [this, code, itemType](const QVariant &ok) {
        if (ok.toBool()) openNewItemWithBarcode(code, itemType); else setStatus(tr("Invalid or unauthorized PIN."));
    });
}
void LayoutController::openNewItemWithBarcode(const QString &code, const QString &itemType) {
    setWidgetState(u"pendingNewBarcode"_s, code.trimmed()); setWidgetState(u"pendingNewItemType"_s, itemType.trimmed().isEmpty() ? u"retail"_s : itemType.trimmed());
    navigate(Navigator::Mode::Push, activeLayout().page(u"menu-builder"_s) ? u"menu-builder"_s : u"admin-menu"_s);
}
void LayoutController::orderDraft(const QString &lineId, const QString &itemId)
{
    if (editing() || busy())
        return;
    Action a;
    a.data = QJsonObject{{u"type"_s, u"addItem"_s}, {u"item"_s, itemId}, {u"draftLine"_s, lineId}};
    runAction(a, [](bool) {});
}

void LayoutController::orderItem(const QString &itemId, bool clearTyped)
{
    if (editing() || busy())
        return;
    if (clearTyped && pos_)
        pos_->invoke(u"textKey"_s, {u"clear"_s});
    // As a button that adds it would: then its choices, or its weight.
    Action a;
    a.data = QJsonObject{{u"type"_s, u"addItem"_s}, {u"item"_s, itemId}};
    runAction(a, [](bool) {});
}

void LayoutController::runAction(const Action &a, Done done)
{
    const QString type = a.type();

    if (type == u"jump") {
        const QString modeName = a.str(u"mode");
        const auto mode = Navigator::parseMode(modeName);
        if (!mode) {
            setStatus(tr("Unknown jump mode '%1'").arg(modeName));
            return done(false);
        }
        QString target = layout_.resolveTarget(a.data);
        // To the usual floor plan (‹ Tables, Main...): tonight's, when a manager chose one.
        if (!editing() && !target.isEmpty() && target == rolePage(u"tables"_s))
            target = floorHome();
        if ((*mode == Navigator::Mode::Push || *mode == Navigator::Mode::Replace) && target.isEmpty()) {
            setStatus(tr("This button's page does not exist"));
            return done(false);
        }
        return done(navigate(*mode, target));
    }

    if (type == u"addItem") {
        const QString item = a.str(u"item");
        QStringList sequence;
        for (const QJsonValue &v : a.data.value(u"modifierSequence").toArray())
            sequence.append(v.toString());
        auto added = [this, item, sequence, done](bool ok) {
            if (!ok)
                return done(false);
            emit itemAdded(item);
            if (!sequence.isEmpty() && nav_.startSequence(sequence)) {
                refresh();
                emit pageChanged();
            } else if (pos_ && pos_->weighingInfo().value(u"active"_s).toBool()) {
                // Sold by weight: how much, on the Weigh page.
                if (const QString page = rolePage(u"weigh"_s); !page.isEmpty())
                    navigate(Navigator::Mode::Push, page);
            } else if (pos_ && pos_->choosingInfo().value(u"active"_s).toBool()) {
                // Its modifier groups: choose on the modifiers page.
                if (const QString page = rolePage(u"modifiers"_s); !page.isEmpty())
                    navigate(Navigator::Mode::Push, page);
            }
            done(true);
        };
        if (!pos_) {
            setStatus(tr("Added %1").arg(item));
            return added(true);
        }
        // A pour from a draft line (the Draft page): the line is checked first, then rung as addItem.
        if (const QString line = a.str(u"draftLine"); !line.isEmpty())
            return call(u"orderDraft"_s, {line, item}, [added](const QVariant &ok) { added(ok.toBool()); });
        // The bar's pour picker: the pour with its notes (Neat, Rocks), rung the same way.
        if (const QJsonArray notes = a.data.value(u"notes").toArray(); !notes.isEmpty())
            return call(u"orderPour"_s, {item, notes.toVariantList()}, [added](const QVariant &ok) { added(ok.toBool()); });
        return call(u"addItem"_s, {item}, [added](const QVariant &ok) { added(ok.toBool()); });
    }

    if (type == u"qualifier") {
        if (!pos_) {
            setStatus(tr("Qualifier: %1").arg(a.str(u"qualifier")));
            return done(true);
        }
        return call(u"setQualifier"_s, {a.str(u"qualifier")}, [this, done](const QVariant &) {
            done(true);
            // No / Lite / Side go on a choice: the touched item's (or the newest
            // one's) Choose page opens, if it has choices and isn't sent. (Extra
            // can also be a bigger portion of the next item; Sub swaps one in.)
            const QString q = pos_ ? pos_->pendingQualifier() : QString();
            if ((q != u"no" && q != u"lite" && q != u"side") || nav_.current() == rolePage(u"modifiers"_s))
                return;
            qint64 line = 0;
            for (const QVariant &v : pos_->lines()) {
                const QVariantMap l = v.toMap();
                const bool choices = l.value(u"choices"_s).toBool();
                if (l.value(u"selected"_s).toBool()) {   // the touched item, or nothing
                    line = choices ? l.value(u"id"_s).toLongLong() : 0;
                    break;
                }
                if (choices)
                    line = l.value(u"id"_s).toLongLong();   // else the newest with choices
            }
            if (line)
                QMetaObject::invokeMethod(this, [this, line] { chooseLine(line); }, Qt::QueuedConnection);
        });
    }

    if (type == u"tender") {
        if (!pos_) {
            setStatus(tr("Tender: %1").arg(a.str(u"tender")));
            return done(true);
        }
        // An Amount of 0 (a field emptied in Edit page) is no amount: the typed amount, or what's due.
        // (Owner 2026-12-13: an MFR COUPON button copied from BH COUPON said "Enter an amount." after $2.00.)
        const QJsonValue amount = a.data.value(u"amount").toDouble() > 0 ? a.data.value(u"amount") : QJsonValue();
        // A card, on a screen with a card reader: the reader takes it (one
        // beside the screen is run by the store's computer).
        if (cardReader_.kind() == u"counter" && !amount.isDouble())
            return call(u"startCounterCharge"_s, {a.str(u"tender")}, [done](const QVariant &ok) { done(ok.toBool()); });
        if (!cardReader_.kind().isEmpty() && !amount.isDouble())
            return takeCard(a.str(u"tender"), std::move(done));
        return call(u"tender"_s, {a.str(u"tender"), amount.isDouble() ? QVariant(amount.toInteger()) : QVariant()},
                    [done](const QVariant &ok) { done(ok.toBool()); });
    }

    if (type == u"command")
        return runCommand(a.str(u"name"), a.data.value(u"args").toObject().toVariantMap(), std::move(done));

    // A number key placed on the page (the retail keypad): types into the entry, as the numPad does
    // ("0"-"9", "00", ".", "clear", "back").
    if (type == u"key") {
        const QString key = a.str(u"key");
        if (!pos_ || key.isEmpty() || key == u".")   // amounts are typed in cents: no point
            return done(true);
        return call(u"entryKey"_s, {key}, [done](const QVariant &) { done(true); });
    }

    setStatus(tr("Action '%1' is not supported yet").arg(type));
    done(false);
}

void LayoutController::applyCustomerDisplay()
{
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    // On the Pi: vt-guest-display puts the second HDMI beside the first (or back to mirroring)
    // and restarts ViewTouch with (or without) the guest's window. Only when it differs from now.
    if (!pos_ || !pos_->loggedIn())
        return;
    const QString tool = QStandardPaths::findExecutable(u"vt-guest-display"_s);
    if (tool.isEmpty())
        return;
    QFile state(QDir::home().filePath(u".vt-customer-display"_s));
    QString now;
    if (state.open(QIODevice::ReadOnly))
        now = QString::fromUtf8(state.readAll()).trimmed();
    const QString wanted = pos_->terminalCustomerDisplay();
    if ((now == u"window") == (wanted == u"window"))
        return;
    setStatus(tr("Customer display %1: ViewTouch restarts in a moment…").arg(wanted == u"window" ? tr("on") : tr("off")));
    QProcess::startDetached(u"setsid"_s, {tool, wanted == u"window" ? u"on"_s : u"off"_s});
#endif
}

void LayoutController::takeCard(const QString &tenderId, Done done)
{
    // The store prepares the charge (amount, tip, which check); not a card
    // payment type: paid as usual.
    call(u"cardCharge"_s, {tenderId}, [this, tenderId, done](const QVariant &v) {
        const QVariantMap charge = v.toMap();
        if (charge.value(u"notCard"_s).toBool())
            return call(u"tender"_s, {tenderId, QVariant()}, [done](const QVariant &ok) { done(ok.toBool()); });
        if (!charge.value(u"ok"_s).toBool())
            return done(false);
        cardReader_.charge(charge);
        done(true);
    });
}

void LayoutController::cardTaken(const QVariantMap &result)
{
    if (!result.value(u"approved"_s).toBool()) {
        setStatus(result.value(u"message"_s).toString().isEmpty() ? tr("The card didn't go through.")
                                                                  : result.value(u"message"_s).toString());
        return;
    }
    // The money is taken: it must reach the check. Kept until it does (sent
    // again, it counts once).
    unsentCards_.append(result);
    saveUnsentCards();
    sendUnsentCards();
}

// Cards approved but not on a check yet, kept on this device (they survive
// the app closing): the money was taken.
void LayoutController::saveUnsentCards()
{
    QJsonArray a;
    for (const QVariantMap &c : unsentCards_)
        a.append(QJsonObject::fromVariantMap(c));
    QSettings settings;
    if (a.isEmpty())
        settings.remove(u"cards/unsent"_s);
    else
        settings.setValue(u"cards/unsent"_s, QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact)));
}

void LayoutController::loadUnsentCards()
{
    const QString kept = QSettings().value(u"cards/unsent"_s).toString();
    for (const QJsonValue &v : QJsonDocument::fromJson(kept.toUtf8()).array())
        if (!unsentCards_.contains(v.toObject().toVariantMap()))
            unsentCards_.append(v.toObject().toVariantMap());
}

void LayoutController::sendUnsentCards()
{
    if (!pos_ || unsentCards_.isEmpty())
        return;
    if (!pos_->online()) {
        setStatus(tr("A card was approved; it goes on the check when the store is back."));
        return;
    }
    const QVariantMap result = unsentCards_.first();
    // A tab's card, held: on the tab, not paid.
    call(result.value(u"hold"_s).toBool() ? u"recordCardHold"_s : u"recordCardPayment"_s, {result},
         [this, result](const QVariant &ok) {
        if (!pos_ || !pos_->online())
            return;   // still offline: tried again when it's back
        unsentCards_.removeOne(result);
        saveUnsentCards();
        if (!ok.toBool())
            setStatus(tr("The card was approved (%1) but isn't on the check: add it by hand or refund it in Stripe.")
                          .arg(result.value(u"reference"_s).toString()));
        sendUnsentCards();
    });
}

#ifdef Q_OS_ANDROID
static LayoutController *s_activeScannerController = nullptr;
extern "C" JNIEXPORT void JNICALL
Java_org_viewtouch_pos_BarcodeScanner_nativeScanned(JNIEnv *env, jclass, jstring code)
{
    if (!s_activeScannerController || !code)
        return;
    const char *utf = env->GetStringUTFChars(code, nullptr);
    const QString scannedCode = QString::fromUtf8(utf ? utf : "");
    if (utf)
        env->ReleaseStringUTFChars(code, utf);
    if (!scannedCode.isEmpty()) {
        QMetaObject::invokeMethod(s_activeScannerController, [c = scannedCode] {
            if (!s_activeScannerController)
                return;
            if (s_activeScannerController->takeCameraToField())
                emit s_activeScannerController->cameraCode(c);
            else
                s_activeScannerController->scanned(c);
        }, Qt::QueuedConnection);
    }
}
#endif

void LayoutController::runCommand(const QString &name, const QVariantMap &args, Done done)
{
    if (name == u"openLabelUtility"_s || name.startsWith(u"openLabelUtility:"_s) || name == u"openLabelUtility"_s || name.startsWith(u"openLabelUtility:"_s)) {
        // A tablet or another screen without the label utility: the Labels screen, which has the main
        // computer print them.
        if (!QFile::exists(u"/usr/local/bin/vt-label-utility"_s)) {
            navigate(Navigator::Mode::Push, u"labels"_s);
            return done(true);
        }
        QStringList procArgs;
        QString upc;
        for (const QString &prefix : {u"openLabelUtility:"_s, u"openLabelUtility:"_s}) {
            if (name.startsWith(prefix)) {
                upc = name.mid(prefix.size()).trimmed();
                break;
            }
        }
        if (upc.isEmpty())
            upc = args.value(u"upc"_s).toString().trimmed();
        if (!upc.isEmpty())
            procArgs << u"--upc"_s << upc;
        setStatus(tr("Opening Label Utility..."));
        QProcess proc;
        proc.setProgram(u"/usr/local/bin/vt-label-utility"_s);
        proc.setArguments(procArgs);
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        if (!env.contains(u"DISPLAY"_s))
            env.insert(u"DISPLAY"_s, u":0"_s);
        if (!env.contains(u"WAYLAND_DISPLAY"_s))
            env.insert(u"WAYLAND_DISPLAY"_s, u"wayland-0"_s);
        if (!env.contains(u"XDG_RUNTIME_DIR"_s))
            env.insert(u"XDG_RUNTIME_DIR"_s, u"/run/user/1000"_s);
        // Who opened it, as the manager screens decide it: only a manager may change label templates.
        env.insert(u"VT_LABEL_ROLE"_s, pos_ && pos_->loggedIn() && pos_->can(u"manager"_s) ? u"manager"_s : u"staff"_s);
        proc.setProcessEnvironment(env);
        proc.setStandardOutputFile(u"/tmp/vt_wiz_runtime.log"_s);
        proc.setStandardErrorFile(u"/tmp/vt_wiz_runtime.log"_s);
        proc.startDetached();
        return done(true);
    }

    if (name == u"editFloorPlan") {
        const QString floor = floorHome();
        navigate(Navigator::Mode::Push, floor.isEmpty() ? u"tables"_s : floor);
        requestEditMode();
        return done(true);
    }
    // Tonight's floor plan, for every screen: a manager's choice, like the store's settings.
    if (name == u"chooseFloorPlan") {
        if (pos_ && !pos_->can(QString::fromLatin1(vt::core::perm::Manager))) {
            setStatus(tr("Choosing the floor plan needs a manager."));
            return done(false);
        }
        if (!floorChooserOpen_) {
            floorChooserOpen_ = true;
            emit floorChooserChanged();
        }
        return done(true);
    }
    // Quick Label (owner 2026-11-20): typed text on a label, for anyone logged in, from any screen
    // (the Labels screen's button, Cashier Duty's); the main computer's label utility prints it.
    if (name == u"quickLabel") {
        if (pos_ && !pos_->loggedIn()) {
            setStatus(tr("Log in first."));
            return done(false);
        }
        if (!quickLabelOpen_) {
            quickLabelOpen_ = true;
            emit quickLabelChanged();
        }
        return done(true);
    }
    // Cashier Duty (owner 2026-12-22): a delivery or a separate deposit, written down when it happens.
    if (name == u"logDelivery" || name == u"separateDeposit") {
        if (pos_ && !pos_->loggedIn()) {
            setStatus(tr("Log in first."));
            return done(false);
        }
        openDutySheet(name == u"logDelivery" ? u"delivery"_s : u"deposit"_s);
        return done(true);
    }
    if (name == u"editMode")
        return done(requestEditMode());

    // Close ViewTouch: a manager's way off a kiosk screen (it then stays
    // closed until the next boot; see vtmodern-kiosk.service).
    // Hardware Configuration -> Bluetooth: pair a Bluetooth scanner (a tablet: Android's Bluetooth screen,
    // kept inside the kiosk; the Pi: its own Bluetooth icon).
    if (name == u"openBluetooth") {
#ifdef Q_OS_ANDROID
        QJniObject activity = QNativeInterface::QAndroidApplication::context();
        if (!activity.isValid())
            return done(false);
        QJniObject::callStaticMethod<void>("org/viewtouch/pos/Kiosk", "openBluetooth", "(Landroid/app/Activity;)V",
                                           activity.object<jobject>());
        setStatus(tr("Pair the scanner, then press Back to return to ViewTouch."));
        return done(true);
#else
        setStatus(tr("On the Pi: the Bluetooth icon at the top right of the screen pairs a scanner. "
                     "To pair one with a tablet, press Bluetooth on that tablet. USB scanners need no setup."));
        return done(true);
#endif
    }

    if (name == u"scanCamera" || name == u"scanCameraId" || name == u"scanCameraField") {
        cameraToField_ = name == u"scanCameraField";
#ifdef Q_OS_ANDROID
        s_activeScannerController = this;
        QJniObject activity = QNativeInterface::QAndroidApplication::context();
        if (activity.isValid()) {
            QJniObject::callStaticMethod<void>(
                "org/viewtouch/pos/BarcodeScanner",
                name == u"scanCameraId" ? "startId" : "start",
                "(Landroid/app/Activity;)V",
                activity.object<jobject>());
            return done(true);
        }
        return done(false);
#else
        cameraToField_ = false;
        // The Pi reads barcodes with its scanner; camera scanning is on the tablets.
        // (a USB camera shows in /dev/v4l/by-id; the Pi 5's own /dev/video* nodes are there with none)
        const bool camera = !QDir(u"/dev/v4l/by-id"_s).entryList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot).isEmpty();
        setStatus(camera ? tr("Camera scanning is on the tablets: use the barcode scanner here.")
                         : tr("No camera on this terminal: use the barcode scanner."));
        return done(true);
#endif
    }

    if (name == u"setAutoBrightness") {
        const int val = std::clamp(args.value(u"value"_s, 255).toInt(), 5, 255);
#ifdef Q_OS_ANDROID
        QJniObject a = QNativeInterface::QAndroidApplication::context();
        if (a.isValid())
            QJniObject::callStaticMethod<void>("org/viewtouch/pos/Kiosk", "setBrightnessRaw", "(Landroid/content/Context;I)V", a.object<jobject>(), jint(val));
#else
        QDir blDir(u"/sys/class/backlight"_s);
        for (const QString &dev : blDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile maxF(blDir.filePath(dev + u"/max_brightness"_s));
            int maxB = 255;
            if (maxF.open(QIODevice::ReadOnly)) maxB = std::max(1, maxF.readAll().trimmed().toInt());
            const int scaled = std::clamp((val * maxB) / 255, 1, maxB);
            QFile curF(blDir.filePath(dev + u"/brightness"_s));
            if (curF.open(QIODevice::WriteOnly | QIODevice::Truncate))
                curF.write(QByteArray::number(scaled));
        }
        QProcess::startDetached(u"sh"_s, {u"-c"_s, QStringLiteral(
            "for o in $(xrandr --listmonitors 2>/dev/null | awk 'NR>1{print $4}'); do xrandr --output \"$o\" --brightness %1 2>/dev/null; done"
        ).arg(val >= 250 ? u"1.0"_s : u"0.40"_s)});
#endif
        return done(true);
    }
    if (name == u"rebootApp") {
#ifdef Q_OS_ANDROID
        if (!pos_)
            return done(false);
        // The server gone a minute or more (the screen counts it): no PIN to check against, and rebooting a
        // tablet harms nothing. Only while it's really still gone (owner 2026-12-14).
        if (args.value(u"noServer"_s).toBool() && !pos_->property("online").toBool()) {
            setStatus(tr("Rebooting tablet..."));
            done(true);
            QJniObject activity = QNativeInterface::QAndroidApplication::context();
            if (activity.isValid())
                QJniObject::callStaticMethod<void>("org/viewtouch/pos/Kiosk", "reboot", "(Landroid/app/Activity;)V",
                                                   activity.object<jobject>());
            return;
        }
        pos_->invoke(u"rebootWithPin"_s, {args.value(u"pin"_s).toString()}, [this, done](const QVariant &ok) {
            if (!ok.toBool())
                return done(false);
            setStatus(tr("Rebooting tablet..."));
            done(true);
            QJniObject activity = QNativeInterface::QAndroidApplication::context();
            if (activity.isValid()) {
                QJniObject::callStaticMethod<void>(
                    "org/viewtouch/pos/Kiosk",
                    "reboot",
                    "(Landroid/app/Activity;)V",
                    activity.object<jobject>());
            }
        });
        return;
#else
        return done(false);
#endif
    }

    if (name == u"closeApp") {
        if (pos_ && !pos_->can(QString::fromLatin1(vt::core::perm::Manager))) {
            setStatus(tr("Closing ViewTouch needs a manager."));
            return done(false);
        }
        done(true);
        emit closeRequested();
        return;
    }

    // Manager screens are pages ("admin-menu", "reports"...). Kept as a
    // command so buttons made before those pages existed still work.
    if (name == u"vtSync") {
        if (pos_ && !pos_->can(u"admin"_s)) {
            setStatus(tr("Admin required."));
            return done(false);
        }
        const QString m = args.value(u"mode"_s, u"status"_s).toString();
        // Learn guest touchscreen (mode touch-map): touch the guest screen to learn it, then both are
        // tied to their monitors; no touch in 20 s: tied as last learned.
        const bool learnTouch = m == u"touch-map";
        setStatus(learnTouch ? tr("Touch the GUEST screen now (20 seconds)... tap a blank spot.")
                             : u"Running vt-"_s + m + u"..."_s);
        auto *proc = new QProcess(this);
        connect(proc, &QProcess::finished, this, [this, proc, learnTouch](int, QProcess::ExitStatus) {
            QString out = QString::fromUtf8(proc->readAllStandardOutput()).trimmed();
            if (learnTouch)   // the outcome only (not the device list)
                out = out.section(u'\n', -1);
            out.replace(u'\n', u" | "_s);
            if (!out.isEmpty()) setStatus(out);
            proc->deleteLater();
        });
        // The touch scripts say which touchscreen went to which monitor.
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(u"VT_TOUCH_VERBOSE"_s, u"1"_s);
        if (!env.contains(u"DISPLAY"_s))
            env.insert(u"DISPLAY"_s, u":0"_s);
        proc->setProcessEnvironment(env);
        if (learnTouch)
            proc->start(u"/usr/local/bin/vt-guest-display"_s, {u"touch"_s, u"--or-map"_s});
        else
            proc->start(u"/usr/local/bin/vt-"_s + m, {});
        return done(true);
    }
    if (name == u"directv") {
        // The store's main computer works the TVs (PosService::directv runs vt-directv there, in the
        // background, 10 s at most), so a tablet's TV buttons work as the Pi's own (HCA 2026-11-21: on a
        // tablet they ran vt-directv on the tablet, which hasn't got it). Its answer comes back as a
        // notice, in this screen's status line.
        if (!pos_) {
            setStatus(tr("TV control isn't set up on this device (vt-directv)."));
            return done(false);
        }
        setStatus(tr("Sending to the TV..."));
        // The button's own TV address and type, when it has them (else the main computer's TV list).
        pos_->directv(args.value(u"box"_s, u"bar1"_s).toString(), args.value(u"op"_s, u"tune"_s).toString(),
                      args.value(u"val"_s, u"206"_s).toString(), args.value(u"ip"_s).toString().trimmed(),
                      args.value(u"kind"_s).toString().trimmed());
        return done(true);
    }
    // TV channel number pad (owner at HCA 2026-11-21: "DIRECTV screen needs a channel select by number"):
    // the pad for the button's box; its Tune sends the directv command above.
    if (name == u"directvKeypad") {
        if (pos_ && !pos_->loggedIn()) {
            setStatus(tr("Log in first."));
            return done(false);
        }
        // The button's box; one without (given it in the page editor, which has no box field): the
        // Tune page's own ("directv-tune-bar2" -> bar2), else bar1 as the channel buttons.
        QString box = args.value(u"box"_s).toString().trimmed();
        if (box.isEmpty()) {
            const auto *page = currentPage();
            const QString id = page ? page->id : QString();
            box = id.startsWith(u"directv-tune-"_s) ? id.mid(13) : u"bar1"_s;
        }
        // "Channel for BAR 1": the given title, else the Tune page's name ("Tune BAR 3 (192.168.6.72)"
        // -> "BAR 3"), else the box's.
        QString title = args.value(u"title"_s).toString().trimmed();
        if (title.isEmpty()) {
            const QString page = pageName().trimmed();
            if (page.startsWith(u"Tune "_s, Qt::CaseInsensitive)) {
                title = page.mid(5).trimmed();
                if (const qsizetype open = title.indexOf(u" ("_s); open > 0)
                    title = title.left(open).trimmed();
            }
        }
        if (title.isEmpty())
            title = box.compare(u"all"_s, Qt::CaseInsensitive) == 0 ? tr("every box") : box.toUpper();
        tvPadBox_ = box;
        tvPadIp_ = args.value(u"ip"_s).toString().trimmed();
        tvPadKind_ = args.value(u"kind"_s).toString().trimmed();
        tvPadTitle_ = tr("Channel for %1").arg(title);
        tvPadOpen_ = true;
        emit tvPadChanged();
        return done(true);
    }
    if (name == u"openAdmin") {
        static const QHash<QString, QString> pages = {
            {u"menu"_s, u"admin-menu"_s}, {u"employees"_s, u"admin-employees"_s},
            {u"tenders"_s, u"admin-tenders"_s}, {u"printers"_s, u"admin-printers"_s},
            {u"taxes"_s, u"admin-taxes"_s}, {u"settings"_s, u"admin-store"_s},
            {u"reports"_s, u"reports"_s}, {u"drawers"_s, u"drawer"_s}, {u"endOfDay"_s, u"end-of-day"_s},
            {u"terminals"_s, u"admin-terminals"_s}, {u"mealPeriods"_s, u"admin-meal-periods"_s},
            {u"modifierGroups"_s, u"admin-modifier-groups"_s}, {u"inventory"_s, u"admin-inventory"_s},
            {u"schedule"_s, u"admin-schedule"_s}, {u"promotions"_s, u"admin-promotions"_s},
            {u"vendors"_s, u"admin-vendors"_s}, {u"punches"_s, u"admin-punches"_s},
            {u"cardReaders"_s, u"admin-card-readers"_s}, {u"billboards"_s, u"billboards"_s},
            {u"requests"_s, u"admin-requests"_s},
        };
        const QString page = pages.value(args.value(u"panel"_s).toString());
        if (!page.isEmpty() && activeLayout().page(page))
            return done(navigate(Navigator::Mode::Push, page));
        setStatus(tr("This screen is not in your pages yet (start with --reset-layout to get it)."));
        return done(false);
    }

    // Commands that are POS operations: name -> (operation, arguments).
    static const QHash<QString, std::pair<QString, QVariantList>> operations = {
        {u"login"_s, {u"login"_s, {}}}, {u"logout"_s, {u"logout"_s, {}}},
        {u"clockIn"_s, {u"clockIn"_s, {}}}, {u"clockOut"_s, {u"clockOut"_s, {}}},
        {u"startCheck"_s, {u"startCheck"_s, {u"dineIn"_s}}}, {u"startQuick"_s, {u"startCheck"_s, {u"quick"_s}}},
        {u"startTakeout"_s, {u"startCheck"_s, {u"takeout"_s}}},
        {u"openTab"_s, {u"openTab"_s, {}}},
        {u"startDelivery"_s, {u"startCheck"_s, {u"delivery"_s}}},
        {u"releaseCheck"_s, {u"releaseCheck"_s, {}}}, {u"newTableCheck"_s, {u"newTableCheck"_s, {}}},
        {u"setCashTip"_s, {u"setCashTip"_s, {}}},
        {u"splitBySeat"_s, {u"splitBySeat"_s, {}}}, {u"printTableChecks"_s, {u"printTableChecks"_s, {}}},
        {u"combineTableChecks"_s, {u"combineTableChecks"_s, {}}}, {u"sendOrder"_s, {u"sendOrder"_s, {}}},
        {u"voidItem"_s, {u"voidItem"_s, {}}}, {u"lineMore"_s, {u"lineMore"_s, {0}}},
        // Retail screen VOID PREV ITEM ("removeLine" on the store's pages): an error correct.
        {u"errorCorrect"_s, {u"errorCorrect"_s, {}}}, {u"removeLine"_s, {u"errorCorrect"_s, {}}},
        {u"lineLess"_s, {u"lineLess"_s, {0}}}, {u"repeatLine"_s, {u"repeatLine"_s, {0}}},
        {u"undoLast"_s, {u"undoLast"_s, {}}}, {u"anotherRound"_s, {u"anotherRound"_s, {}}},
        {u"repeatRound"_s, {u"repeatRound"_s, {}}}, {u"sameAgain"_s, {u"sameAgain"_s, {}}}, {u"timeClockDone"_s, {u"timeClockDone"_s, {}}},
        {u"amountOff"_s, {u"customDiscount"_s, {false}}}, {u"percentOff"_s, {u"customDiscount"_s, {true}}}, {u"addComment"_s, {u"addComment"_s, {}}},
        {u"removePayment"_s, {u"removePayment"_s, {}}}, {u"closeCheck"_s, {u"closeCheck"_s, {}}},
        // Retail CANCEL SALE ("cancelCheck" on the store's pages).
        {u"cancelSale"_s, {u"cancelSale"_s, {}}}, {u"cancelCheck"_s, {u"cancelSale"_s, {}}},
        {u"priceCheck"_s, {u"togglePriceCheck"_s, {}}},
        // ITEM RETURN: the old sale (Find a Check) or the item scanned, at a price the cashier may change.
        {u"itemReturn"_s, {u"startItemReturn"_s, {}}},
        // The bar: the retail lines back to the price source's price (Store Settings > Take retail prices from).
        {u"storePrice"_s, {u"storePriceDiscount"_s, {}}},
        {u"printReceipt"_s, {u"printReceipt"_s, {}}}, {u"noSale"_s, {u"noSale"_s, {}}},
        {u"printPrivacyNotice"_s, {u"printPrivacyNotice"_s, {}}},
        {u"times"_s, {u"timesQty"_s, {}}},
        // CLEAR on the retail register page (it said "'clear' is not available yet" until 2026-12-22).
        {u"clear"_s, {u"clearEntry"_s, {}}},
        {u"xReport"_s, {u"xReport"_s, {}}},
        {u"openDrawer"_s, {u"noSale"_s, {}}}, {u"openDrawerSession"_s, {u"openDrawerSession"_s, {}}},
        {u"countDrawer"_s, {u"countDrawer"_s, {}}}, {u"endOfDay"_s, {u"endOfDay"_s, {}}},
        {u"recallTicket"_s, {u"recallTicket"_s, {}}}, {u"cashOutTips"_s, {u"cashOutTips"_s, {}}},
        {u"clearText"_s, {u"textKey"_s, {u"clear"_s}}},
        {u"backupNow"_s, {u"backupNow"_s, {}}},
        {u"askForTip"_s, {u"askForTip"_s, {}}},
        {u"contestOffer"_s, {u"contestOffer"_s, {}}},
        {u"toggleTraining"_s, {u"toggleTraining"_s, {}}},
        {u"selfOrder"_s, {u"setSelfOrder"_s, {true}}},
        {u"rush"_s, {u"toggleFlag"_s, {u"rush"_s}}}, {u"vip"_s, {u"toggleFlag"_s, {u"vip"_s}}},
        {u"startBreak"_s, {u"toggleBreak"_s, {}}}, {u"toggleBreak"_s, {u"toggleBreak"_s, {}}},
        // What widgets' own buttons do, for buttons placed anywhere.
        {u"expoRecall"_s, {u"expoRecall"_s, {}}}, {u"fireCourse"_s, {u"fireCourse"_s, {}}},
        {u"guestsMore"_s, {u"adjustGuests"_s, {1}}}, {u"guestsFewer"_s, {u"adjustGuests"_s, {-1}}},
    };
    // Widgets' own buttons that change the screen, not the store: the widget does them.
    if (name == u"kitchenStation" || name == u"kitchenAllDay" || name == u"allergies" || name == u"coupon"
        || name == u"cardOnFile") {
        emit widgetCommand(name, args);
        return done(true);
    }
    // Hold the guest's card for the tab: on this screen's reader (one
    // beside the screen is run by the store's computer).
    if (pos_ && name == u"holdCard") {
        // An extra: the buttons after it go on either way (the tab is open).
        if (cardReader_.kind() == u"counter")
            return call(u"startCounterHold"_s, {}, [done](const QVariant &) { done(true); });
        if (cardReader_.kind().isEmpty()) {
            setStatus(tr("This screen has no card reader (Manager -> Terminals)."));
            return done(true);
        }
        return call(u"holdCharge"_s, {}, [this, done](const QVariant &v) {
            const QVariantMap charge = v.toMap();
            if (charge.value(u"ok"_s).toBool())
                cardReader_.charge(charge);
            done(true);
        });
    }
    // ITEM RETURN's "Find the old sale": Find a Check (Refund… there).
    if (name == u"findOldSale") {
        if (activeLayout().page(u"find-check"_s))
            return done(navigate(Navigator::Mode::Push, u"find-check"_s));
        setStatus(tr("This screen is not in your pages yet (start with --reset-layout to get it)."));
        return done(false);
    }
    if (name == u"setupGuide") {
        openSetup();
        return done(true);
    }
    if (name == u"finishChoosing") {
        finishChoosing();
        return done(true);
    }
    if (pos_ && (name == u"addWeighed" || name == u"cancelWeighing"))
        return call(name, {}, [this, done, name](const QVariant &ok) {
            if (ok.toBool() || name == u"cancelWeighing")
                goBack();
            done(ok.toBool());
        });
    if (pos_ && name == u"cancelChoosing")
        return call(u"cancelChoosing"_s, {}, [this, done](const QVariant &ok) {
            goBack();
            done(ok.toBool());
        });
    if (pos_ && (name == u"seatNext" || name == u"seatPrev")) {
        const int seat = pos_->checkInfo().value(u"seat"_s).toInt();
        return call(u"setSeat"_s, {std::max(0, seat + (name == u"seatNext" ? 1 : -1))},
                    [done](const QVariant &ok) { done(ok.toBool()); });
    }
    if (pos_ && name == u"courseNext") {   // 1, 2, 3 and around
        const int course = std::max(1, pos_->checkInfo().value(u"course"_s).toInt());
        return call(u"setCourse"_s, {course % 3 + 1}, [done](const QVariant &ok) { done(ok.toBool()); });
    }
    // Commands that carry arguments.
    if (pos_ && name == u"addTip")   // args.percent: 15, 18...; none = keypad amount
        return call(u"addTip"_s, {qint64(args.value(u"percent"_s).toDouble() * 100 + 0.5)},
                    [done](const QVariant &ok) { done(ok.toBool()); });
    if (pos_ && name == u"gratuity")
        return call(u"setGratuity"_s, {qint64(args.value(u"percent"_s).toDouble() * 100 + 0.5)},
                    [done](const QVariant &ok) { done(ok.toBool()); });
    if (pos_ && (name == u"payout" || name == u"paidIn"))
        return call(u"payout"_s, {name}, [done](const QVariant &ok) { done(ok.toBool()); });

    if (pos_) {
        // Retail discount grid: {percent: 5..100, or "typed"} off the last item or the whole sale.
        if (name == u"itemDiscount" || name == u"subtotalDiscount") {
            const QVariant pct = args.value(u"percent"_s);
            const qint64 bp = pct.toString() == u"typed" ? 0 : qint64(pct.toDouble() * 100);
            return call(u"discountPercent"_s, {bp, name == u"itemDiscount"}, [done](const QVariant &ok) { done(ok.toBool()); });
        }
        // Retail open-department key (MISC MDSE...): {department, tax}: the amount typed, in that department.
        if (name == u"openDepartment")
            return call(u"ringOpenDepartment"_s, {args.value(u"department"_s).toString(), args.value(u"tax"_s).toString()},
                        [done](const QVariant &ok) { done(ok.toBool()); });
        // "Clear typed text" as the register's CLEAR (BHDAN's page has it so): the number typed and the × too
        // (owner's video 2026-12-22: it cleared nothing).
        if (name == u"clearText" && pageHasTimes())
            return call(u"clearEntry"_s, {}, [done](const QVariant &ok) { done(ok.toBool()); });
        if (const auto it = operations.constFind(name); it != operations.cend())
            return call(it->first, it->second, [done](const QVariant &ok) { done(ok.toBool()); });
    }

    // Unknown here: let the host application handle it.
    emit commandRequested(name, args);
    setStatus(tr("'%1' is not available yet").arg(name));
    done(true);
}

bool LayoutController::navigate(Navigator::Mode mode, const QString &target)
{
    // To the menu from outside the order screens (tables, a new order, open
    // checks): this screen's start category, if it has one (the bar: Drinks).
    // From the order screens (‹ Menu), the meal's page as usual.
    if (mode == Navigator::Mode::Index && pos_ && !editing()) {
        const vt::layout::Page *here = currentPage();
        const bool ordering = here && (here->kind == u"index" || here->kind == u"items" || here->kind == u"modifier"
                                       || here->kind == u"settle");
        const QString start = pos_->terminalStartCategory();
        QString menu = rolePage(u"menu"_s);
        if (menu.isEmpty() && activeLayout().page(u"menu-all"_s))
            menu = u"menu-all"_s;
        // An index page instead (Terminals -> Start orders on: the Bar menu).
        if (!ordering && start.startsWith(u"page:"_s)) {
            if (const QString page = start.mid(5); activeLayout().page(page))
                return navigate(Navigator::Mode::Replace, page);
        }
        if (!ordering && !start.isEmpty() && !start.startsWith(u"page:"_s) && !menu.isEmpty()) {
            setMenuCategory(start);
            return navigate(Navigator::Mode::Push, menu);
        }
    }
    if ((mode == Navigator::Mode::Push || mode == Navigator::Mode::Replace) && !mayOpen(target))
        return false;
    if (nav_.jump(mode, target)) {
        if (editing_ && editor_)
            editor_->setPageId(nav_.current());
        noteMode();
        refresh();
        emit pageChanged();
        return true;
    }
    return false;
}

QString LayoutController::retailPage() const
{
    return activeLayout().page(u"retail-entry"_s) ? u"retail-entry"_s : QString();
}

void LayoutController::noteMode()
{
    if (!pos_ || !pos_->loggedIn() || editing())
        return;
    const vt::layout::Page *p = currentPage();
    if (!p)
        return;
    if (p->id == retailPage())
        retailMode_ = true;
    else if (p->kind == u"tables" || p->kind == u"index" || p->role == u"menu" || p->role == u"tables")
        retailMode_ = false;   // the floor or the menu: hospitality (Open Checks, Pay, Manager... don't change it)
}

void LayoutController::refresh()
{
    const Layout &l = activeLayout();
    const QString pageId = nav_.current();
    const auto *page = currentPage();
    const bool onItemPage = page && (page->kind == u"items" || page->kind == u"modifier");

    const Shown s = shown();
    // Left-handed: on the order and Pay screens the check's column moves to the
    // right and what was right of it moves left, each row keeping its order.
    // What's above or below the check (the bottom buttons) stays.
    int colLeft = -1, colRight = -1, nextLeft = -1, colTop = 0, colBottom = 0;
    if (!editing() && pos_ && page && pos_->userPrefs().value(u"leftHanded"_s).toBool()
        && (page->kind == u"index" || page->kind == u"items" || page->kind == u"modifier" || page->kind == u"settle")) {
        for (const Layout::PlacedZone &pz : s.zones)
            if ((pz.zone->kind == u"orderList" || pz.zone->kind == u"paymentPanel") && !s.moved.contains(pz.zone)) {
                colLeft = pz.zone->rect.x();
                colRight = pz.zone->rect.x() + pz.zone->rect.width();
                colTop = pz.zone->rect.y();
                colBottom = pz.zone->rect.y() + pz.zone->rect.height();
                break;
            }
        // A button just above the check in its column (Retail Mode on the order screens) goes with it.
        for (bool grew = colRight >= 0; grew;) {
            grew = false;
            for (const Layout::PlacedZone &pz : s.zones) {
                const QRect &r = pz.zone->rect;
                if (!s.moved.contains(pz.zone) && r.x() >= colLeft && r.x() + r.width() <= colRight && r.y() < colTop
                    && r.y() + r.height() <= colTop && colTop - (r.y() + r.height()) <= 32) {
                    colTop = r.y();
                    grew = true;
                }
            }
        }
        for (const Layout::PlacedZone &pz : s.zones)
            if (colRight >= 0 && pz.zone->rect.x() >= colRight && pz.zone->rect.y() >= colTop
                && pz.zone->rect.y() + pz.zone->rect.height() <= colBottom && (nextLeft < 0 || pz.zone->rect.x() < nextLeft))
                nextLeft = pz.zone->rect.x();
    }
    const int canvasW = page ? page->canvas.width() : 1920;
    std::optional<QStringList> soldOutList;
    QList<ZoneModel::Row> rows;
    for (const Layout::PlacedZone &pz : s.zones) {
        const vt::layout::Zone &z = *pz.zone;
        // Laid out again for a phone: its own rect there, a plain shape, and
        // the look it has on its own page.
        const bool moved = s.moved.contains(pz.zone);
        QRect rect = moved ? s.moved.value(pz.zone) : z.rect;
        if (nextLeft >= 0 && !moved && rect.y() >= colTop && rect.y() + rect.height() <= colBottom) {
            if (rect.x() >= colLeft && rect.x() + rect.width() <= colRight)
                rect.translate(canvasW - colLeft - colRight, 0);          // the check's column: right
            else if (rect.x() >= colRight)
                rect.translate(colLeft - nextLeft, 0);                    // the rest: left
        }
        const QString shape = moved && z.shape != u"rect" ? u"rounded"_s : z.shape;
        const QString stylePage = moved ? pageId : s.pageId;
        // A button that orders an 86'd item: marked, and touching it does nothing.
        bool soldOut = false;
        const QString orders = !z.actions.isEmpty() && z.actions.first().type() == u"addItem"
                                   ? z.actions.first().str(u"item") : QString();
        if (pos_ && !editing() && !z.actions.isEmpty() && z.actions.first().type() == u"addItem") {
            const QString item = z.actions.first().str(u"item");
            if (!soldOutList)   // (once for the page: it goes through the whole menu)
                soldOutList = pos_->soldOut();
            soldOut = soldOutList->contains(item) || soldOutList->contains(item.toLower());
        }
        const QString target = primaryJumpTarget(l, z);
        const QString qualifier = pos_ ? qualifierOf(z) : QString();
        const bool current = !editing()
            && ((!target.isEmpty() && (target == pageId || (onItemPage && target == nav_.lastIndex())))
                || (!qualifier.isEmpty() && qualifier == pos_->pendingQualifier()));

        rows.append({
            {ZoneModel::ZoneIdRole, z.id},
            {ZoneModel::KindRole, z.kind},
            {ZoneModel::ZoneNameRole, z.name},
            {ZoneModel::LabelRole, z.label},
            {ZoneModel::ZoneXRole, rect.x()},
            {ZoneModel::ZoneYRole, rect.y()},
            {ZoneModel::ZoneWRole, rect.width()},
            {ZoneModel::ZoneHRole, rect.height()},
            {ZoneModel::ShapeRole, shape},
            {ZoneModel::BehaviorRole, z.behavior},
            {ZoneModel::ZoneEnabledRole, z.enabled && !soldOut},
            {ZoneModel::InheritedRole, pz.inherited},
            {ZoneModel::CurrentRole, current},
            {ZoneModel::HotkeyRole, z.hotkey},
            {ZoneModel::GroupRole, z.group},
            {ZoneModel::ImagePathRole, z.imagePath},
            {ZoneModel::StyleNormalRole, l.resolveStyle(z, stylePage, ZoneState::Normal).toVariantMap()},
            {ZoneModel::StyleSelectedRole, l.resolveStyle(z, stylePage, ZoneState::Selected).toVariantMap()},
            {ZoneModel::StyleDisabledRole, l.resolveStyle(z, stylePage, ZoneState::Disabled).toVariantMap()},
            {ZoneModel::PropsRole, moved ? [&] { QVariantMap p = z.props.toVariantMap(); p.remove(u"chairs"_s); return p; }()
                                         : z.props.toVariantMap()},
            {ZoneModel::SoldOutRole, soldOut},
            {ZoneModel::ShowWhenRole, z.extra.value(u"showWhen").toObject().toVariantMap()},
            {ZoneModel::ItemIdRole, orders},
            {ZoneModel::RotationRole, moved ? 0 : vt::layout::rotationOf(z)},   // in rows on a phone: straight
        });
    }
    zones_.setRows(std::move(rows));
    refreshGuest();
    if (const QVariantMap colors = l.theme.extra.value(u"status").toObject().toVariantMap(); colors != statusColors_) {
        statusColors_ = colors;
        emit statusColorsChanged();
    }
}

QString LayoutController::describeAction(const Action &a) const
{
    const QString type = a.type();
    if (type == u"addItem") {
        const QString id = a.str(u"item");
        if (pos_)
            for (const QVariant &v : pos_->menuItems()) {
                const QVariantMap m = v.toMap();
                if (m.value(u"id"_s).toString() == id || m.value(u"name"_s).toString().compare(id, Qt::CaseInsensitive) == 0)
                    return tr("Adds %1 (%2) to the check.").arg(m.value(u"name"_s).toString(), m.value(u"price"_s).toString());
            }
        return tr("Adds %1 to the check.").arg(id);
    }
    if (type == u"qualifier") {
        const QString q = a.str(u"qualifier");
        if (q == u"no") return tr("The next choice you touch is left off (NO onions).");
        if (q == u"extra") return tr("The next choice you touch is extra (EXTRA cheese), and may cost more.");
        if (q == u"lite") return tr("The next choice you touch is light (LITE ice).");
        if (q == u"side") return tr("The next choice you touch comes on the side.");
        if (q == u"sub") return tr("The next item you touch replaces part of the item before it (a substitute).");
        return tr("Changes the next choice you touch (%1).").arg(q);
    }
    if (type == u"tender")
        return tr("Pays the check with %1 (the amount typed, or all that's due).").arg(a.str(u"tender"));
    if (type == u"jump") {
        const QString mode = a.data.value(u"mode").toString(u"push"_s);
        if (mode == u"back") return tr("Goes back to the screen before.");
        if (mode == u"home") return tr("Goes to the start screen.");
        if (mode == u"index") return tr("Goes to the menu.");
        const QString target = activeLayout().resolveTarget(a.data);
        const vt::layout::Page *p = activeLayout().page(target);
        return p ? tr("Opens the %1 screen.").arg(p->name) : tr("Opens another screen.");
    }
    if (type == u"command") {
        static const QHash<QString, const char *> plain{
            {u"openLabelUtility"_s, QT_TR_NOOP("Opens the ViewTouch Label Utility & Report Designer.")},
            {u"openLabelUtility"_s, QT_TR_NOOP("Opens the ViewTouch Label Utility & Report Designer.")},
            {u"sendOrder"_s, QT_TR_NOOP("Sends the new items to the kitchen and bar.")},
            {u"voidItem"_s, QT_TR_NOOP("Takes the touched item off the check (after it was sent: a void, which may need a manager).")},
            {u"printReceipt"_s, QT_TR_NOOP("Prints the check for the guest.")},
            {u"closeCheck"_s, QT_TR_NOOP("Closes the paid check.")},
            {u"printPrivacyNotice"_s, QT_TR_NOOP("Prints the store's privacy notice for a customer who asks.")},
            {u"itemReturn"_s, QT_TR_NOOP("Item return: find the old sale, or scan the item and give back its price (a manager approves).")},
            {u"storePrice"_s, QT_TR_NOOP("The other store's price: the retail items on the sale at the price of the store this one takes its prices from (a discount).")},
            {u"removePayment"_s, QT_TR_NOOP("Takes off the touched payment.")},
            {u"noSale"_s, QT_TR_NOOP("Opens the cash drawer without a sale (it's recorded).")},
            {u"times"_s, QT_TR_NOOP("×: type how many, touch ×, then scan or touch the item: that many on one line.")},
            {u"xReport"_s, QT_TR_NOOP("Prints an X report: today's sales and drawers so far, nothing closed or reset.")},
            {u"openBluetooth"_s, QT_TR_NOOP("Pairs a Bluetooth scanner: on a tablet, opens Android's Bluetooth screen without leaving ViewTouch.")},
            {u"logout"_s, QT_TR_NOOP("Logs you out. Your open check opens again when you log back in.")},
            {u"clockIn"_s, QT_TR_NOOP("Starts your shift.")},
            {u"clockOut"_s, QT_TR_NOOP("Ends your shift.")},
            {u"startQuick"_s, QT_TR_NOOP("Starts a quick check (no table).")},
            {u"startTakeout"_s, QT_TR_NOOP("Starts a takeout order.")},
            {u"startDelivery"_s, QT_TR_NOOP("Starts a delivery order.")},
            {u"releaseCheck"_s, QT_TR_NOOP("Puts the check away (it stays open).")},
            {u"newTableCheck"_s, QT_TR_NOOP("Opens another check at this table.")},
            {u"anotherRound"_s, QT_TR_NOOP("Orders the drinks sent last again.")},
            {u"repeatRound"_s, QT_TR_NOOP("Repeat round: rings again the drinks of this check's last Send, with their choices.")},
            {u"sameAgain"_s, QT_TR_NOOP("Same again: rings the newest drink on the check once more, with its choices.")},
            {u"undoLast"_s, QT_TR_NOOP("Puts back the item just taken off.")},
            {u"repeatLine"_s, QT_TR_NOOP("Adds one more of the touched item, made the same way.")},
            {u"addComment"_s, QT_TR_NOOP("Adds a note for the kitchen.")},
            {u"rush"_s, QT_TR_NOOP("Tells the kitchen to make this check first.")},
            {u"allergies"_s, QT_TR_NOOP("Marks what the guest is allergic to: the kitchen sees it, and items with it are marked.")},
            {u"vip"_s, QT_TR_NOOP("Marks this check VIP for the kitchen.")},
            {u"fireCourse"_s, QT_TR_NOOP("Tells the kitchen to start the next course.")},
            {u"toggleBreak"_s, QT_TR_NOOP("Starts or ends your break.")},
            {u"cashOutTips"_s, QT_TR_NOOP("Pays you the card tips you're owed, from the drawer.")},
            {u"askForTip"_s, QT_TR_NOOP("Shows tip choices to the guest on the customer screen.")},
            {u"openTab"_s, QT_TR_NOOP("Opens a bar tab under the name typed.")},
            {u"coupon"_s, QT_TR_NOOP("Gives the check a coupon's discount: its code typed or scanned.")},
            {u"holdCard"_s, QT_TR_NOOP("Holds the guest's card for the tab on the card reader (nothing is charged yet).")},
            {u"cardOnFile"_s, QT_TR_NOOP("The tab's held card: hold one, charge it with a tip, or let it go.")},
            {u"chooseFloorPlan"_s, QT_TR_NOOP("Chooses tonight's floor plan for every screen (a manager).")},
            {u"logDelivery"_s, QT_TR_NOOP("Log Delivery: vendor, invoice # and amount for tonight's cover sheet. Paid in cash, it comes out of the drawer.")},
            {u"contestOffer"_s, QT_TR_NOOP("Contest Entry: the guest screen asks this guest to enter the contest; no sale needed.")},
            {u"separateDeposit"_s, QT_TR_NOOP("Separate Deposits: a house payment or cig promo check, kept apart from the day's cash.")},
            {u"quickLabel"_s, QT_TR_NOOP("Quick Label: type up to 3 lines and print them on a label (anyone).")},
            {u"directvKeypad"_s, QT_TR_NOOP("TV channel number pad: type a channel and tune this button's DIRECTV box to it.")},
        };
        const QString name = a.str(u"name");
        if (name == u"openDepartment")
            return tr("Rings the amount typed on the keypad in %1.")
                .arg(a.data.value(u"args").toObject().value(u"department").toString());
        if (const auto it = plain.constFind(name); it != plain.constEnd())
            return tr(it.value());
        // Else the editor's name for it.
        for (const QJsonValue &t : vt::layout::schema::actionTypes())
            for (const QJsonValue &f : t.toObject().value(u"fields"_s).toArray())
                for (const QJsonValue &o : f.toObject().value(u"options"_s).toArray())
                    if (o.toObject().value(u"value"_s).toString() == name)
                        return QCoreApplication::translate("Schema", o.toObject().value(u"text"_s).toString().toUtf8().constData()) + u'.';
        return name;
    }
    return {};
}

void LayoutController::explain(const QString &zoneId)
{
    if (editing())
        return;
    for (const Layout::PlacedZone &pz : shown().zones) {
        if (pz.zone->id != zoneId)
            continue;
        QStringList steps;
        for (const Action &a : pz.zone->actions)
            if (const QString d = describeAction(a); !d.isEmpty())
                steps << d;
        const QString title = pz.zone->label.isEmpty() ? pz.zone->name : pz.zone->label;
        explanation_ = {{u"title"_s, QString(title).replace(u'\n', u' ')},
                        {u"text"_s, steps.isEmpty() ? tr("This button doesn't do anything yet.")
                                                    : steps.join(u'\n')}};
        emit explanationChanged();
        return;
    }
}

void LayoutController::clearExplanation()
{
    if (explanation_.isEmpty())
        return;
    explanation_.clear();
    emit explanationChanged();
}

void LayoutController::setStatus(const QString &text)
{
    status_ = text;
    emit statusChanged();
}


void LayoutController::pollSysStatus()
{
    int newBatt = batteryLevel_;
    bool newChg = batteryCharging_;
    int newWifi = wifiStrength_;

#ifdef Q_OS_ANDROID
    QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (activity.isValid()) {
        jint b = QJniObject::callStaticMethod<jint>(
            "org/viewtouch/pos/Kiosk", "batteryInfo",
            "(Landroid/app/Activity;)I", activity.object<jobject>());
        if (b >= 0) {
            newChg = (b >= 1000);
            newBatt = b % 1000;
        }
        jint w = QJniObject::callStaticMethod<jint>(
            "org/viewtouch/pos/Kiosk", "wifiInfo",
            "(Landroid/app/Activity;)I", activity.object<jobject>());
        newWifi = (w >= 0) ? int(w) : 0;
    }
#else
    newBatt = -1;
    newChg = false;
    static int adbTick = 0;
    if (++adbTick % 6 == 1) QProcess::startDetached(u"/usr/local/bin/vt-adb-ensure"_s, {});
    QFile wf(u"/proc/net/wireless"_s);
    if (wf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QStringList lines = QString::fromUtf8(wf.readAll()).split(u'\n', Qt::SkipEmptyParts);
        if (lines.size() >= 3) {
            const QStringList parts = lines.at(2).simplified().split(u' ');
            if (parts.size() >= 3) {
                QString linkStr = parts.at(2);
                linkStr.remove(u'.');
                const int link = linkStr.toInt();
                newWifi = std::clamp((link * 100) / 70, 0, 100);
            }
        } else {
            newWifi = 100;
        }
    }
#endif

    if (newBatt != batteryLevel_ || newChg != batteryCharging_ || newWifi != wifiStrength_) {
        batteryLevel_ = newBatt;
        batteryCharging_ = newChg;
        wifiStrength_ = newWifi;
        emit sysStatusChanged();
    }
}

void LayoutController::jumpToPage(const QString &p) { if (!p.isEmpty()) navigate(Navigator::Mode::Replace, p); }
