#include "app/ilsa_sync.hh"
#include "app/legacy_history.hh"
#include "app/eod_archive.hh"
#include "app/pos_json.hh"
#include "billboard.hh"
#include "joincontroller.hh"
#include "stationcontroller.hh"
#include "language.hh"
#include "layoutcontroller.hh"
#include "layout/retail_rows.hh"
#include "serialscanner.hh"
#include "app/i18n.hh"
#include "net/stripe_api.hh"
#include "net/pax_terminal.hh"
#include "net/discovery.hh"
#include "net/layout_hub.hh"
#include "net/build_info.hh"
#include "net/pos_server.hh"
#include "net/standby.hh"
#include "net/protocol.hh"
#include "net/remote_session.hh"
#include "net/tablet_care.hh"
#include "net/stress.hh"
#include "print/day_summary.hh"
#include "print/printer_monitor.hh"
#include "print/printer_finder.hh"
#include "print/spooler.hh"
#include "print/ticket_printer.hh"
#include "storage/async_writer.hh"
#include "app/pos_demo.hh"
#include "storage/backup.hh"
#include "storage/sealed.hh"
#include "storage/layout_store.hh"
#include "storage/pos_store.hh"
#include "storage/report_export.hh"

#include <QCommandLineParser>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <functional>
#include <QLocale>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QScreen>
#include <QSet>
#include <memory>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QtQml/qqmlextensionplugin.h>
extern void     qml_register_types_ViewTouch();

#include <QFile>
static void vtmLoadModuleQml(QQmlApplicationEngine& eng, const char* name) {
    volatile auto reg = &qml_register_types_ViewTouch;
    reg();
    eng.addImportPath(QStringLiteral("qrc:/"));
    eng.addImportPath(QStringLiteral("qrc:/qt/qml"));
    const QString p1 = QStringLiteral(":/qt/qml/ViewTouch/ui/qml/%1.qml").arg(name);
    const QString p2 = QStringLiteral(":/ViewTouch/ui/qml/%1.qml").arg(name);
    if (QFile::exists(p1)) eng.load(QUrl(QStringLiteral("qrc") + p1));
    else eng.load(QUrl(QStringLiteral("qrc") + p2));
}

#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QSysInfo>
#include <QStorageInfo>
#include <QRegularExpression>
#include <QTimer>

#ifdef Q_OS_UNIX
#include <termios.h>
#include <unistd.h>
#endif
#include <QTemporaryDir>
#include <QtQml/qqmlextensionplugin.h>

#ifdef Q_OS_ANDROID
#include <QFontDatabase>
#include <QJniObject>
#include <QtCore/qnativeinterface.h>
#endif

#ifdef Q_OS_UNIX
#include <QSocketNotifier>
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>
#endif

Q_IMPORT_QML_PLUGIN(ViewTouchPlugin)

using namespace Qt::StringLiterals;

namespace {

struct Options {
    QCommandLineOption config{u"config"_s,
        u"Read options from <file>: one \"option = value\" per line (\"serve = yes\" for switches)."_s, u"file"_s};
    QCommandLineOption dataDir{u"data-dir"_s,
        u"Where the database, backups and printouts live (default: %1)."_s.arg(defaultDataDir()), u"dir"_s};
    QCommandLineOption db{u"db"_s, u"SQLite database (default: <data dir>/viewtouch.db)."_s, u"file"_s};
    QCommandLineOption layout{u"layout"_s,
        u"Show pages from <dir> instead of the database. Saving in the editor still writes to the database."_s, u"dir"_s};
    QCommandLineOption resetLayout{u"reset-layout"_s, u"Replace the saved pages with the built-in starter pages."_s};
    QCommandLineOption resetMenu{u"reset-menu"_s,
        u"Replace the menu, employees and settings with the built-in starter data (checks are kept)."_s};
    QCommandLineOption serve{u"serve"_s, u"Also serve remote terminals."_s};
    QCommandLineOption port{u"port"_s, u"Port to serve terminals on (default %1)."_s.arg(vt::net::DefaultPort), u"port"_s};
    QCommandLineOption listen{u"listen"_s, u"Address to serve on (default: all)."_s, u"address"_s};
    QCommandLineOption headless{u"headless"_s, u"Serve without a screen of its own (use with --serve)."_s};
    QCommandLineOption connect{u"connect"_s,
        u"Run as a terminal of the server at <host[:port]>, or \"auto\": the one it paired with, else "
        "find and pair with one on screen."_s, u"host"_s};
    QCommandLineOption pair{u"pair"_s,
        u"Pair this terminal with the --connect server using <code> from Manager → Terminals."_s, u"code"_s};
    QCommandLineOption terminal{u"terminal"_s, u"This terminal's name (default: the computer's name)."_s, u"name"_s};
    QCommandLineOption login{u"login"_s, u"Log in with <pin> at startup (testing)."_s, u"pin"_s};
    QCommandLineOption page{u"page"_s, u"Open page <id> at startup."_s, u"id"_s};
    QCommandLineOption station{u"station"_s,
        u"The home screen of a computer only for ViewTouch: starts ViewTouch (again if it stops), with icons for "
        "the network, updates, restarting... (vtmodern-station.service)."_s};
    QCommandLineOption afterLogin{u"after-login"_s,
        u"After the first login, open page <id> (\"setup\": the setup guide)."_s, u"id"_s};
    QCommandLineOption edit{u"edit"_s, u"Start in edit mode (with --login and a manager's PIN)."_s};
    QCommandLineOption select{u"select"_s, u"In edit mode, select these zones (comma separated)."_s, u"ids"_s};
    QCommandLineOption size{u"size"_s, u"Window size, e.g. 1280x720."_s, u"WxH"_s, u"1280x720"_s};
    QCommandLineOption screenshot{u"screenshot"_s, u"Render, save a PNG to <file>, and exit."_s, u"file"_s};
    QCommandLineOption kiosk{u"kiosk"_s, u"Full screen with no mouse pointer and no way out (touch screens)."_s};
    QCommandLineOption standby{u"standby"_s,
        u"Be the store's standby server: keep a live copy of the main server's data, ready to take over if it "
         "stops (a manager does it from any screen). <server>: the main server's address, or auto. The first "
         "time, add --pair with a code from Manager -> Terminals."_s, u"server"_s};
    QCommandLineOption pairOnly{u"pair-only"_s,
        u"With --standby and --pair: pair, save it, and exit (vtmodern-setup; the service then runs it)."_s};
    QCommandLineOption factoryReset{u"factory-reset"_s,
        u"Back to a fresh install: back up the database, then delete it (sales, customers, staff, menu, pages, "
         "settings). The next start begins with the starter set. Backups and saved exports stay. ViewTouch must "
         "not be running."_s};
    QCommandLineOption demoData{u"demo-data"_s,
        u"Fill a store that has no sales yet with demo history (two months, and the same months last year), "
         "customers, gift cards, a schedule and a waitlist, then exit."_s};
    QCommandLineOption customerDisplay{u"customer-display"_s,
        u"Show the order and total to the guest: window (a full-screen window on the second monitor), split (one "
         "window across two monitors, as a kiosk has), auto (split with --kiosk, else window) or off."_s,
        u"mode"_s, u"off"_s};
    QCommandLineOption selfOrder{u"self-order"_s,
        u"This screen is a self-order kiosk: guests order on their own and pay at the counter. A manager's PIN "
         "(hold the top-left corner) ends it. Also set per terminal in Manager -> Terminals."_s};
    QCommandLineOption touchKeyboard{u"touch-keyboard"_s,
        u"Show an on-screen keyboard for text fields: yes or no (default: the terminal's setting, "
          "Manager -> Terminals; on, except on Android, which has its own)."_s, u"yes|no"_s};
    QCommandLineOption screen{u"screen"_s,
        u"Pages for this screen: phone (phone versions, portrait), standard, auto "
        "(phones get phone pages; the default on Android), timeClock (only clocking in and out "
        "and schedules), or billboard (a TV showing the guest screen's pictures and videos, nothing "
        "else; with --pair it is paired as one). Overrides Manager → Terminals."_s, u"mode"_s};
    QCommandLineOption windowed{u"windowed"_s,
        u"Start in a window instead of full screen (also with --size). F11 switches either way."_s};
    QCommandLineOption backupDir{u"backup-dir"_s, u"Where backups go (default: <data dir>/backups)."_s, u"dir"_s};
    QCommandLineOption backupKeep{u"backup-keep"_s, u"Backups to keep (default 30; 0 = all)."_s, u"count"_s, u"30"_s};
    QCommandLineOption backupEvery{u"backup-every"_s,
        u"Hours between automatic backups (default 24; 0 = only at End of Day)."_s, u"hours"_s, u"24"_s};
    QCommandLineOption exportDir{u"export-dir"_s,
        u"Where reports are saved as CSV / PDF (default: <data dir>/exports)."_s, u"dir"_s};
    QCommandLineOption backup{u"backup"_s, u"Back up the database now (safe while ViewTouch runs) and exit."_s};
    QCommandLineOption exportReports{u"export-reports"_s,
        u"Write every report (as Reports shows it) for each business day as JSON files in <dir>, for the web "
         "reporting page (vt-web-reports), and exit. Safe while ViewTouch runs: the database is only read. "
         "Days: --from and --to (default: the day still open)."_s, u"dir"_s};
    QCommandLineOption eodPdf{u"eod-pdf"_s,
        u"With --export-reports: also draw each closed day's End of Day reports (as kept that night) in today's "
         "End of Day PDF layout, '<date> day <id> (today's layout).pdf' in <dir>. The archived PDFs aren't touched."_s};
    QCommandLineOption reportsFrom{u"from"_s, u"With --export-reports: the first business day (YYYY-MM-DD)."_s,
        u"date"_s};
    QCommandLineOption reportsTo{u"to"_s, u"With --export-reports: the last business day (YYYY-MM-DD)."_s,
        u"date"_s};
    QCommandLineOption pairingCode{u"pairing-code"_s,
        u"Ask the ViewTouch server running on this machine (same --data-dir) for a code to pair a "
        "terminal with, print it, and exit."_s};
    QCommandLineOption restore{u"restore"_s,
        u"Put backup <file> in place of the database and exit. ViewTouch must not be running. An encrypted "
         "backup (.vtbak) asks for the backup password (or reads VTM_BACKUP_PASSWORD)."_s, u"file"_s};

    QCommandLineOption stress{u"stress"_s,
        u"A live stress test: a busy dinner on a throwaway store (a new folder, unless --data-dir names an empty "
         "one), pretend staff working this screen and handhelds, measured as it runs; a report at the end."_s};
    QCommandLineOption stressMinutes{u"stress-minutes"_s, u"How long the stress test runs (default 10)."_s,
        u"minutes"_s, u"10"_s};
    QCommandLineOption stressSpeed{u"stress-speed"_s,
        u"Times faster than real life (default 12: a two-hour dinner in ten minutes)."_s, u"times"_s, u"12"_s};
    QCommandLineOption stressServers{u"stress-servers"_s, u"Pretend servers (default 6)."_s, u"count"_s, u"6"_s};
    QCommandLineOption stressHours{u"stress-hours"_s,
        u"A whole business day this long instead (6 or more: a lunch rush and a dinner rush), at --stress-speed; "
         "ends with everyone counting their bank and End of Day."_s, u"hours"_s};
    QCommandLineOption stressLoad{u"stress-load"_s,
        u"Times the staff, tables, guests and handhelds (default 1; up to 5)."_s, u"times"_s, u"1"_s};
    QCommandLineOption stressExit{u"stress-exit"_s, u"Quit when the stress test is done (exit code 0: passed)."_s};

    static QString defaultDataDir() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation); }
};

// Command-line options, with defaults from a --config file. The command line
// wins over the file.
class Args {
public:
    explicit Args(const QCommandLineParser &cli) : cli_(cli) {}

    bool loadConfig(const QString &file, const QList<QCommandLineOption> &known, QString *error)
    {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            *error = u"Cannot read %1: %2"_s.arg(file, f.errorString());
            return false;
        }
        QStringList names;
        for (const QCommandLineOption &o : known)
            names += o.names();
        int lineNo = 0;
        while (!f.atEnd()) {
            ++lineNo;
            const QString line = QString::fromUtf8(f.readLine()).trimmed();
            if (line.isEmpty() || line.startsWith(u'#') || line.startsWith(u';') || line.startsWith(u'['))
                continue;
            const qsizetype eq = line.indexOf(u'=');
            const QString key = (eq < 0 ? line : line.left(eq)).trimmed();
            QString value = eq < 0 ? u"yes"_s : line.mid(eq + 1).trimmed();
            if (value.size() >= 2 && value.startsWith(u'"') && value.endsWith(u'"'))
                value = value.mid(1, value.size() - 2);
            if (!names.contains(key) || key == u"config") {
                *error = u"%1 line %2: unknown option \"%3\""_s.arg(file).arg(lineNo).arg(key);
                return false;
            }
            config_.insert(key, value);
        }
        return true;
    }

    bool isSet(const QCommandLineOption &o) const
    {
        if (cli_.isSet(o))
            return true;
        const QString name = o.names().constFirst();
        if (!config_.contains(name))
            return false;
        const QString v = config_.value(name).toLower();
        if (o.valueName().isEmpty())   // a switch
            return !(v == u"no" || v == u"false" || v == u"off" || v == u"0");
        return !v.isEmpty();
    }

    // A default for an option given neither on the command line nor in the file.
    void setDefault(const QCommandLineOption &o, const QString &value)
    {
        if (!cli_.isSet(o) && !config_.contains(o.names().constFirst()))
            config_.insert(o.names().constFirst(), value);
    }

    QString value(const QCommandLineOption &o) const
    {
        if (cli_.isSet(o))
            return cli_.value(o);
        const QString v = config_.value(o.names().constFirst());
        return !v.isEmpty() ? v : o.defaultValues().value(0);
    }

private:
    const QCommandLineParser &cli_;
    QHash<QString, QString> config_;
};

QString dataDirOf(const Args &cli, const Options &o)
{
    return cli.isSet(o.dataDir) ? cli.value(o.dataDir) : Options::defaultDataDir();
}

QString dbPathOf(const Args &cli, const Options &o)
{
    return cli.isSet(o.db) ? cli.value(o.db) : QDir(dataDirOf(cli, o)).filePath(u"viewtouch.db"_s);
}

// Where a running server listens for commands from this machine: in its data
// folder, or (socket paths are limited to ~100 bytes) a short name for it in
// the runtime folder.
QString controlSocketOf(const Args &cli, const Options &o)
{
    const QString dir = QDir(dataDirOf(cli, o)).absolutePath();
    const QString inData = QDir(dir).filePath(u"control.sock"_s);
    if (QFile::encodeName(inData).size() < 100)
        return inData;
    const QByteArray id = QCryptographicHash::hash(dir.toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
    return QDir(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation))
        .filePath(u"vtmodern-%1.sock"_s.arg(QString::fromLatin1(id)));
}

QString backupDirOf(const Args &cli, const Options &o)
{
    return cli.isSet(o.backupDir) ? cli.value(o.backupDir) : QDir(dataDirOf(cli, o)).filePath(u"backups"_s);
}

void say(vt::app::PosSession &pos, const QString &text)
{
    emit pos.notice(text);
}

// Wait (running events) until `condition` holds or `msec` pass.
template <typename Condition>
bool waitUntil(Condition condition, int msec)
{
    QEventLoop loop;
    QTimer poll;
    QTimer timeout;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (condition())
            loop.quit();
    });
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start(20);
    timeout.start(msec);
    if (!condition())
        loop.exec();
    return condition();
}

#ifdef Q_OS_ANDROID
// Phone pages are portrait; standard ones landscape.
void requestOrientation(bool portrait)
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([portrait] {
        const QJniObject activity = QNativeInterface::QAndroidApplication::context();
        constexpr jint SENSOR_LANDSCAPE = 6;
        constexpr jint SENSOR_PORTRAIT = 7;
        activity.callMethod<void>("setRequestedOrientation", "(I)V", portrait ? SENSOR_PORTRAIT : SENSOR_LANDSCAPE);
    });
}

// A POS screen must not go dark between orders.
// On: the screen stays on (tablets, registers). Off: it sleeps like a
// phone's (a handheld; LayoutController::screenStaysOn).
void keepScreenOn(bool on = true)
{
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([on] {
        const QJniObject activity = QNativeInterface::QAndroidApplication::context();
        const QJniObject window = activity.callObjectMethod("getWindow", "()Landroid/view/Window;");
        constexpr jint FLAG_KEEP_SCREEN_ON = 0x00000080;
        window.callMethod<void>(on ? "addFlags" : "clearFlags", "(I)V", FLAG_KEEP_SCREEN_ON);
    });
}
#endif

// Full screen unless asked for a window (or a window size, or a picture).
void present(QQuickWindow *window, const Args &cli, const Options &o)
{
    const bool inWindow = !cli.isSet(o.kiosk)
                          && (cli.isSet(o.windowed) || cli.isSet(o.size) || cli.isSet(o.screenshot));
    if (!inWindow) {
        // Full screen on the main (primary) monitor: put there by its exact place first, so the desktop
        // can't open it on the other monitor (2026-11-06: the register opened on the guest monitor).
        const auto fill = [window] {
            QScreen *main = QGuiApplication::primaryScreen();
            if (main && window->screen() != main)
                window->setScreen(main);
            if (main)
                window->setGeometry(main->geometry());
            window->showFullScreen();
        };
        fill();
        // A monitor swapped or its resolution changed: fill the (new) screen again. Full screen is only
        // worked out when it's turned on, so it's turned off and on again on the main screen. The screen
        // changes this causes itself are ignored, and after 4 tries in a minute it stops: a desktop that
        // keeps moving the window back made it jump between the monitors without end.
        struct Fit { bool busy = false; QList<qint64> tries; QTimer *timer = nullptr; };
        auto fit = std::make_shared<Fit>();
        fit->timer = new QTimer(window);
        fit->timer->setSingleShot(true);
        fit->timer->setInterval(800);
        QObject::connect(fit->timer, &QTimer::timeout, window, [window, fill, fit] {
            if (window->visibility() == QWindow::Hidden)
                return;
            QScreen *main = QGuiApplication::primaryScreen();
            if (main && window->screen() == main && window->geometry() == main->geometry()
                && window->visibility() == QWindow::FullScreen)
                return;   // already right
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            fit->tries.removeIf([now](qint64 t) { return now - t > 60 * 1000; });
            if (fit->tries.size() >= 4) {
                qWarning().noquote() << "Couldn't keep the register full screen on"
                                     << (main ? main->name() : u"(no screen)"_s) << "- stopped trying (Screen check shows why).";
                return;
            }
            fit->tries << now;
            fit->busy = true;
            window->showNormal();
            fill();
            QTimer::singleShot(1500, window, [fit] { fit->busy = false; });
        });
        const auto refit = [fit] {
            if (!fit->busy)
                fit->timer->start();   // several changes at once: one refit
        };
        auto watched = std::make_shared<QSet<QScreen *>>();
        const auto watch = [window, refit, watched](QScreen *screen) {
            if (screen && !watched->contains(screen)) {
                watched->insert(screen);
                QObject::connect(screen, &QScreen::geometryChanged, window, refit);
                QObject::connect(screen, &QObject::destroyed, window, [watched, screen] { watched->remove(screen); });
            }
        };
        watch(window->screen());
        QObject::connect(window, &QWindow::screenChanged, window, [watch, refit](QScreen *s) { watch(s); refit(); });
        QObject::connect(qGuiApp, &QGuiApplication::primaryScreenChanged, window, [watch, refit](QScreen *s) { watch(s); refit(); });
        QObject::connect(qGuiApp, &QGuiApplication::screenAdded, window, [refit](QScreen *) { refit(); });
        QObject::connect(qGuiApp, &QGuiApplication::screenRemoved, window, [refit](QScreen *) { refit(); });
    }
    if (cli.isSet(o.kiosk) && !QGuiApplication::overrideCursor())
        QGuiApplication::setOverrideCursor(Qt::BlankCursor);
}

// Startup page/edit options, then the window. Returns the engine (null when
// the window could not be created).
// Exit status of a kiosk a manager closed: vtmodern-kiosk.service does not
// restart on it (RestartPreventExitStatus).
constexpr int kKioskClosed = 64;
// A standby that took over serves the store from then on (headless); a
// server that finds the store already served elsewhere becomes the standby.
constexpr int kTookOver = 66;
constexpr int kBecomeStandby = 67;
// ... unless this computer may not become a standby (vt-site STANDBY_ALLOWED=no, Hardware
// Configuration > Site Setup; VT_STANDBY_ALLOWED for vtmodern): it says so and stops with this status.
constexpr int kStandbyRefused = 68;
bool gServeHeadless = false;
// VT_STANDBY_ALLOWED: no / off / false / 0 = no; not set (servers paired before the setting) = yes.
bool standbyAllowed()
{
    const QString v = qEnvironmentVariable("VT_STANDBY_ALLOWED").trimmed().toLower();
    return !(v == u"no"_s || v == u"off"_s || v == u"false"_s || v == u"0"_s);
}
// On screen in the store's language; in the log always in English (vt-server looks for it there).
QString standbyRefusedText(const QString &host, bool translated = true)
{
    if (!translated)
        return u"Another computer is already running this store at %1. This computer is set not to become its "
               "standby (Hardware Configuration / vt-site)."_s.arg(host);
    return QCoreApplication::translate("main", "Another computer is already running this store at %1. "
                                               "This computer is set not to become its standby "
                                               "(Hardware Configuration / vt-site).").arg(host);
}
// The refusal on this computer's screen (when it has one) until someone taps Close, or a minute.
void showStandbyRefused(const QString &text)
{
    if (QGuiApplication::platformName() == u"offscreen"_s || QGuiApplication::platformName() == u"minimal"_s)
        return;
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{u"message"_s, text}});
    engine.loadData(QByteArrayLiteral(R"(
import QtQuick
import QtQuick.Window
Window {
    id: win
    required property string message
    visible: true
    visibility: Window.FullScreen
    color: "#1b1f27"
    title: "ViewTouch"
    Column {
        anchors.centerIn: parent
        width: Math.min(win.width - 80, 1100)
        spacing: 36
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            color: "white"
            font.pixelSize: 30
            font.bold: true
            text: win.message
        }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            width: 220; height: 72; radius: 12
            color: "#343c49"
            Text { anchors.centerIn: parent; text: qsTr("Close"); color: "white"; font.pixelSize: 26 }
            MouseArea { anchors.fill: parent; onClicked: Qt.quit() }
        }
    }
}
)"));
    if (engine.rootObjects().isEmpty())
        return;
    QEventLoop loop;
    QObject::connect(&engine, &QQmlEngine::quit, &loop, &QEventLoop::quit);
    QTimer::singleShot(60'000, &loop, &QEventLoop::quit);
    loop.exec();
}
// The store's main server answering for `storeId` on the network, if any.
std::optional<vt::net::FoundServer> findMainServer(const QString &storeId, const QByteArray &key, int waitMs, quint16 port);
// Seconds without word from the main server before the standby takes over.
constexpr int kTakeOverSeconds = 20;
// Exit status of a factory reset from the Manager page: main wipes the
// database and starts again (systemd restarts the services on it).
constexpr int kFactoryReset = 65;

std::unique_ptr<QQmlApplicationEngine> showUi(const Args &cli, const Options &o, LayoutController &controller)
{
#ifdef Q_OS_ANDROID
    QObject::connect(&controller, &LayoutController::formFactorChanged, &controller,
                     [&controller] { keepScreenOn(controller.screenStaysOn()); });
    keepScreenOn(controller.screenStaysOn());
#endif
    const bool kiosk = cli.isSet(o.kiosk);
    QObject::connect(&controller, &LayoutController::closeRequested, qApp, [kiosk] {
        qInfo("Closed by a manager");
#ifdef Q_OS_ANDROID
        // A tablet only for ViewTouch (Kiosk.kt): a tablet again until it restarts.
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread([] {
            QJniObject::callStaticMethod<void>("org/viewtouch/pos/Kiosk", "leave", "(Landroid/app/Activity;)V",
                                               QNativeInterface::QAndroidApplication::context().object());
        }).waitForFinished();
#endif
        QCoreApplication::exit(kiosk ? kKioskClosed : 0);
    });
#ifdef Q_OS_ANDROID
    controller.setAutoFormFactor(true);
    QObject::connect(&controller, &LayoutController::formFactorChanged, &controller,
                     [&controller] { requestOrientation(controller.formFactor() == u"phone"); });
    requestOrientation(controller.formFactor() == u"phone");
#endif
    controller.setExportDirectory(cli.isSet(o.exportDir) ? cli.value(o.exportDir)
                                                         : QDir(dataDirOf(cli, o)).filePath(u"exports"_s));
    if (cli.isSet(o.screen)) {
        controller.setFormFactorOverride(cli.value(o.screen));
        if (cli.value(o.screen) == u"auto")
            controller.setAutoFormFactor(true);   // try it on a desktop by resizing the window
    }
    if (cli.isSet(o.afterLogin))
        controller.setAfterLogin(cli.value(o.afterLogin));
    if (cli.isSet(o.page) && !controller.showPage(cli.value(o.page)))
        qWarning().noquote() << "Cannot open page" << cli.value(o.page);
    if (cli.isSet(o.edit) && controller.requestEditMode()) {   // needs --login with a manager PIN
        if (cli.isSet(o.select))
            controller.editor()->selectOnly(cli.value(o.select).split(u','));
    }

    const QStringList size = cli.value(o.size).split(u'x');
    const int width = size.value(0).toInt();
    const int height = size.value(1).toInt();
    // The customer display: a window of its own, or (a kiosk's one window
    // stretched over two monitors) the second monitor's part of the window.
    QString display = cli.value(o.customerDisplay);
    if (display == u"auto")
        display = cli.isSet(o.kiosk) ? u"split"_s : u"window"_s;
    auto engine = std::make_unique<QQmlApplicationEngine>();
    vt::ui::followLanguage(engine.get(), &controller);
    QObject::connect(engine.get(), &QQmlApplicationEngine::objectCreationFailed,
                     qApp, [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);
    engine->setInitialProperties({
        {u"controller"_s, QVariant::fromValue(&controller)},
        {u"kiosk"_s, cli.isSet(o.kiosk)},
        {u"keyboardFlag"_s, cli.isSet(o.touchKeyboard) ? (cli.value(o.touchKeyboard) != u"no" ? u"on"_s : u"off"_s) : QString()},
        {u"customerDisplay"_s, display == u"split"},
        {u"customerDisplayAt"_s, [] {
             // The leftmost monitor's width: the POS stays on it.
             QList<QScreen *> screens = QGuiApplication::screens();
             if (screens.size() < 2)
                 return 0;
             std::ranges::sort(screens, {}, [](QScreen *s) { return s->geometry().x(); });
             return screens.first()->geometry().width();
         }()},
        {u"width"_s, width > 0 ? width : 1280},
        {u"height"_s, height > 0 ? height : 720},
    });
    engine->addImportPath(u"qrc:/"_s);
    engine->load(QUrl(u"qrc:/ViewTouch/ui/qml/Main.qml"_s));

    auto *window = engine->rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine->rootObjects().first());
    if (!window)
        return nullptr;
    present(window, cli, o);
    if (display == u"window" && controller.pos()) {
        engine->setInitialProperties({{u"pos"_s, QVariant::fromValue(controller.pos())},
                                      {u"controller"_s, QVariant::fromValue(&controller)}});
        engine->load(QUrl(u"qrc:/ViewTouch/ui/qml/CustomerDisplayWindow.qml"_s));
        auto *guest = qobject_cast<QQuickWindow *>(engine->rootObjects().constLast());
        const QList<QScreen *> screens = QGuiApplication::screens();
        if (guest && guest != window && screens.size() > 1) {
            // The monitor the POS isn't on.
            QScreen *other = screens.at(0) == window->screen() ? screens.at(1) : screens.at(0);
            guest->setScreen(other);
            guest->setGeometry(other->geometry());
            guest->showFullScreen();
        } else if (!guest) {
            qWarning("Could not open the customer display");
        }
    }
    if (cli.isSet(o.screenshot)) {
        const QString file = cli.value(o.screenshot);
        QTimer::singleShot(1000, window, [window, file] {
            const bool ok = window->grabWindow().save(file);
            if (!ok)
                qCritical().noquote() << "Could not write" << file;
            QCoreApplication::exit(ok ? 0 : 1);
        });
    }
    return engine;
}

// --- a terminal of a remote server ---------------------------------------------------------

// A name to suggest for this terminal: the computer's name, or on a tablet
// its model ("Galaxy Tab A8").
QString suggestedTerminalName(const Args &cli, const Options &o)
{
    if (cli.isSet(o.terminal))
        return cli.value(o.terminal);
#ifdef Q_OS_ANDROID
    const QString model = QJniObject::getStaticObjectField("android/os/Build", "MODEL", "Ljava/lang/String;").toString();
    if (!model.isEmpty())
        return model;
#endif
    return QSysInfo::machineHostName();
}

// The Join screen: find a store, pair with the manager's code. Nothing when
// the window is closed.
std::optional<vt::net::Credentials> joinStore(const Args &cli, const Options &o, const QString &address,
                                              const QString &problem)
{
    JoinController join(suggestedTerminalName(cli, o), address, problem);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{u"join"_s, QVariant::fromValue(&join)}, {u"kiosk"_s, cli.isSet(o.kiosk)}});
    engine.addImportPath(u"qrc:/"_s);
    engine.load(QUrl(u"qrc:/ViewTouch/ui/qml/JoinWindow.qml"_s));
    auto *window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    if (!window)
        return std::nullopt;
    present(window, cli, o);
    if (cli.isSet(o.screenshot)) {
        const QString file = cli.value(o.screenshot);
        QTimer::singleShot(1500, window, [window, file] {
            window->grabWindow().save(file);
            QCoreApplication::exit(0);
        });
    }
    bool joined = false;
    QEventLoop loop;   // closing the window quits the application, and this loop
    QObject::connect(&join, &JoinController::joined, &loop, [&] { joined = true; loop.quit(); });
    loop.exec();
    return joined ? std::optional(join.credentials()) : std::nullopt;
}

// The home screen of a ViewTouch computer: ViewTouch runs as its child.
int runStation(const Args &cli, const Options &o)
{
    const QString dataDir = dataDirOf(cli, o);
    vt::i18n::install(QDir(dataDir).filePath(u"translations"_s));
    StationController station(dataDir, cli.isSet(o.config) ? cli.value(o.config) : QString(), cli.isSet(o.kiosk));
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{u"station"_s, QVariant::fromValue(&station)}, {u"kiosk"_s, cli.isSet(o.kiosk)}});
    engine.addImportPath(u"qrc:/"_s);
    engine.load(QUrl(u"qrc:/ViewTouch/ui/qml/StationWindow.qml"_s));
    auto *window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    if (!window)
        return 1;
    if (cli.isSet(o.size)) {
        const QStringList wh = cli.value(o.size).split(u'x');
        if (wh.size() == 2)
            window->resize(wh[0].toInt(), wh[1].toInt());
    }
    present(window, cli, o);
    if (cli.isSet(o.screenshot)) {
        const QString file = cli.value(o.screenshot);
        QTimer::singleShot(1500, window, [window, file] {
            window->grabWindow().save(file);
            QCoreApplication::exit(0);
        });
    } else if (!station.role().isEmpty()) {
        station.startPos();   // set up already: straight into ViewTouch
    }
    return QCoreApplication::exec();
}

constexpr int kRejoin = 75;   // qApp->exit code: the server refused this device
constexpr int kRoleChanged = 76;   // ... this screen was made a billboard, or a terminal again

// A billboard (ui/cpp/billboard.hh): the store's slides full screen, nothing else, until a
// manager's PIN closes it. Returns what qApp->exit said.
int runBillboard(const Args &cli, const Options &o, vt::net::RemoteSession &remote)
{
#ifdef Q_OS_ANDROID
    keepScreenOn(true);   // Billboard.kt lets it sleep outside its hours
#endif
    BillboardController board(&remote);
    const bool kiosk = cli.isSet(o.kiosk);
    QObject::connect(&board, &BillboardController::closeRequested, qApp, [kiosk] {
        qInfo("Billboard closed by a manager");
        QCoreApplication::exit(kiosk ? kKioskClosed : 0);
    });
    // Made a terminal again in Manager -> Terminals: the store reconnects it; start again as one.
    QObject::connect(&remote, &vt::net::RemoteSession::adminChanged, qApp, [&remote] {
        if (remote.isConnected() && remote.screenMode() != u"billboard")
            QCoreApplication::exit(kRoleChanged);
    });
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
                     qApp, [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);
    engine.setInitialProperties({{u"billboard"_s, QVariant::fromValue(&board)}});
    engine.addImportPath(u"qrc:/"_s);
    engine.load(QUrl(u"qrc:/ViewTouch/ui/qml/Billboard.qml"_s));
    auto *window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    if (!window)
        return 1;
    present(window, cli, o);
    if (!QGuiApplication::overrideCursor() && !cli.isSet(o.windowed))
        QGuiApplication::setOverrideCursor(Qt::BlankCursor);   // a TV: no pointer over the pictures
    if (cli.isSet(o.screenshot)) {
        const QString file = cli.value(o.screenshot);
        QTimer::singleShot(1500, window, [window, file] {
            window->grabWindow().save(file);
            QCoreApplication::exit(0);
        });
    }
    qInfo().noquote() << "Billboard: showing the store's slides as" << remote.terminalName();
    return QCoreApplication::exec();
}

int runTerminal(const Args &cli, const Options &o)
{
    const QString dataDir = dataDirOf(cli, o);
    QDir().mkpath(dataDir);
    const QString credentialFile = QDir(dataDir).filePath(u"terminal.json"_s);
    vt::i18n::install(QDir(dataDir).filePath(u"translations"_s));   // the store's own phrases, if any
    const QString address = cli.value(o.connect) == u"auto" ? QString() : cli.value(o.connect);
    auto split = [](const QString &a) {
        QString host = a;
        quint16 port = vt::net::DefaultPort;
        if (const qsizetype colon = host.lastIndexOf(u':'); colon > 0) {
            port = quint16(host.mid(colon + 1).toUInt());
            host = host.left(colon);
        }
        return std::pair{host, port};
    };
    auto save = [&](const vt::net::Credentials &c) {
        QString error;
        if (!c.save(credentialFile, &error))
            qWarning().noquote() << "Could not save the pairing to" << credentialFile << ":" << error;
    };

    // A pairing pushed by vt-add-tablet / vt-add-billboard: used when there's none yet, or when it's
    // newer than the one saved (a TV or tablet moved to another store kept its old pairing and
    // ignored the new one: HCA's billboard, 2026-11-14).
    for (const QString &ext : {u"/sdcard/Android/data/org.viewtouch.pos/files/terminal.json"_s, u"/data/local/tmp/terminal.json"_s}) {
        if (!QFile::exists(ext))
            continue;
        const QFileInfo pushed(ext), saved(credentialFile);
        if (!saved.exists() || pushed.lastModified() > saved.lastModified()) {
            QFile::remove(credentialFile);
            if (QFile::copy(ext, credentialFile))
                QFile::setPermissions(credentialFile, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        }
        break;
    }
    std::optional<vt::net::Credentials> creds = vt::net::Credentials::load(credentialFile);
    if (creds && !creds->valid())   // a terminal needs its own key
        creds.reset();

    // --pair CODE: pair from the command line (setup scripts).
    if (cli.isSet(o.pair)) {
        if (address.isEmpty()) {
            qCritical().noquote() << "--pair needs --connect <server address>.";
            return 1;
        }
        const auto [host, port] = split(address);
        vt::net::Pairer pairer;
        bool ok = false;
        QString error;
        QEventLoop loop;
        QObject::connect(&pairer, &vt::net::Pairer::finished, &loop,
                         [&](bool success, const vt::net::Credentials &c, const QString &e) {
            ok = success;
            error = e;
            if (success)
                creds = c;
            loop.quit();
        });
        if (cli.value(o.screen) == u"billboard")   // vt-add-billboard: a billboard from the start
            pairer.setScreen(u"billboard"_s);
        pairer.start(host, port, cli.value(o.pair), suggestedTerminalName(cli, o));
        loop.exec();
        if (!ok) {
            qCritical().noquote() << "Pairing failed:" << error;
            return 1;
        }
        save(*creds);
        qInfo().noquote() << "Paired with" << creds->serverName << "as" << creds->terminalName;
        // vt-add-tablet / vt-add-billboard pair on the Pi for the device, then hand it the pairing.
        if (cli.isSet(o.pairOnly))
            return 0;
    }
    // What this screen was the last time the store said (a billboard starts as one even before the
    // store answers; Kiosk.kt starts a billboard again when the TV turns on).
    const QString roleFile = QDir(dataDir).filePath(u"screen-role.txt"_s);
    const auto savedRole = [&roleFile] {
        QFile f(roleFile);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
    };
    const auto saveRole = [&roleFile](bool billboard) {
        QSaveFile f(roleFile);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(billboard ? "billboard\n" : "terminal\n");
            f.commit();
        }
    };

    QString problem;
    for (;;) {
        if (!creds) {
            creds = joinStore(cli, o, address, problem);
            if (!creds)
                return 0;   // the Join window was closed
            save(*creds);
        }
        // An address on the command line wins over the saved one.
        if (!address.isEmpty())
            std::tie(creds->host, creds->port) = split(address);

        vt::net::RemoteSession remote(creds->terminalName);
        remote.setCredentials(*creds);
        if (cli.isSet(o.selfOrder))
            remote.setRequestedScreen(u"selfOrder"_s);
        else if (cli.value(o.screen) == u"timeClock" || cli.value(o.screen) == u"billboard")
            remote.setRequestedScreen(cli.value(o.screen));
        QObject::connect(&remote, &vt::net::RemoteSession::credentialsChanged, &remote, save);
        remote.connectTo(creds->host, creds->port);
#if defined(Q_OS_ANDROID)
        // The tablet looks after itself (debugging, updates, health, its log, a stuck connection).
        vt::net::TabletCare::captureLog();
        vt::net::TabletCare care(&remote, vt::net::TabletCare::androidPlatform());
#endif
        qInfo().noquote() << "Connecting to" << creds->host << "port" << creds->port << "as" << creds->terminalName
                          << "...";
        // A billboard (Manager -> Terminals, or --screen billboard): the slides full screen, nothing
        // else. The store decides once it answers; until then, what it said last time.
        bool billboard = cli.value(o.screen) == u"billboard" || savedRole() == u"billboard";
        if (billboard) {
            remote.waitForWelcome(10000);
            if (remote.isConnected())
                billboard = remote.screenMode() == u"billboard";
        }
        if (billboard && !remote.isRejected()) {
            saveRole(true);
            QObject::connect(&remote, &vt::net::RemoteSession::rejected, qApp, [] { QCoreApplication::exit(kRejoin); });
            const int result = runBillboard(cli, o, remote);
            if (result == kRoleChanged)
                continue;   // a terminal again: its pages
            if (result != kRejoin)
                return result;
            QFile::remove(credentialFile);
            problem = QCoreApplication::translate("main",
                "%1 no longer accepts this terminal (it was removed in Manager → Terminals). Pair it again.")
                          .arg(creds->serverName.isEmpty() ? creds->host : creds->serverName);
            creds.reset();
            continue;
        }
        // The pages as last received, so the terminal can start (showing that
        // it is offline) while the server is still out of reach.
        const QString pagesFile = QDir(dataDir).filePath(u"pages-cache.json"_s);
        auto cachePages = [pagesFile](const vt::layout::Layout &l) {
            QSaveFile f(pagesFile);
            if (f.open(QIODevice::WriteOnly)) {
                f.write(QJsonDocument(l.toJson()).toJson(QJsonDocument::Compact));
                f.commit();
            }
        };
        std::optional<vt::layout::Layout> pages;
        for (bool announced = false; !pages;) {
            if (remote.waitForWelcome(announced ? 60000 : 10000)) {
                pages = remote.layout();
                cachePages(*pages);
                break;
            }
            if (remote.isRejected())
                break;
            QFile cached(pagesFile);
            if (cached.open(QIODevice::ReadOnly))
                pages = vt::layout::Layout::fromJson(QJsonDocument::fromJson(cached.readAll()).object());
            if (!pages && !announced) {
                qWarning().noquote() << "No ViewTouch server answers at" << creds->host << "port" << creds->port
                                     << "yet; still trying.";
                announced = true;
            }
        }
        if (remote.isRejected()) {
            QFile::remove(credentialFile);
            QFile::remove(pagesFile);
            problem = QCoreApplication::translate("main",
                "%1 no longer accepts this terminal (it was removed in Manager → Terminals). Pair it again.")
                          .arg(creds->serverName.isEmpty() ? creds->host : creds->serverName);
            creds.reset();
            continue;
        }

        if (remote.isConnected())
            saveRole(remote.screenMode() == u"billboard");
        // Made a billboard in Manager -> Terminals while running: the store reconnects it, and it
        // starts again as one.
        QObject::connect(&remote, &vt::net::RemoteSession::adminChanged, qApp, [&remote] {
            if (remote.isConnected() && remote.screenMode() == u"billboard")
                QCoreApplication::exit(kRoleChanged);
        });
        if (remote.isConnected() && remote.screenMode() == u"billboard")
            continue;

        LayoutController controller(*pages);
        controller.setPos(&remote);
#ifndef Q_OS_ANDROID
        SerialScanners serialScanners;   // serial barcode scanners on this terminal (see serialscanner.hh)
        QObject::connect(&serialScanners, &SerialScanners::scanned, &controller, &LayoutController::scanned);
        serialScanners.start();
#endif
        // Page edits are saved on the server, which passes them on to everyone.
        controller.setSaver([&remote](const vt::layout::Layout &layout, QString *) {
            remote.saveLayout(layout);
            return true;
        });
        QObject::connect(&remote, &vt::net::RemoteSession::layoutSaved, &controller, [&remote](bool ok, const QString &error) {
            say(remote, ok ? QCoreApplication::translate("main", "Pages saved on the server")
                           : QCoreApplication::translate("main", "The server did not save the pages: %1").arg(error));
        });
        QObject::connect(&remote, &vt::net::RemoteSession::layoutReceived, &controller,
                         [&controller, cachePages](const vt::layout::Layout &layout) {
            controller.replaceLayout(layout);
            cachePages(layout);
        });
        // Unpaired while running: back to the Join screen.
        QObject::connect(&remote, &vt::net::RemoteSession::rejected, qApp, [] { QCoreApplication::exit(kRejoin); });

        if (cli.isSet(o.login)) {
            remote.invoke(u"loginWithPin"_s, {cli.value(o.login)});
            waitUntil([&] { return remote.loggedIn(); }, 5000);
        }
        const auto engine = showUi(cli, o, controller);
        if (!engine)
            return 1;
        const int result = qApp->exec();
        if (result == kRoleChanged)
            continue;   // a billboard now
        if (result != kRejoin)
            return result;
        QFile::remove(credentialFile);
        QFile::remove(pagesFile);
        problem = QCoreApplication::translate("main",
            "%1 no longer accepts this terminal (it was removed in Manager → Terminals). Pair it again.")
                      .arg(creds->serverName.isEmpty() ? creds->host : creds->serverName);
        creds.reset();
    }
}

// A damaged database: say so (and which backup to restore) instead of
// running on it. On screen when there is one; the kiosk then stays closed.
int refuseDamagedDatabase(const Args &cli, const Options &o, const QString &db, const QString &problem)
{
    const QStringList backups = vt::storage::listBackups(backupDirOf(cli, o));
    QString newest;
    for (const QString &b : backups) {
        if (vt::storage::verifyDatabase(b)) {
            newest = b;
            break;
        }
    }
    // SQLite's findings go to the log; the screen says what to do.
    qCritical().noquote() << "The database" << db << "is damaged:" << problem;
    const QString text = newest.isEmpty()
        ? u"The database is damaged:\n%1\n\nThere is no good backup in %2. Keep the file and get help."_s
              .arg(db, backupDirOf(cli, o))
        : u"The database is damaged:\n%1\n\nThe newest good backup is:\n%2\n\nTo go back to it (sales made since "
          "then will be missing), close this and run:\n    vtmodern %3--restore %2\n\nThe damaged file is kept beside it, "
          "and the details are in the log."_s.arg(db, newest,
              cli.isSet(o.dataDir) ? u"--data-dir %1 "_s.arg(cli.value(o.dataDir)) : QString());
    qCritical().noquote() << text;
    if (cli.isSet(o.headless))
        return 1;
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{u"message"_s, text}});
    engine.loadData(R"(
import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Layouts
ApplicationWindow {
    required property string message
    width: 1024; height: 640; visible: true
    title: "ViewTouch - database problem"
    color: "#1b1e24"
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 32; spacing: 20
        Label { text: "ViewTouch can't open its database"; color: "#ff9a9e"; font.pixelSize: 30; font.bold: true }
        Label { Layout.fillWidth: true; Layout.fillHeight: true; text: message; color: "white"
                font.pixelSize: 18; wrapMode: Text.WrapAnywhere; textFormat: Text.PlainText; clip: true }
        Button { text: "Close"; font.pixelSize: 22; implicitHeight: 64; implicitWidth: 200
                 onClicked: Qt.exit(0) }
    }
}
)");
    auto *window = engine.rootObjects().isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    if (!window)
        return 1;
    present(window, cli, o);
    if (cli.isSet(o.screenshot)) {
        const QString file = cli.value(o.screenshot);
        QTimer::singleShot(800, window, [window, file] {
            window->grabWindow().save(file);
            QCoreApplication::exit(0);
        });
    }
    QCoreApplication::exec();
    return cli.isSet(o.kiosk) ? kKioskClosed : 1;   // a kiosk must not restart into it
}

// Delete the database (and printouts): the next start is a fresh install.
void wipeStore(const Args &cli, const Options &o)
{
    const QString dbPath = dbPathOf(cli, o);
    for (const QString &suffix : {u""_s, u"-wal"_s, u"-shm"_s})
        QFile::remove(dbPath + suffix);
    QDir(QDir(dataDirOf(cli, o)).filePath(u"printouts"_s)).removeRecursively();
}

QString backupBeforeReset(const Args &cli, const Options &o, QString *error)
{
    const QString dir = backupDirOf(cli, o);
    const QString target = QDir(dir).filePath(vt::storage::backupFileName(QDateTime::currentDateTime())
                                                  .replace(u".db"_s, u"-before-reset.db"_s));
    if (!QDir().mkpath(dir) || !vt::storage::backupDatabase(dbPathOf(cli, o), target, error))
        return {};
    return target;
}

// --- this machine holds the data (standalone, or serving terminals) -----------------------

int runStore(const Args &cli, const Options &o)
{
    const QString dbPath = dbPathOf(cli, o);
    QDir().mkpath(QFileInfo(dbPath).absolutePath());

    // One ViewTouch per database: a second one would split the sales.
    QLockFile lock(dbPath + u".lock"_s);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        qint64 pid = 0;
        QString host, app;
        lock.getLockInfo(&pid, &host, &app);
        qCritical().noquote() << u"The database %1 is already in use by another ViewTouch (process %2). "
                                 "Join it as a terminal with --connect instead."_s.arg(dbPath).arg(pid);
        return 1;
    }

    // A damaged database would lose more with every sale: check it first.
    if (QFileInfo(dbPath).size() > 0) {
        QString problem;
        if (!vt::storage::databaseIntact(dbPath, &problem))
            return refuseDamagedDatabase(cli, o, dbPath, problem);
    }

    vt::storage::LayoutStore store(dbPath);
    QString dbError;
    const bool haveStore = store.open(&dbError);
    if (!haveStore)
        qWarning().noquote() << "Pages will not be saved; cannot open database" << store.path() << ":" << dbError;

    // Pages: --layout dir, else the database, else the built-in seed.
    QStringList errors;
    std::optional<vt::layout::Layout> layout;
    if (cli.isSet(o.layout)) {
        layout = vt::layout::Layout::loadDirectory(cli.value(o.layout), &errors);
    } else if (haveStore && store.hasLayout() && !cli.isSet(o.resetLayout)) {
        layout = store.load(&errors);
        // Pages saved by an older ViewTouch: add the starter pages this
        // version brings, and update the ones nobody has edited.
        const auto starter = vt::layout::Layout::loadDirectory(u":/seed"_s);
        if (layout && starter) {
            vt::storage::LayoutStore::StarterState state = store.starterState();
            if (state.seen.isEmpty()) {   // from before this was kept: what it has counts as given
                for (const vt::layout::Page &p : layout->pages)
                    state.seen << p.id;
            }
            const auto update = layout->updateFromStarter(*starter, state.seen, state.installed);
            QString error;
            if ((!update.added.isEmpty() || !update.updated.isEmpty()) && !store.save(*layout, &error))
                qWarning().noquote() << "Could not save the updated pages:" << error;
            if (!update.added.isEmpty())
                qInfo().noquote() << "New starter pages added:" << update.added.join(u", ");
            if (!update.updated.isEmpty())
                qInfo().noquote() << "Starter pages updated (they were never edited):" << update.updated.join(u", ");
            // New buttons a store should get even on a page it has edited (added once: if the store
            // deletes one later, it stays deleted). "page#zone" in the starter state marks it done.
            static const std::pair<const char16_t *, const char16_t *> givenZones[] = {
                {u"hardware-config", u"vt-touch-map"},   // Learn guest touchscreen
                {u"hardware-config", u"site-setup"},     // Site Setup
                {u"hardware-config", u"bluetooth"},      // Bluetooth scanner (pair one with a tablet)
                {u"hardware-config", u"screen-check"},   // Screen check (which monitor is the register)
                {u"hardware-config", u"billboards"},     // Billboards (TVs with the guest-screen slides)
                {u"admin-store", u"billboards"},         // Store Settings > Billboards…
                {u"admin-store", u"contests"},           // Store Settings > Contests… (guest screen, owner 2026-12-24)
                {u"reports", u"ilsa-history"},           // ILSA History (the imported ILSA sales history)
                {u"reports", u"eod-archive"},            // End of Day archive (the day's PDFs, write-once)
                {u"reports", u"exceptions-search"},      // Exceptions search (from the database)
                {u"menu-builder", u"mass-updates"},      // Mass Updates… (many items at once, owner 2026-11-24)
                {u"admin-inventory", u"transfers"},      // Transfers… (between stores, owner 2026-11-26)
                {u"admin-inventory", u"receive-retail"}, // Receive retail… (vendor invoices, owner 2026-11-27)
                {u"retail-discounts", u"rds-store-price"},   // OTHER STORE'S PRICE (the price source's price, 2026-11-26)
                {u"logout", u"find-tablet"},             // Find a Tablet… (End of shift: any staff)
                {u"logout-phone", u"find-tablet"},       // ...and on phones
                {u"manager", u"bar-inventory"},          // Bar & Kegs (the bar's shelf count, draft lines, Link pours)
                {u"bar-inventory", u"draft"},            // Draft page › on Bar & Kegs (the Draft page, 2026-11-21)
                {u"cashier-duty", u"cd-quicklabel"},     // QUICK LABEL (type & print), owner 2026-11-20
                {u"cashier-duty", u"cd-delivery"},       // LOG DELIVERY, owner 2026-12-22
                {u"cashier-duty", u"cd-deposit"},        // SEPARATE DEPOSITS, owner 2026-12-22
                {u"cashier-duty", u"cd-contest"},        // CONTEST ENTRY (no sale needed), owner 2026-12-24
                {u"customers", u"privacy-notice"},       // Print Privacy Notice, bottom middle, owner 2027-01-02
                {u"retail-entry", u"rtl-times"},         // × (times: how many of the next item), owner 2026-11-30
                // CH # (number pad) on the DIRECTV Tune pages, under BOX off (owner at HCA 2026-11-21).
                {u"directv-tune-all", u"rk-chpad"},
                {u"directv-tune-bar1", u"rk-chpad"},
                {u"directv-tune-bar2", u"rk-chpad"},
                {u"directv-tune-box72", u"rk-chpad"},
                {u"directv-tune-front", u"rk-chpad"},
                {u"directv-tune-vip", u"rk-chpad"},
                // Retail Mode back to the Retail screen, from the order screens (above the check), the
                // floor plan and Open checks (owner 2026-11-09: no way back from there).
                {u"order-template", u"retail-mode-btn"},
                // The Bar tab beside the meal tabs (the bar menu, owner 2026-11-21): after the room below.
                {u"order-template", u"tab-bar"},
                {u"tables", u"retail-mode-btn"},
                {u"check-list", u"retail-mode-btn"},
            };
            bool zonesAdded = false;
            // Room for Retail Mode above the check: the check's list starts 88 lower, once, while it's
            // where it was given.
            if (const QString mark = u"order-template#order-list@retail-room"_s; !state.seen.contains(mark)) {
                if (vt::layout::Page *mine = layout->page(u"order-template"_s))
                    for (vt::layout::Zone &z : mine->zones)
                        if (z.id == u"order-list" && z.rect == QRect(16, 16, 560, 948)) {
                            z.rect = QRect(16, 104, 560, 860);
                            zonesAdded = true;
                        }
                state.seen << mark;
            }
            // Room for the Bar tab: Breakfast / Lunch / Dinner a little narrower and Scan moved over, once, while
            // all four are where they were given (else the Bar tab isn't added over the store's own buttons).
            if (const QString mark = u"order-template#tab-bar@room"_s; !state.seen.contains(mark)) {
                if (vt::layout::Page *mine = layout->page(u"order-template"_s)) {
                    const std::pair<const char16_t *, QRect> was[] = {
                        {u"tab-breakfast", QRect(592, 16, 156, 72)}, {u"tab-lunch", QRect(756, 16, 156, 72)},
                        {u"tab-dinner", QRect(920, 16, 156, 72)}, {u"tab-scan", QRect(1084, 16, 156, 72)}};
                    const std::pair<const char16_t *, QRect> now[] = {
                        {u"tab-breakfast", QRect(592, 16, 122, 72)}, {u"tab-lunch", QRect(722, 16, 122, 72)},
                        {u"tab-dinner", QRect(852, 16, 122, 72)}, {u"tab-scan", QRect(1120, 16, 120, 72)}};
                    const bool asGiven = std::ranges::all_of(was, [&](const auto &w) {
                        return std::ranges::any_of(mine->zones, [&](const vt::layout::Zone &z) {
                            return z.id == QString::fromUtf16(w.first) && z.rect == w.second;
                        });
                    });
                    if (asGiven)
                        for (vt::layout::Zone &z : mine->zones)
                            for (const auto &[id, rect] : now)
                                if (z.id == QString::fromUtf16(id)) {
                                    z.rect = rect;
                                    zonesAdded = true;
                                }
                }
                state.seen << mark;
            }
            for (const auto &[pageId, zoneId] : givenZones) {
                const QString mark = QString::fromUtf16(pageId) + u'#' + QString::fromUtf16(zoneId);
                if (state.seen.contains(mark))
                    continue;
                vt::layout::Page *mine = layout->page(QString::fromUtf16(pageId));
                const vt::layout::Page *given = starter->page(QString::fromUtf16(pageId));
                if (mine && given && std::ranges::none_of(mine->zones, [&](const vt::layout::Zone &z) { return z.id == QString::fromUtf16(zoneId); })) {
                    for (const vt::layout::Zone &z : given->zones)
                        if (z.id == QString::fromUtf16(zoneId)) {
                            // Not over something the store put there itself (decorations aside).
                            const auto covers = [&](const vt::layout::Zone &o) { return o.kind != u"decor" && o.rect.intersects(z.rect); };
                            if (std::ranges::any_of(mine->zones, covers)) {
                                qInfo().noquote() << "Button not added to" << QString::fromUtf16(pageId) << "(something is in its place):" << z.label;
                                continue;
                            }
                            mine->zones.append(z);
                            zonesAdded = true;
                            qInfo().noquote() << "Button added to" << QString::fromUtf16(pageId) << ":" << z.label;
                        }
                }
                state.seen << mark;
            }
            // Retail Mode stays off the phones' order screens and Open checks (as their starter pages).
            for (const QString &phone : {u"order-template-phone"_s, u"check-list-phone"_s}) {
                const QString mark = phone + u"#retail-mode-btn@hidden"_s;
                if (state.seen.contains(mark))
                    continue;
                if (vt::layout::Page *p = layout->page(phone); p && !p->hiddenZones.contains(u"retail-mode-btn"_s)
                    && std::ranges::none_of(p->zones, [](const vt::layout::Zone &z) { return z.id == u"retail-mode-btn"; })) {
                    p->hiddenZones << u"retail-mode-btn"_s;
                    zonesAdded = true;
                }
                state.seen << mark;
            }
            // The Bar tab stays off the phones' order screen (as the meal tabs).
            if (const QString mark = u"order-template-phone#tab-bar@hidden"_s; !state.seen.contains(mark)) {
                if (vt::layout::Page *p = layout->page(u"order-template-phone"_s); p && !p->hiddenZones.contains(u"tab-bar"_s)
                    && std::ranges::none_of(p->zones, [](const vt::layout::Zone &z) { return z.id == u"tab-bar"; })) {
                    p->hiddenZones << u"tab-bar"_s;
                    zonesAdded = true;
                }
                state.seen << mark;
            }
            // A given button renamed later: once, and only if the store kept the old name.
            static const struct { const char16_t *pageId, *zoneId, *was, *renamed; } renamedZones[] = {
                {u"hardware-config", u"vt-touch-map", u"Guest touch monitor sync (2x Tap)", u"Learn guest touchscreen (2x Tap)"},
                // The count of new loss alerts on the Manager page's Dashboard key (upstream 0fcfc34).
                {u"manager", u"dashboard", u"Dashboard", u"Dashboard {alerts}"},
            };
            for (const auto &[pageId, zoneId, was, renamed] : renamedZones) {
                const QString mark = QString::fromUtf16(pageId) + u'#' + QString::fromUtf16(zoneId) + u"@label"_s;
                if (state.seen.contains(mark))
                    continue;
                if (vt::layout::Page *mine = layout->page(QString::fromUtf16(pageId)))
                    for (vt::layout::Zone &z : mine->zones)
                        if (z.id == QString::fromUtf16(zoneId) && z.label == QString::fromUtf16(was)) {
                            z.label = QString::fromUtf16(renamed);
                            zonesAdded = true;
                        }
                state.seen << mark;
            }
            // A given button changed later on a page the store has edited: once, and only while the
            // button is still as it was given (a store's own change is kept).
            {
                using vt::layout::Zone;
                const auto jumpsTo = [](const Zone &z, const QString &page) {
                    return z.actions.size() == 1 && z.actions.front().type() == u"jump" && z.actions.front().str(u"page") == page;
                };
                const auto setJump = [](Zone &z, const QString &page) {
                    z.actions = {vt::layout::Action{QJsonObject{{u"type"_s, u"jump"_s}, {u"mode"_s, u"push"_s}, {u"page"_s, page}}}};
                };
                struct ZonePatch { QString page, zone, mark; std::function<bool(Zone &)> apply; };
                QList<ZonePatch> patches{
                    // Retail: CASHIER DUTY opens the Cashier Duty screen (X report...), Reprint Receipt the
                    // open checks (mine / all), the decimal key is a blank (owner, 2026-11-04).
                    {u"retail-entry"_s, u"rtl-duty"_s, u"cashier-duty"_s, [&](Zone &z) {
                         if (!jumpsTo(z, u"drawer"_s)) return false;
                         setJump(z, u"cashier-duty"_s);
                         return true; }},
                    {u"retail-entry"_s, u"rtl-reprint"_s, u"open-checks"_s, [&](Zone &z) {
                         if (!jumpsTo(z, u"reprint-receipt"_s)) return false;
                         setJump(z, u"check-list"_s);
                         return true; }},
                    // Reprint Receipt: the same as Cashier Duty's LOOK UP CHECKS (past receipts, reprint or
                    // gift receipt), owner 2026-11-09. After the patch above, from either earlier jump.
                    {u"retail-entry"_s, u"rtl-reprint"_s, u"receipt-lookup"_s, [&](Zone &z) {
                         if (!jumpsTo(z, u"check-list"_s) && !jumpsTo(z, u"reprint-receipt"_s)) return false;
                         setJump(z, u"receipt-lookup"_s);
                         return true; }},
                    {u"retail-entry"_s, u"rtl-key-."_s, u"blank"_s, [](Zone &z) {
                         if (z.label != u".") return false;
                         z.label.clear();
                         z.actions.clear();
                         z.behavior = u"none"_s;
                         return true; }},
                };
                // The number keys' digits nearly filling the key.
                for (const QString &k : {u"0"_s, u"00"_s, u"1"_s, u"2"_s, u"3"_s, u"4"_s, u"5"_s, u"6"_s, u"7"_s, u"8"_s, u"9"_s})
                    patches.append({u"retail-entry"_s, u"rtl-key-"_s + k, u"font96"_s, [](Zone &z) {
                                        if (z.style.normal.contains(u"fontSize")) return false;
                                        z.style.normal.insert(u"fontSize"_s, 96);
                                        return true; }});
                for (const ZonePatch &p : patches) {
                    const QString mark = p.page + u'#' + p.zone + u'@' + p.mark;
                    if (state.seen.contains(mark))
                        continue;
                    if (vt::layout::Page *mine = layout->page(p.page))
                        for (Zone &z : mine->zones)
                            if (z.id == p.zone && p.apply(z))
                                zonesAdded = true;
                    state.seen << mark;
                }
            }
            // Retail register keys (owner, 2026-11-09): SUSPEND / RESUME / CLEAR / SUB TOTAL down the right,
            // MISC FOOD/BEV where SUSPEND was, MISC TXBL -> MISC MDSE (open departments), VOID ITEM / RESTORE
            // ITEM on the touched line, no TIME CLOCK. Once; each part only while the store's keys are still
            // where and as the seed had them.
            if (const QString mark = u"retail-entry#retail-keys@2026-11-09"_s; !state.seen.contains(mark)) {
                vt::layout::Page *mine = layout->page(u"retail-entry"_s);
                const vt::layout::Page *given = starter->page(u"retail-entry"_s);
                const auto zoneIn = [](auto *page, const QString &id) -> decltype(&page->zones.front()) {
                    for (auto &z : page->zones)
                        if (z.id == id)
                            return &z;
                    return nullptr;
                };
                const auto at = [](const vt::layout::Zone *z, int x, int y, int w, int h) {
                    return z && z->rect == QRect(x, y, w, h);
                };
                if (mine && given) {
                    auto *suspend = zoneIn(mine, u"rtl-suspend"_s), *resume = zoneIn(mine, u"rtl-resume"_s);
                    auto *clear = zoneIn(mine, u"rtl-clear"_s), *pay = zoneIn(mine, u"rtl-subtotal"_s);
                    if (at(suspend, 1732, 364, 172, 84) && at(resume, 1640, 468, 264, 112) && at(clear, 1640, 596, 264, 112)
                        && at(pay, 1640, 724, 264, 340) && !zoneIn(mine, u"rtl-miscfood"_s)) {
                        for (auto *z : {suspend, resume, clear, pay})
                            if (const auto *g = zoneIn(given, z->id))
                                z->rect = g->rect;
                        if (const auto *g = zoneIn(given, u"rtl-miscfood"_s))
                            mine->zones.append(*g);
                        zonesAdded = true;
                    }
                    if (auto *misc = zoneIn(mine, u"rtl-misc"_s); misc && misc->label == u"MISC TXBL"
                        && misc->actions.size() == 1 && misc->actions.front().type() == u"addItem"
                        && misc->actions.front().str(u"item") == u"Misc Txbl") {
                        if (const auto *g = zoneIn(given, u"rtl-misc"_s)) {
                            misc->label = g->label;
                            misc->actions = g->actions;
                            zonesAdded = true;
                        }
                    }
                    if (auto *v = zoneIn(mine, u"rtl-void"_s); v && v->label == u"VOID PREV ITEM") {
                        v->label = u"{voidKey}"_s;
                        zonesAdded = true;
                    }
                    if (auto *list = zoneIn(mine, u"retail-check"_s); list && !list->props.contains(u"touchToSelect")) {
                        list->props.insert(u"touchToSelect"_s, true);
                        zonesAdded = true;
                    }
                    if (const auto *clock = zoneIn(mine, u"rtl-clock"_s); at(clock, 1732, 260, 172, 88)) {
                        mine->zones.removeIf([](const vt::layout::Zone &z) { return z.id == u"rtl-clock"; });
                        zonesAdded = true;
                    }
                }
                state.seen << mark;
            }
            // Its two rows of keys up, for the number typed right over the keypad (owner 2026-12-23): once, while
            // they're where they were given and nothing of the store's is in the way.
            if (const QString mark = u"retail-entry#rows-up@2026-12-23"_s; !state.seen.contains(mark)) {
                if (vt::layout::Page *mine = layout->page(u"retail-entry"_s))
                    if (vt::layout::raiseRetailRows(*mine)) {
                        zonesAdded = true;
                        qInfo().noquote() << "Retail register: the two rows of keys moved up, for the number over the keypad";
                    }
                state.seen << mark;
            }
            if (zonesAdded && !store.save(*layout, &error))
                qWarning().noquote() << "Could not save the added buttons:" << error;
            for (const vt::layout::Page &p : starter->pages) {
                if (!state.seen.contains(p.id))
                    state.seen << p.id;
            }
            state.installed = update.installed;
            store.setStarterState(state);
        }
    }
    if (!layout && !cli.isSet(o.layout)) {
        layout = vt::layout::Layout::loadDirectory(u":/seed"_s, &errors);
        if (layout && haveStore) {
            QString error;
            if (!store.save(*layout, &error))
                qWarning().noquote() << "Could not store starter pages:" << error;
            // Remember them as given, as installed: later versions update them.
            vt::storage::LayoutStore::StarterState state;
            for (const vt::layout::Page &p : layout->pages) {
                state.seen << p.id;
                state.installed.insert(p.id, vt::layout::Layout::fingerprint(p));
            }
            store.setStarterState(state);
        }
    }
    for (const QString &e : std::as_const(errors))
        qWarning().noquote() << "layout:" << e;
    if (!layout) {
        qCritical().noquote() << "Could not load any pages.";
        return 1;
    }
    for (const QString &issue : layout->validate())
        qWarning().noquote() << "layout issue:" << issue;

    // POS data: same database; writes go through a background thread.
    vt::storage::PosStore posStore(dbPath);
    QString posError;
    const bool havePosStore = posStore.open(&posError);
    if (!havePosStore)
        qWarning().noquote() << "Sales will not be saved; cannot open database:" << posError;

    auto readSeed = [](const QString &name) {
        QFile f(u":/seed/pos/"_s + name);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()) : QJsonDocument();
    };
    vt::app::PosData seedData;
    seedData.settings = vt::app::settingsFromJson(readSeed(u"settings.json"_s).object());
    seedData.menu = vt::app::menuFromJson(readSeed(u"menu.json"_s).array());
    seedData.employees = vt::app::employeesFromJson(readSeed(u"employees.json"_s).array());
    seedData.ingredients = vt::app::ingredientsFromJson(readSeed(u"ingredients.json"_s).array());

    std::optional<vt::app::PosData> posData;
    if (havePosStore) {
        if (!posStore.hasMenu() || cli.isSet(o.resetMenu)) {
            QString error;
            if (!posStore.seed(seedData.settings, seedData.menu, seedData.employees, &error, seedData.ingredients))
                qWarning().noquote() << "Could not store starter menu:" << error;
        }
        QStringList posErrors;
        posData = posStore.load(&posErrors);
        for (const QString &e : std::as_const(posErrors))
            qWarning().noquote() << "pos:" << e;
    }
    if (!posData)
        posData = seedData;
    if (cli.isSet(o.stress) && (!posData->closedToday.empty() || !posData->pastDays.empty() || !posData->openChecks.empty())) {
        qCritical().noquote() << "This store has sales: a stress test runs only on a new folder (leave out --data-dir).";
        return 1;
    }

    std::unique_ptr<vt::storage::AsyncWriter> writer;
    std::unique_ptr<vt::storage::SqlPosSink> sink;
    if (havePosStore) {
        writer = std::make_unique<vt::storage::AsyncWriter>(dbPath);
        sink = std::make_unique<vt::storage::SqlPosSink>(*writer);
    }
    vt::app::PosService pos(std::move(*posData), sink.get());
    vt::app::PosShared *shared = pos.shared();
    shared->imageCacheDir = QDir(dataDirOf(cli, o)).filePath(u"cache/store-images"_s);
    // Responsible service: every warning, acknowledgment, override and cancel (pos_over_service.cpp).
    shared->serviceAuditFile = QDir(dataDirOf(cli, o)).filePath(u"alcohol_policy_audit.jsonl"_s);
    // Running: a marker left behind means ViewTouch didn't close normally last
    // time (a crash, the power went off): kept for Store Check.
    // (Removed whichever way this returns; only a crash leaves it.)
    struct RunningMarker {
        QString file;
        ~RunningMarker() { if (!file.isEmpty()) QFile::remove(file); }
    } runningMarker;
    if (havePosStore) {
        const QString running = dbPath + u".running"_s;
        if (QFile::exists(running))
            shared->noteProblem("crash", QFileInfo(running).lastModified().toString(u"ddd h:mm AP"_s).toStdString());
        QFile marker(running);
        if (marker.open(QIODevice::WriteOnly)) {
            marker.write(QDateTime::currentDateTime().toString(Qt::ISODate).toUtf8());
            runningMarker.file = running;
        }
    }
    // Orders for later go to the kitchen by themselves, from the store's computer.
    QTimer laterOrders;
    laterOrders.setInterval(30'000);
    QObject::connect(&laterOrders, &QTimer::timeout, &pos, [&pos] { pos.fireDueOrders(); });
    laterOrders.start();
    // Transfers between stores: the inbox read and the outbox sent, every 20 seconds (the store's server only).
    QTimer transfersTimer;
    transfersTimer.setInterval(20'000);
    QObject::connect(&transfersTimer, &QTimer::timeout, &pos, [&pos] { pos.transfersTick(); });
    if (havePosStore) {
        transfersTimer.start();
        QTimer::singleShot(5'000, &pos, [&pos] { pos.transfersTick(); });
    }
    if (QFile::exists(dbPath + u".took-over"_s)) {   // this was the standby until a moment ago
        QFile marker(dbPath + u".took-over"_s);
        const QString by = marker.open(QIODevice::ReadOnly) ? QString::fromUtf8(marker.readAll()) : QString();
        marker.close();
        marker.remove();
        ++shared->settings.serverTerm;
        shared->saveSettings();
        qWarning().noquote() << "Serving the store as the main server now (taken over" << by + u')';
    }
    // The builds this store has run: this one, the first time it starts here.
    {
        const vt::net::AppBuild me = vt::net::appBuild();
        auto &runs = shared->settings.builds;
        if (runs.empty() || runs.back().number != me.number || runs.back().commit != me.commit.toStdString()) {
            runs.push_back({me.version.toStdString(), me.number, me.commit.toStdString(),
                            QDateTime::currentMSecsSinceEpoch()});
            if (runs.size() > 50)
                runs.erase(runs.begin(), runs.end() - 50);
            shared->saveSettings();
        }
    }
    // Languages: each screen its user's; the customer display the store's.
    vt::i18n::install(QDir(dataDirOf(cli, o)).filePath(u"translations"_s));
    vt::i18n::setGuestLanguage(QString::fromStdString(shared->settings.language));
    QObject::connect(shared, &vt::app::PosShared::adminChanged, shared, [shared] {
        vt::i18n::setGuestLanguage(QString::fromStdString(shared->settings.language));
    });
    if (havePosStore) {   // reports over a range read the closed checks back
        shared->history = [dbPath](std::int64_t from, std::int64_t to) {
            return vt::storage::closedChecksBetween(dbPath, from, to);
        };
        shared->customerTrail = [dbPath, &writer](const std::string &id, const std::string &digits) {
            if (writer)
                writer->flush();   // today's saved first
            return vt::storage::customerTrail(dbPath, id, digits);
        };
        shared->refundHistory = [dbPath](std::int64_t from, std::int64_t to) {
            return vt::storage::refundsBetween(dbPath, from, to);
        };
        shared->findChecks = [dbPath](const vt::app::PosShared::CheckFind &f) {
            return vt::storage::findClosedChecks(dbPath, f.from, f.to, f.words, f.limit, f.offset);
        };
        shared->punchHistory = [dbPath](std::int64_t from, std::int64_t to) {
            return vt::storage::punchesBetween(dbPath, from, to);
        };
        shared->drawerHistory = [dbPath](std::int64_t from, std::int64_t to) {
            return vt::storage::drawersBetween(dbPath, from, to);
        };
        shared->cancelledHistory = [dbPath](std::int64_t from, std::int64_t to) {
            return vt::storage::cancelledChecksBetween(dbPath, from, to);
        };
    }
    // The End of Day archive: each day's summary PDF beside the database, write-once, in a hash chain.
    if (havePosStore) {
        shared->archiveDb = dbPath;
        shared->archiveDir = QFileInfo(dbPath).absoluteDir().filePath(u"eod-archive"_s);
        // Mass Updates: the change sets applied here, and when each item was first had (New items).
        shared->massUpdateDir = QFileInfo(dbPath).absoluteDir().filePath(u"mass-updates"_s);
        // Transfers and price changes between stores: <data>/transfers (outbox/<STORE>/, inbox/), sent by
        // vt-send-transfers (started from here, detached; pos_transfers.cpp).
        shared->transferDir = QFileInfo(dbPath).absoluteDir().filePath(u"transfers"_s);
        shared->transferScript = qEnvironmentVariable("VT_SEND_TRANSFERS", u"/usr/local/bin/vt-send-transfers"_s);
        QString archiveError;
        if (!vt::app::eod::ensureTable(dbPath, &archiveError))
            qWarning().noquote() << "End of Day archive: can't set up its table:" << archiveError;
    }
    // ILSA's sales history, beside the database (scripts/bin/vt-ilsa-history writes it): read-only.
    shared->legacyDb = vt::app::legacy::historyPath(dbPath);
    // Store Settings > Billboards: vt-add-billboard does the TVs (in the background, from here), and its
    // list of the TVs it set up gives the billboards made before that page their addresses (once).
    shared->billboardScript = qEnvironmentVariable("VT_ADD_BILLBOARD", u"/usr/local/bin/vt-add-billboard"_s);
    shared->billboardsFile = QDir(qEnvironmentVariable("VT_CONF_DIR", QDir::homePath() + u"/.config/viewtouch"_s))
                                 .filePath(u"billboards"_s);
    if (vt::app::PosService::migrateBillboardsFile(shared->settings, shared->billboardsFile)) {
        qInfo().noquote() << "Billboards: their addresses taken from" << shared->billboardsFile;
        shared->saveSettings();
    }
    // The bar menu: a Mixers and a Bar notes modifier group, given once (names only, no prices).
    if (vt::app::PosService::seedBarGroups(shared->settings)) {
        qInfo().noquote() << "Bar menu: the Mixers and Bar notes modifier groups given (Manager -> Modifiers)";
        shared->saveSettings();
    }
    // Tobacco scan data (Altria): this store's own settings, in a file on this computer only (never in the
    // database: a copied store or the standby doesn't get them).
    shared->scanDataFile = QDir(qEnvironmentVariable("VT_CONF_DIR", QDir::homePath() + u"/.config/viewtouch"_s))
                               .filePath(u"scan-data-site.json"_s);
    vt::app::PosService::loadScanDataSettings(*shared);
    vt::print::installFinder(*shared);   // Find My Printers (Manager -> Printers)

    // Printing: a worker thread delivers tickets; "file" printers write under
    // <app data>/printouts so tickets are visible without hardware.
    vt::print::PrintSpooler spooler;
    vt::print::TicketPrinter ticketPrinter(spooler, QDir(dataDirOf(cli, o)).filePath(u"printouts"_s));
    // The logo on receipts: one of the store's pictures, or a file here.
    ticketPrinter.setImageSource([shared](const QString &ref) -> QByteArray {
        if (ref.startsWith(u"store:")) {
            const auto it = shared->images.find(ref.mid(6).toStdString());
            return it == shared->images.end() ? QByteArray() : it->second;
        }
        QFile f(ref.startsWith(u"file:") ? QUrl(ref).toLocalFile() : ref);
        return f.size() <= 8 * 1024 * 1024 && f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    });
    pos.setPrinter(&ticketPrinter);
    // The full privacy notice as a file on the server (Desktop/Privacy Notice.txt).
    if (const QString notice = ticketPrinter.savePrivacyNotice(shared->settings); !notice.isEmpty())
        qInfo().noquote() << "Privacy notice:" << notice;
    // How each printer did last, for Manager -> Network.
    auto printerStatus = std::make_shared<QHash<QString, QVariantMap>>();
    QObject::connect(&spooler, &vt::print::PrintSpooler::jobFailed, &pos,
                     [&pos, printerStatus, shared](const QString &printer, const QString &what, const QString &error) {
        say(pos, QCoreApplication::translate("main", "%1 did not print on %2: %3").arg(what, printer, error));
        printerStatus->insert(printer, {{u"status"_s, u"failed"_s}, {u"error"_s, error},
                                        {u"at"_s, QDateTime::currentMSecsSinceEpoch()}});
        emit shared->networkChanged();
    });
    QObject::connect(&spooler, &vt::print::PrintSpooler::jobPrinted, &pos,
                     [&pos, printerStatus, shared](const QString &printer, const QString &what) {
        if (what == u"Test page")   // Manager -> Printers: it reached the printer
            say(pos, QCoreApplication::translate("main", "%1 took the test page").arg(printer));
        const bool was = printerStatus->value(printer).value(u"status"_s) == u"ok"_s;
        printerStatus->insert(printer, {{u"status"_s, u"ok"_s}, {u"at"_s, QDateTime::currentMSecsSinceEpoch()}});
        if (!was)
            emit shared->networkChanged();
    });
    // Out of paper, cover open, not answering: asked of each network ESC/POS
    // printer (not while a ticket is on its way), told to every screen.
    vt::print::PrinterMonitor printerMonitor;
    printerMonitor.setBusy([&spooler](const QString &host, int port) { return spooler.busy(host, port); });
    printerMonitor.setPrinters(shared->settings.printers);
    QObject::connect(shared, &vt::app::PosShared::adminChanged, &printerMonitor,
                     [shared, &printerMonitor] { printerMonitor.setPrinters(shared->settings.printers); });
    QObject::connect(&printerMonitor, &vt::print::PrinterMonitor::statusChanged, shared,
                     [shared, &pos](const QString &id, const QString &problem) {
        shared->setPrinterProblem(id.toStdString(), problem.toStdString());
        for (const QVariant &a : pos.printerAlerts())
            if (a.toMap().value(u"id"_s).toString() == id)
                qWarning().noquote() << "printer:" << a.toMap().value(u"text"_s).toString();
    });
    // It answers status questions: remembered, so silence from it later
    // (even right after a restart) is a warning.
    QObject::connect(&printerMonitor, &vt::print::PrinterMonitor::answersStatus, shared, [shared](const QString &id) {
        for (vt::core::PrinterConfig &p : shared->settings.printers)
            if (QString::fromStdString(p.id) == id && !p.reportsStatus) {
                p.reportsStatus = true;
                shared->saveSettings();
            }
    });
    // A USB printer that stopped taking tickets: on every screen ("Fix it, then Reprint"); its tickets wait
    // for the Reprint on that alert instead of being sent again each time it comes back on.
    QObject::connect(&spooler, &vt::print::PrintSpooler::printerError, shared,
                     [shared](const QString &id, const QString &name, bool error) {
        shared->setPrinterProblem(id.toStdString(), error ? "notPrinting" : "");
        if (error)
            qWarning().noquote() << "printer:" << name << "is not printing (error at the printer); its tickets wait for Reprint";
    });
    shared->reprintHeld = [&spooler](const std::string &id) { spooler.retryHeld(QString::fromStdString(id)); };
    // A ticket that didn't go: ask that printer what's wrong now.
    QObject::connect(&spooler, &vt::print::PrintSpooler::jobFailed, &printerMonitor, [&printerMonitor] { printerMonitor.checkNow(); });
    if (writer) {
        QObject::connect(writer.get(), &vt::storage::AsyncWriter::writeFailed, &pos, [&pos](const QString &error) {
            say(pos, QCoreApplication::translate("main", "Could not save to the database (will retry): %1").arg(error));
            pos.shared()->noteProblem("database", {}, error.toStdString());
        });
        QObject::connect(writer.get(), &vt::storage::AsyncWriter::rowSetAside, &pos,
                         [&pos, w = writer.get()](const QString &table, const QString &key, const QString &error) {
            say(pos, QCoreApplication::translate("main", "One change could not be saved and was kept in %1: %2")
                         .arg(w->setAsidePath(), error));
            pos.shared()->noteProblem("database", {}, (table + u' ' + key + u": "_s + error).toStdString());
        });
    }

    // Backups: every --backup-every hours and after each End of Day.
    std::unique_ptr<vt::storage::BackupScheduler> backups;
    if (havePosStore) {
        backups = std::make_unique<vt::storage::BackupScheduler>(
            dbPath, backupDirOf(cli, o), cli.value(o.backupKeep).toInt(), cli.value(o.backupEvery).toInt());
        // Encrypted backups once a manager sets a backup password.
        auto applyBackupSettings = [shared, &backups] {
            backups->setCopyDirectory(QString::fromStdString(shared->settings.backupCopyDir));
            backups->setSealing(QByteArray::fromBase64(QByteArray::fromStdString(shared->settings.backupKey)),
                                QByteArray::fromBase64(QByteArray::fromStdString(shared->settings.backupSalt)));
        };
        applyBackupSettings();
        backups->setArchiveDirectory(shared->archiveDir);
        backups->setMassUpdateDirectory(shared->massUpdateDir);
        QObject::connect(shared, &vt::app::PosShared::adminChanged, backups.get(), applyBackupSettings);
        QObject::connect(backups.get(), &vt::storage::BackupScheduler::finished, &pos,
                         [&pos, shared](bool ok, const QString &, const QString &error, const QString &copy, bool copyOk) {
            shared->setBackupStatus({{u"at"_s, QTime::currentTime().toString(u"h:mm AP"_s)}, {u"ok"_s, ok},
                                     {u"error"_s, error}, {u"copy"_s, copy}, {u"copyOk"_s, copyOk}});
            if (!ok) {
                say(pos, QCoreApplication::translate("main", "The database backup failed: %1").arg(error));
                shared->noteProblem("backup", {}, error.toStdString());
            } else if (!copyOk) {
                say(pos, QCoreApplication::translate("main", "The backup worked, but %1").arg(copy));
                shared->noteProblem("backupCopy", {}, copy.toStdString());
            }
        });
        shared->backupKeyFor = [](const QString &password) {
            QString why;
            if (!vt::storage::sealingAvailable(&why)) {
                qWarning().noquote() << "Can't encrypt backups:" << why;
                return std::pair<QByteArray, QByteArray>{};
            }
            const QByteArray salt = vt::storage::newSalt();
            return std::pair{vt::storage::sealingKey(password, salt), salt};
        };
        shared->requestBackup = [&backups, &writer] {
            if (backups->running())
                return false;
            if (writer)
                writer->flush();
            backups->backupNow();
            return true;
        };
        QObject::connect(shared, &vt::app::PosShared::dayChanged, backups.get(),
                         [shared, &backups, &writer, closedDays = shared->pastDays.size()]() mutable {
            if (shared->pastDays.size() > closedDays) {
                closedDays = shared->pastDays.size();
                writer->flush();   // the day's final writes go in the backup
                backups->backupNow();
            }
        });
        backups->start();
    }

    // Card readers: Stripe, with the store's secret key, from this computer
    // only (connection tokens for the readers, and refunds).
    vt::net::StripeApi stripe([shared] { return QString::fromStdString(shared->settings.stripeSecretKey); });
    shared->stripeConnectionToken = [&stripe](std::function<void(const QString &, const QString &)> done) {
        stripe.connectionToken(std::move(done));
    };
    shared->stripeRefund = [&stripe](const QString &paymentId, std::int64_t cents,
                                     std::function<void(const QString &, const QString &)> done) {
        stripe.refund(paymentId, cents, std::move(done));
    };
    shared->stripeCall = [&stripe](const QString &method, const QString &path, const QString &form,
                                   std::function<void(const QJsonObject &, const QString &)> done) {
        stripe.call(method, path, form, std::move(done));
    };
    // PAX terminals beside the registers, spoken to from this computer.
    vt::net::PaxTerminal paxTerminal;
    shared->paxCall = [&paxTerminal](const QString &address, const QVariantMap &request,
                                     std::function<void(const QVariantMap &)> done) {
        paxTerminal.send(address, request, std::move(done));
    };
    shared->paxCancel = [&paxTerminal](const QString &address) { paxTerminal.cancel(address); };

    // Texts to guests ("your table is ready") go to the store's texting
    // service: a JSON POST of {to, message}, never blocking the screen.
    // Once a day: is there a newer ViewTouch on the release page? (Store Check
    // says so; the store computer's home screen installs it.)
    QNetworkAccessManager updateCheck;
    QTimer updateTimer;
    {
        // This computer's choice, else the page this ViewTouch was built for
        // (packaging/release-channel.conf; a fork sets its own). None: no check.
        QString base;
        for (const QString &path : {u"/etc/viewtouch/updates.conf"_s, u"/usr/share/vtmodern/release-channel.conf"_s}) {
            QFile conf(path);
            if (!conf.open(QIODevice::ReadOnly))
                continue;
            bool said = false;
            for (const QByteArray &line : conf.readAll().split('\n'))
                if (line.startsWith("url=")) {
                    said = true;
                    const QString url = QString::fromUtf8(line.mid(4)).trimmed();
                    base = url.startsWith(u"https://"_s) ? url : QString();
                }
            if (said)
                break;
        }
        while (base.endsWith(u'/'))
            base.chop(1);
        const auto check = [&updateCheck, shared, base] {
            if (base.isEmpty())
                return;
            QNetworkRequest request(QUrl(base + u"/latest.json"_s));
            request.setTransferTimeout(30000);
            QNetworkReply *reply = updateCheck.get(request);
            QObject::connect(reply, &QNetworkReply::finished, shared, [reply, shared] {
                reply->deleteLater();
                if (reply->error() != QNetworkReply::NoError)
                    return;   // offline: next time
                const QString version = QJsonDocument::fromJson(reply->readAll()).object().value(u"version").toString();
                const int build = version.section(u'.', 2, 2).toInt();
                const QString newer = build > vt::net::appBuild().number ? version : QString();
                if (newer != shared->newVersion) {
                    shared->newVersion = newer;
                    emit shared->dayChanged();
                }
            });
        };
        updateTimer.setInterval(24 * 3600 * 1000);
        QObject::connect(&updateTimer, &QTimer::timeout, &updateCheck, check);
        updateTimer.start();
        QTimer::singleShot(2 * 60 * 1000, &updateCheck, check);   // soon after starting
    }
    // The weather (owner 2026-12-21: the Opening task "Today's weather" and the End of Day cover sheet): from
    // the store's ZIP (Store Settings), every 20 minutes, the same services the screens' top ribbon uses.
    QNetworkAccessManager weatherNet;
    QTimer weatherTimer;
    const auto fetchWeather = [shared, &weatherNet, &pos] {
        QString zip = QString::fromStdString(shared->settings.storeZip).trimmed();
        static const QRegularExpression five(u"\\b\\d{5}\\b"_s);
        const QRegularExpressionMatch m = five.match(zip);
        zip = m.hasMatch() ? m.captured(0) : u"06810"_s;
        QNetworkRequest where(QUrl(u"https://api.zippopotam.us/us/"_s + zip));
        where.setTransferTimeout(15000);
        QNetworkReply *g = weatherNet.get(where);
        QObject::connect(g, &QNetworkReply::finished, &pos, [g, shared, &weatherNet, &pos] {
            g->deleteLater();
            QString lat = u"41.3948"_s, lon = u"-73.4540"_s;
            if (g->error() == QNetworkReply::NoError) {
                const QJsonObject place = QJsonDocument::fromJson(g->readAll()).object().value(u"places"_s).toArray().at(0).toObject();
                if (!place.value(u"latitude"_s).toString().isEmpty()) {
                    lat = place.value(u"latitude"_s).toString();
                    lon = place.value(u"longitude"_s).toString();
                }
            }
            QNetworkRequest now(QUrl(u"https://api.open-meteo.com/v1/forecast?latitude="_s + lat + u"&longitude="_s + lon
                                     + u"&current=temperature_2m,weather_code&temperature_unit=fahrenheit"_s));
            now.setTransferTimeout(15000);
            QNetworkReply *w = weatherNet.get(now);
            QObject::connect(w, &QNetworkReply::finished, &pos, [w, shared] {
                w->deleteLater();
                if (w->error() != QNetworkReply::NoError)
                    return;
                const QJsonObject c = QJsonDocument::fromJson(w->readAll()).object().value(u"current"_s).toObject();
                if (!c.contains(u"temperature_2m"_s))
                    return;
                const int k = c.value(u"weather_code"_s).toInt();
                const QString sky = k == 0 ? u"Clear"_s : k <= 2 ? u"Partly Cloudy"_s : k == 3 ? u"Overcast"_s
                                  : k <= 48 ? u"Fog"_s : k <= 57 ? u"Drizzle"_s : k <= 67 ? u"Rain"_s
                                  : k <= 77 ? u"Snow"_s : k <= 82 ? u"Showers"_s : u"Storm"_s;
                const std::string text = QString(u"%1°F %2"_s).arg(qRound(c.value(u"temperature_2m"_s).toDouble())).arg(sky).toStdString();
                if (text != shared->weatherNow) {
                    shared->weatherNow = text;
                    emit shared->dayChanged();
                }
            });
        });
    };
    weatherTimer.setInterval(20 * 60 * 1000);
    QObject::connect(&weatherTimer, &QTimer::timeout, &weatherNet, fetchWeather);
    weatherTimer.start();
    QTimer::singleShot(20 * 1000, &weatherNet, fetchWeather);

    QNetworkAccessManager texting;
    // A text that couldn't go out (the network or the internet down) waits and
    // is tried again every minute, for a day; the texting service saying no
    // (a wrong number) is told at once instead.
    struct WaitingText { QString phone, message; qint64 since = 0; };
    QList<WaitingText> waitingTexts;
    QTimer textRetry;
    textRetry.setInterval(60'000);
    std::function<void(const QString &, const QString &, qint64)> postText;
    postText = [shared, &texting, &pos, &waitingTexts, &textRetry, &postText](const QString &phone, const QString &message,
                                                                             qint64 since) {
        const QUrl url(QString::fromStdString(shared->settings.textWebhook));
        if (!url.isValid() || url.scheme() != u"https")   // guests' phone numbers: encrypted only
            return;
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
        request.setTransferTimeout(15000);
        QNetworkReply *reply = texting.post(request, QJsonDocument(QJsonObject{{u"to"_s, phone}, {u"message"_s, message}})
                                                         .toJson(QJsonDocument::Compact));
        QObject::connect(reply, &QNetworkReply::finished, &pos, [reply, phone, message, since, &pos, &waitingTexts, &textRetry] {
            reply->deleteLater();
            if (reply->error() == QNetworkReply::NoError)
                return;
            const bool answered = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid();
            const bool young = QDateTime::currentMSecsSinceEpoch() - since < 24LL * 3600 * 1000;
            if (answered || !young) {
                say(pos, QCoreApplication::translate("main", "The text to %1 didn't go out: %2").arg(phone, reply->errorString()));
                return;
            }
            if (waitingTexts.isEmpty())
                say(pos, QCoreApplication::translate("main", "The text to %1 waits for the internet; it goes by itself.").arg(phone));
            waitingTexts.append({phone, message, since});
            textRetry.start();
        });
    };
    QObject::connect(&textRetry, &QTimer::timeout, &pos, [&waitingTexts, &textRetry, &postText] {
        const QList<WaitingText> again = std::exchange(waitingTexts, {});
        if (again.isEmpty())
            textRetry.stop();
        for (const WaitingText &t : again)
            postText(t.phone, t.message, t.since);
    });
    shared->sendText = [&postText](const QString &phone, const QString &message) {
        postText(phone, message, QDateTime::currentMSecsSinceEpoch());
    };

    // Factory reset from the Manager page: back up now, then leave; main
    // deletes the database once it is closed and starts again.
    if (havePosStore) {
        shared->requestFactoryReset = [&cli, &o, &writer] {
            if (writer)
                writer->flush();
            QString error;
            const QString target = backupBeforeReset(cli, o, &error);
            if (target.isEmpty()) {
                qWarning().noquote() << "Factory reset: the backup failed:" << error;
                return false;
            }
            qInfo().noquote() << "Factory reset: backed up to" << target;
            QTimer::singleShot(1500, qApp, [] { QCoreApplication::exit(kFactoryReset); });   // the notice shows first
            return true;
        };
    }

    // Every save of the pages goes through the hub, which tells the terminals.
    vt::net::LayoutHub hub(*layout, haveStore ? &store : nullptr);
    std::unique_ptr<vt::net::PosServer> server;
    std::unique_ptr<vt::net::DiscoveryResponder> discovery;
    std::unique_ptr<QLocalServer> control;
    if (!cli.isSet(o.stress) && (cli.isSet(o.serve) || cli.isSet(o.headless) || gServeHeadless)) {
        // Is the store already being served (by the computer that took over
        // while this one was away)? Then this one becomes the standby.
        // Hands this store over to `other` and becomes its standby: this
        // computer's data is kept as a backup, then replaced by the copy.
        auto stepDown = [&](const vt::net::FoundServer &other) {
            writer->flush();
            QString error;
            QDir().mkpath(backupDirOf(cli, o));
            const QString kept = QDir(backupDirOf(cli, o)).filePath(
                vt::storage::backupFileName(QDateTime::currentDateTime()).replace(u".db"_s, u"-before-standby.db"_s));
            if (!vt::storage::backupDatabase(dbPath, kept, &error))
                qWarning().noquote() << "Could not keep a copy of this computer's data:" << error;
            vt::net::Credentials standby;
            standby.serverId = QString::fromStdString(shared->settings.serverId);
            standby.serverName = QString::fromStdString(shared->settings.storeName);
            standby.host = other.host;
            standby.port = other.port;
            standby.replicaKey = QByteArray::fromBase64(QByteArray::fromStdString(shared->settings.replicaKey));
            standby.save(QDir(dataDirOf(cli, o)).filePath(u"standby.json"_s), &error);
        };
        // Is the store already being served (by the standby that took over
        // while this computer was away)? Then this one becomes the standby.
        const auto standbyKey = [shared] { return QByteArray::fromBase64(QByteArray::fromStdString(shared->settings.replicaKey)); };
        if (const auto other = findMainServer(QString::fromStdString(shared->settings.serverId), standbyKey(), 1500,
                                               cli.isSet(o.port) ? quint16(cli.value(o.port).toUInt()) : vt::net::DefaultPort)) {
            if (!standbyAllowed()) {
                // A Pi that is its own store: never quietly someone else's standby.
                qCritical().noquote() << standbyRefusedText(other->host, false);
                showStandbyRefused(standbyRefusedText(other->host));
                return kStandbyRefused;
            }
            qWarning().noquote() << "The store is already served by" << other->host
                                 << "- this computer becomes its standby.";
            stepDown(*other);
            return kBecomeStandby;
        }
        server = std::make_unique<vt::net::PosServer>(shared, &hub);
        // Updates for the screens: put the new tablet app (and Linux packages) here.
        server->setUpdatesDir(QDir(dataDirOf(cli, o)).filePath(u"updates"_s));
        QDir().mkpath(server->updatesDir());
        // For the Pi's scripts (vt-status, vt-adb-ensure, vt-tablet-report): the screens and what each said.
        server->setScreensFile(QDir(dataDirOf(cli, o)).filePath(u"screens.json"_s));
        server->setTabletLogDir(QDir(dataDirOf(cli, o)).filePath(u"tablet-logs"_s));
        // The standby's copy: the whole database when it connects, then
        // every change the writer saves.
        if (writer) {
            server->setSnapshotSource([&writer, dbPath] {
                writer->flush();
                QTemporaryDir tmp;
                const QString file = tmp.filePath(u"copy.db"_s);
                QString error;
                if (!vt::storage::backupDatabase(dbPath, file, &error)) {
                    qWarning().noquote() << "Could not copy the database for the standby:" << error;
                    return QByteArray();
                }
                QFile f(file);
                return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
            });
            vt::net::PosServer *raw = server.get();
            writer->setMirror([raw](const QJsonObject &op) { raw->replicate(op); });
        }
        const quint16 port = cli.isSet(o.port) ? quint16(cli.value(o.port).toUInt()) : vt::net::DefaultPort;
        const QHostAddress address = cli.isSet(o.listen) ? QHostAddress(cli.value(o.listen)) : QHostAddress::Any;
        if (!server->listen(address, port)) {
            qCritical().noquote() << "Cannot serve terminals on port" << port << ":" << server->errorString();
            return 1;
        }
        qInfo().noquote() << "Serving terminals on port" << server->port();
        // Terminals looking for a server on the network find this one.
        discovery = std::make_unique<vt::net::DiscoveryResponder>(
            [shared] { return std::pair{QString::fromStdString(shared->settings.serverId),
                                        QString::fromStdString(shared->settings.storeName)}; },
            server->port());
        if (!discovery->listen(server->port()))
            qWarning().noquote() << "Terminals can't find this server by themselves (UDP port" << server->port()
                                 << "):" << discovery->errorString();
        discovery->setTerm(shared->settings.serverTerm);
        discovery->setKey(standbyKey);   // its standby (and it) can prove they're the store's
        // A standby that took over while this server was cut off (a broken
        // cable) serves a newer term: the newest main serves, this one steps down.
        auto *watch = new QTimer(server.get());
        auto *newer = new vt::net::ServerFinder(server.get());
        newer->setKey(standbyKey);
        QObject::connect(newer, &vt::net::ServerFinder::found, server.get(),
                         [stepDown, shared, &pos](const vt::net::FoundServer &f) {
            // (Signed with the store's standby key: anyone on the network can
            // say "main, term 99", and the store would be down.)
            if (f.id != QString::fromStdString(shared->settings.serverId) || f.role != u"main"
                || f.term <= shared->settings.serverTerm || !f.proven)
                return;
            if (!standbyAllowed()) {
                // Not this computer's job to be a standby: it stops serving (two servers of one store
                // would split the sales) and says why, instead of quietly becoming the standby.
                static bool once = false;
                if (std::exchange(once, true))
                    return;
                qCritical().noquote() << standbyRefusedText(f.host, false);
                say(pos, standbyRefusedText(f.host));
                QTimer::singleShot(5000, qApp, [] { QCoreApplication::exit(kStandbyRefused); });
                return;
            }
            qWarning().noquote() << "The standby at" << f.host << "took over this store;"
                                 << "this computer steps down and becomes its standby.";
            stepDown(f);
            QCoreApplication::exit(kBecomeStandby);
        });
        watch->setInterval(15'000);
        QObject::connect(watch, &QTimer::timeout, newer, [newer, port = server->port()] { newer->search(port); });
        watch->start();
        // `vtmodern --pairing-code` on this machine: the first terminal of a
        // server without a screen gets paired this way.
        control = std::make_unique<QLocalServer>();
        control->setSocketOptions(QLocalServer::UserAccessOption);
        const QString controlPath = controlSocketOf(cli, o);
        QLocalServer::removeServer(controlPath);   // left over from a crash (we hold the lock)
        if (!control->listen(controlPath))
            qWarning().noquote() << "No local control socket:" << control->errorString();
        QObject::connect(control.get(), &QLocalServer::newConnection, control.get(), [&control, shared] {
            while (QLocalSocket *s = control->nextPendingConnection()) {
                QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
                QObject::connect(s, &QLocalSocket::readyRead, s, [s, shared] {
                    if (!s->canReadLine())
                        return;
                    if (s->readLine().trimmed() == "pair") {
                        const QString code = shared->startPairing(true);   // on this computer: may be the standby
                        const QString until = vt::i18n::timeText(
                            QDateTime::fromMSecsSinceEpoch(shared->pairing->expires).time());
                        qInfo().noquote() << "Pairing opened from this machine's command line";
                        s->write(QJsonDocument(QJsonObject{{u"code"_s, code}, {u"until"_s, until}})
                                     .toJson(QJsonDocument::Compact) + '\n');
                    }
                    s->disconnectFromServer();
                });
            }
        });
    }
    // Manager -> Network: this computer's role, the screens, the standby, the
    // printers; and for Store Settings -> About, where the store's data is.
    const QString aboutDb = QFileInfo(dbPathOf(cli, o)).absoluteFilePath();
    const QString aboutBackups = QFileInfo(backupDirOf(cli, o)).absoluteFilePath();
    const qint64 startedAt = QDateTime::currentMSecsSinceEpoch();
    shared->network = [shared, &server, printerStatus, aboutDb, aboutBackups, startedAt] {
        QVariantList terminals;
        QVariant standby;
        if (server) {
            for (const QVariant &c : server->connections()) {
                if (c.toMap().value(u"standby"_s).toBool())
                    standby = c;
                else
                    terminals << c;
            }
        }
        QVariantList printers;
        for (const vt::core::PrinterConfig &p : shared->settings.printers) {
            const QString name = QString::fromStdString(p.name);
            QVariantMap row = printerStatus->value(name, {{u"status"_s, u"unknown"_s}});
            row[u"name"_s] = name;
            if (const auto it = shared->printerProblems.find(p.id); it != shared->printerProblems.end())
                row[u"problem"_s] = QString::fromStdString(it->second);
            row[u"type"_s] = QString::fromStdString(p.type);
            row[u"where"_s] = p.type == "network" ? u"%1:%2"_s.arg(QString::fromStdString(p.host)).arg(p.port)
                                                  : QString::fromStdString(p.path);
            printers << row;
        }
        // What the store runs, and the updates it has for its screens.
        const vt::net::AppBuild me = vt::net::appBuild();
        QVariantList updates;
        if (server)
            for (const auto &u : server->updateFiles())
                updates << QVariantMap{{u"name"_s, QFileInfo(u.path).fileName()}, {u"build"_s, u.build},
                                       {u"platform"_s, u.platform}};
        return QVariantMap{{u"role"_s, server ? u"main"_s : u"single"_s}, {u"term"_s, shared->settings.serverTerm},
                           {u"machine"_s, QSysInfo::machineHostName()}, {u"terminals"_s, terminals},
                           {u"standby"_s, standby}, {u"printers"_s, printers},
                           {u"build"_s, vt::net::buildText(me.version, me.number, me.commit, me.modified)}, {u"buildNumber"_s, me.number},
                           {u"updates"_s, updates}, {u"updatesDir"_s, server ? server->updatesDir() : QString()},
                           {u"platform"_s, me.platform}, {u"qt"_s, QString::fromLatin1(qVersion())},
                           {u"database"_s, aboutDb}, {u"databaseBytes"_s, QFileInfo(aboutDb).size()},
                           {u"backups"_s, aboutBackups}, {u"startedAt"_s, startedAt},
                           {u"history"_s, vt::net::appHistory()},
                           {u"diskFree"_s, double(QStorageInfo(QFileInfo(aboutDb).absolutePath()).bytesAvailable())},
                           {u"lastBackup"_s, [&] {
                                const QFileInfoList files = QDir(aboutBackups).entryInfoList(QDir::Files, QDir::Time);
                                return files.isEmpty() ? qint64(0) : files.first().lastModified().toMSecsSinceEpoch();
                            }()}};
    };
    if (server) {
        QObject::connect(server.get(), &vt::net::PosServer::terminalsChanged, shared, &vt::app::PosShared::networkChanged);
        QObject::connect(server.get(), &vt::net::PosServer::standbyChanged, shared, &vt::app::PosShared::networkChanged);
        // The standby gone: kept for Store Check (it was keeping a copy).
        auto standbyThere = std::make_shared<bool>(false);
        QObject::connect(server.get(), &vt::net::PosServer::standbyChanged, shared, [raw = server.get(), shared, standbyThere] {
            bool now = false;
            for (const QVariant &c : raw->connections())
                now = now || c.toMap().value(u"standby"_s).toBool();
            if (*standbyThere && !now)
                shared->noteProblem("standby", {});
            *standbyThere = now;
        });
    }
    // The ILSA price book kept in step by itself (every 15 minutes): only on the computer that serves the
    // store (vt-server runs it with --serve), never on a tablet or billboard.
    std::unique_ptr<vt::app::IlsaSync> ilsaSync;
    if (server) {
        ilsaSync = std::make_unique<vt::app::IlsaSync>(&pos);
        ilsaSync->start();
    }
    // Billboards' TVs to standby outside their hours and woken at their start (Store Settings >
    // Billboards: Power the TV off outside its hours): from the store's server, every 30 seconds.
    QTimer billboardPower;
    if (server) {
        shared->billboardPowerOn = true;
        QObject::connect(&billboardPower, &QTimer::timeout, shared, [shared] { vt::app::PosService::billboardPowerTick(shared); });
        billboardPower.start(30 * 1000);
        QTimer::singleShot(5 * 1000, shared, [shared] { vt::app::PosService::billboardPowerTick(shared); });
    }
    if (cli.isSet(o.headless) || gServeHeadless)
        return qApp->exec();

    LayoutController controller(*layout);
    controller.setPos(&pos);
    controller.setIlsaSync(ilsaSync.get());
#ifndef Q_OS_ANDROID
    // Serial barcode scanners (USB-serial adapters) ring items in like a keyboard scanner: every
    // USB-serial port unless site.conf's SERIAL_SCANNER says otherwise, but never a port a "file"
    // printer prints to (a serial printer or pole display).
    SerialScanners serialScanners;
    serialScanners.setSkip([&pos] {
        QStringList out;
        for (const auto &p : pos.settings().printers)
            if (p.type == "file" && !p.path.empty())
                out << QString::fromStdString(p.path);
        return out;
    });
    QObject::connect(&serialScanners, &SerialScanners::scanned, &controller, &LayoutController::scanned);
    serialScanners.start();
#endif
    controller.setSaver([&hub, &controller](const vt::layout::Layout &l, QString *error) {
        return hub.save(l, error, &controller);
    });
    QObject::connect(&hub, &vt::net::LayoutHub::layoutChanged, &controller,
                     [&controller](const vt::layout::Layout &l, const void *origin) {
        if (origin != &controller)
            controller.replaceLayout(l);
    });

    // A self-order kiosk for guests: by option, or this terminal's setting.
    if (cli.isSet(o.selfOrder) || pos.screenMode() == u"selfOrder")
        pos.enableSelfOrder();
    if (cli.isSet(o.login) && !pos.loginWithPin(cli.value(o.login))) {
        qCritical().noquote() << "That PIN is not recognized.";
        return 1;
    }
    if (cli.isSet(o.stress)) {
        shared->settings.setupDone = true;   // no setup guide over the dinner
        // The watching manager stays logged in (nobody touches this screen),
        // and the screen stays on: the pages keep going around.
        shared->settings.autoLogoutMinutes = 0;
        shared->settings.screenSaverMinutes = 0;
        pos.loginWithPin(u"1234"_s);         // the manager watches
    }
    const auto engine = showUi(cli, o, controller);
    if (!engine)
        return 1;

    // The stress test: pretend staff on this store while the screen runs.
    std::unique_ptr<vt::net::StressRunner> stress;
    if (cli.isSet(o.stress)) {
        vt::net::StressOptions so;
        so.minutes = cli.value(o.stressMinutes).toInt();
        so.speed = cli.value(o.stressSpeed).toDouble();
        so.servers = cli.value(o.stressServers).toInt();
        so.hours = cli.isSet(o.stressHours) ? cli.value(o.stressHours).toDouble() : 0;
        so.load = cli.value(o.stressLoad).toInt();
        so.dbPath = dbPath;
        so.writer = writer.get();
        vt::net::StressRunner::tablesOn(*layout, so.tables, so.barSeats);
        stress = std::make_unique<vt::net::StressRunner>(shared, &hub, so);
        QString error;
        if (!stress->start(&error)) {
            qCritical().noquote() << "The stress test could not start:" << error;
            return 1;
        }
        qInfo().noquote() << "Stress test: the store is in" << dataDirOf(cli, o);
        if (auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().value(0))) {
            window->setProperty("stress", QVariant::fromValue(static_cast<QObject *>(stress.get())));
            vt::net::StressRunner *raw = stress.get();
            QObject::connect(window, &QQuickWindow::frameSwapped, raw, [raw] { raw->frameDrawn(); });
        }
        const QString reportFile = QDir(dataDirOf(cli, o)).filePath(u"stress-report.txt"_s);
        const bool exitAfter = cli.isSet(o.stressExit);
        QObject::connect(stress.get(), &vt::net::StressRunner::done, qApp, [&stress, reportFile, exitAfter](bool passed) {
            QFile f(reportFile);
            if (f.open(QIODevice::WriteOnly | QIODevice::Text))
                f.write(stress->report().toUtf8());
            qInfo().noquote() << stress->report();
            qInfo().noquote() << "Report saved:" << reportFile;
            if (exitAfter)
                QTimer::singleShot(500, qApp, [passed] { QCoreApplication::exit(passed ? 0 : 3); });
        });
    }
    return qApp->exec();
}

// --- commands to the server running on this machine ------------------------------------

int runPairingCode(const Args &cli, const Options &o)
{
    QLocalSocket socket;
    socket.connectToServer(controlSocketOf(cli, o));
    if (!socket.waitForConnected(3000)) {
        qCritical().noquote() << "No ViewTouch server is running with the data in" << dataDirOf(cli, o)
                              << "(it must run with --serve or --headless):" << socket.errorString();
        return 1;
    }
    socket.write("pair\n");
    socket.flush();
    QByteArray answer;
    while (!answer.contains('\n') && socket.waitForReadyRead(5000))
        answer += socket.readAll();
    const QJsonObject o2 = QJsonDocument::fromJson(answer.trimmed()).object();
    if (o2.value(u"code").toString().isEmpty()) {
        qCritical().noquote() << "The server did not give a code.";
        return 1;
    }
    qInfo().noquote() << u"Pairing code: %1  (one device, until %2)"_s.arg(o2.value(u"code").toString(),
                                                                          o2.value(u"until").toString());
    qInfo().noquote() << "Type it on the new terminal's Join screen.";
    return 0;
}

// --- reports for the web reporting page (vt-web-reports) ------------------------------------

int runExportReports(const Args &cli, const Options &o)
{
    vt::storage::ReportExportOptions options;
    options.database = dbPathOf(cli, o);
    options.outDir = cli.value(o.exportReports);
    for (const auto &[option, date] : {std::pair{&o.reportsFrom, &options.from}, std::pair{&o.reportsTo, &options.to}}) {
        if (!cli.isSet(*option))
            continue;
        *date = QDate::fromString(cli.value(*option).trimmed(), u"yyyy-MM-dd"_s);
        if (!date->isValid()) {
            qCritical().noquote() << u"--%1: dates are written like 2026-11-09."_s.arg(option->names().constFirst());
            return 1;
        }
    }
    if (cli.isSet(o.eodPdf)) {
        options.onClosedDay = [&options](const QString &storeName, std::int64_t dayId, std::int64_t openedAt,
                                         const std::vector<vt::core::Report> &summary) {
            const QString date = QDateTime::fromMSecsSinceEpoch(openedAt).toString(u"yyyy-MM-dd"_s);
            QFile f(QDir(options.outDir).filePath(u"%1 day %2 (today's layout).pdf"_s.arg(date).arg(dayId)));
            if (f.open(QIODevice::WriteOnly)) {
                vt::print::writeDaySummaryPdf(&f, storeName + u" · End of day %1 (day %2)"_s.arg(date).arg(dayId), summary, {});
                qInfo().noquote() << "  " << f.fileName();
            }
        };
    }
    const vt::storage::ReportExportResult r = vt::storage::exportReports(options);
    if (!r.ok) {
        qCritical().noquote() << "Exporting the reports failed:" << r.error;
        return 1;
    }
    qInfo().noquote() << u"Wrote %1 report files for %2 business day(s) to %3"_s.arg(r.files.size())
                             .arg(r.days.size()).arg(QDir(options.outDir).absolutePath());
    for (const QString &d : r.days)
        qInfo().noquote() << "  day" << d;
    return 0;
}

// --- backups from the command line ---------------------------------------------------------

int runBackup(const Args &cli, const Options &o)
{
    const QString dir = backupDirOf(cli, o);
    QString target = QDir(dir).filePath(vt::storage::backupFileName(QDateTime::currentDateTime()));
    QString error;
    if (!QDir().mkpath(dir) || !vt::storage::backupDatabase(dbPathOf(cli, o), target, &error)) {
        qCritical().noquote() << "Backup failed:" << (error.isEmpty() ? u"cannot create "_s + dir : error);
        return 1;
    }
    // The store encrypts its backups: this one too.
    if (const auto [key, salt] = vt::storage::backupKeyOf(target); !key.isEmpty()) {
        QString sealed = target;
        sealed.replace(u".db"_s, u".vtbak"_s);
        QTemporaryDir check;
        const bool ok = vt::storage::sealFile(target, sealed, key, salt, &error)
                        && vt::storage::openSealedFileWithKey(sealed, check.filePath(u"check.db"_s), key, &error)
                        && vt::storage::verifyDatabase(check.filePath(u"check.db"_s), &error);
        QFile::remove(target);
        if (!ok) {
            QFile::remove(sealed);
            qCritical().noquote() << "Encrypting the backup failed:" << error;
            return 1;
        }
        target = sealed;
    }
    vt::storage::pruneBackups(dir, cli.value(o.backupKeep).toInt());
    qInfo().noquote() << "Backed up to" << target;
    return 0;
}

// --- the standby server --------------------------------------------------------------------

// The store's main server answering for `storeId` on the network, if any.
std::optional<vt::net::FoundServer> findMainServer(const QString &storeId, const QByteArray &key, int waitMs, quint16 port)
{
    if (storeId.isEmpty() || key.isEmpty())   // no standby ever: nothing could have taken over
        return std::nullopt;
    vt::net::ServerFinder finder;
    finder.setKey([key] { return key; });
    std::optional<vt::net::FoundServer> found;
    QEventLoop loop;
    QObject::connect(&finder, &vt::net::ServerFinder::found, &loop, [&](const vt::net::FoundServer &s) {
        if (s.id == storeId && s.role == u"main" && s.proven) {
            found = s;
            loop.quit();
        }
    });
    QTimer::singleShot(waitMs, &loop, &QEventLoop::quit);
    finder.search(port);
    loop.exec();
    return found;
}

int runStandby(const Args &cli, const Options &o)
{
    const QString dataDir = dataDirOf(cli, o);
    QDir().mkpath(dataDir);
    const QString dbPath = dbPathOf(cli, o);
    QLockFile lock(dbPath + u".lock"_s);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        qCritical().noquote() << u"Another ViewTouch is using %1."_s.arg(dbPath);
        return 1;
    }
    const QString credentialFile = QDir(dataDir).filePath(u"standby.json"_s);
    std::optional<vt::net::Credentials> creds = vt::net::Credentials::load(credentialFile);
    QString where = cli.isSet(o.standby) ? cli.value(o.standby) : u"auto"_s;
    if (cli.isSet(o.pair) || !creds || creds->replicaKey.size() < 32) {
        if (!cli.isSet(o.pair)) {
            qCritical().noquote() << "The first time, add --pair <code> (Manager -> Terminals -> Pair a Device).";
            return 1;
        }
        QString host = where;
        quint16 port = vt::net::DefaultPort;
        if (where == u"auto") {   // the first store on the network
            vt::net::ServerFinder finder;
            QEventLoop loop;
            QObject::connect(&finder, &vt::net::ServerFinder::found, &loop, [&](const vt::net::FoundServer &s) {
                if (s.role == u"main") {
                    host = s.host;
                    port = s.port;
                    loop.quit();
                }
            });
            QTimer::singleShot(3000, &loop, &QEventLoop::quit);
            finder.search();
            loop.exec();
            if (host == u"auto") {
                qCritical().noquote() << "No ViewTouch store answered on the network; give its address.";
                return 1;
            }
        } else if (const qsizetype colon = host.lastIndexOf(u':'); colon > 0) {
            port = quint16(host.mid(colon + 1).toUInt());
            host = host.left(colon);
        }
        vt::net::Pairer pairer;
        pairer.setStandby(true);
        bool ok = false;
        QString error;
        QEventLoop loop;
        QObject::connect(&pairer, &vt::net::Pairer::finished, &loop,
                         [&](bool success, const vt::net::Credentials &c, const QString &e) {
            ok = success;
            error = e;
            if (success)
                creds = c;
            loop.quit();
        });
        pairer.start(host, port, cli.value(o.pair), u"Standby (%1)"_s.arg(QSysInfo::machineHostName()));
        loop.exec();
        if (!ok) {
            qCritical().noquote() << "Pairing the standby failed:" << error;
            return 1;
        }
        creds->save(credentialFile, &error);
        qInfo().noquote() << "This computer is the standby of" << creds->serverName << "at" << creds->host;
        if (cli.isSet(o.pairOnly))
            return 0;
    }

    vt::net::ReplicaClient replica(dbPath, *creds);
    QObject::connect(&replica, &vt::net::ReplicaClient::credentialsChanged, &replica,
                     [credentialFile](const vt::net::Credentials &c) { c.save(credentialFile); });
    const quint16 port = cli.isSet(o.port) ? quint16(cli.value(o.port).toUInt()) : vt::net::DefaultPort;
    vt::net::StandbyListener listener(dbPath, creds->serverId);
    if (!listener.listen(port))
        qWarning().noquote() << "Screens can't ask this standby to take over (port" << port << "):"
                             << listener.errorString();
    QObject::connect(&replica, &vt::net::ReplicaClient::synced, &listener, [&listener] { listener.setReady(true); });
    vt::net::DiscoveryResponder discovery(
        [&creds] { return std::pair{creds->serverId, creds->serverName}; }, listener.port());
    discovery.setRole(u"standby"_s);
    discovery.setKey([&creds] { return creds->replicaKey; });
    if (!discovery.listen(port))
        qWarning().noquote() << "Screens can't find this standby by themselves:" << discovery.errorString();
    bool tookOver = false;
    QObject::connect(&listener, &vt::net::StandbyListener::takeOverRequested, &replica, [&](const QString &by) {
        qWarning().noquote() << "Taking over as the main server:" << by;
        replica.stop();
        tookOver = true;
        QFile marker(dbPath + u".took-over"_s);
        if (marker.open(QIODevice::WriteOnly))
            marker.write(by.toUtf8());
        QTimer::singleShot(300, qApp, [] { QCoreApplication::exit(kTookOver); });
    });
    // No word from the main server for a while (it pings every few
    // seconds): take over by itself, as if a manager had asked.
    QTimer silence;
    silence.setInterval(1000);
    QObject::connect(&silence, &QTimer::timeout, &replica, [&] {
        const qint64 heard = replica.lastHeard();
        if (heard > 0 && !replica.inSync() && !tookOver
            && QDateTime::currentMSecsSinceEpoch() - heard > kTakeOverSeconds * 1000)
            emit listener.takeOverRequested(u"by itself (the main server stopped answering)"_s);
    });
    silence.start();
    replica.start();
    const int code = QCoreApplication::exec();
    return tookOver ? kTookOver : code;
}

// --- factory reset and demo data -----------------------------------------------------------

int runFactoryReset(const Args &cli, const Options &o)
{
    const QString dbPath = dbPathOf(cli, o);
    QLockFile lock(dbPath + u".lock"_s);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        qCritical().noquote() << u"ViewTouch is running on %1. Stop it first "
                                 "(installed as a service: sudo systemctl stop vtmodern vtmodern-kiosk)."_s.arg(dbPath);
        return 1;
    }
    if (QFile::exists(dbPath)) {
        QString error;
        const QString target = backupBeforeReset(cli, o, &error);
        if (target.isEmpty()) {
            qCritical().noquote() << "Not reset: the backup failed:" << error;
            return 1;
        }
        qInfo().noquote() << "Backed up to" << target;
    }
    wipeStore(cli, o);
    qInfo().noquote() << "Factory reset done. The next start begins with the starter pages, menu, staff and settings.";
    return 0;
}

int runDemoData(const Args &cli, const Options &o)
{
    const QString dbPath = dbPathOf(cli, o);
    QDir().mkpath(QFileInfo(dbPath).absolutePath());
    QLockFile lock(dbPath + u".lock"_s);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        qCritical().noquote() << u"ViewTouch is running on %1. Stop it first."_s.arg(dbPath);
        return 1;
    }
    vt::storage::PosStore store(dbPath);
    QString error;
    if (!store.open(&error)) {
        qCritical().noquote() << "Cannot open the database:" << error;
        return 1;
    }
    vt::storage::LayoutStore pages(dbPath);   // so backups and checks see a whole store
    pages.open();
    auto readSeed = [](const QString &name) {
        QFile f(u":/seed/pos/"_s + name);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()) : QJsonDocument();
    };
    if (!store.hasMenu() || cli.isSet(o.resetMenu)) {
        if (!store.seed(vt::app::settingsFromJson(readSeed(u"settings.json"_s).object()),
                        vt::app::menuFromJson(readSeed(u"menu.json"_s).array()),
                        vt::app::employeesFromJson(readSeed(u"employees.json"_s).array()), &error,
                        vt::app::ingredientsFromJson(readSeed(u"ingredients.json"_s).array()))) {
            qCritical().noquote() << "Could not store the starter menu:" << error;
            return 1;
        }
    }
    auto data = store.load();
    if (!data) {
        qCritical("Cannot read the store.");
        return 1;
    }
    vt::storage::AsyncWriter writer(dbPath);
    vt::storage::SqlPosSink sink(writer);
    vt::app::PosService pos(std::move(*data), &sink);
    qInfo("Playing two months of service (the same months last year, and a few days years back)...");
    const QString result = vt::app::fillDemoData(pos, QDateTime::currentMSecsSinceEpoch());
    writer.flush();
    if (result.startsWith(u"This store"_s)) {
        qCritical().noquote() << result;
        return 1;
    }
    qInfo().noquote() << result;
    return 0;
}

// Read a password from the terminal without showing it.
QString askPassword(const QString &prompt)
{
    QTextStream out(stdout);
    out << prompt << Qt::flush;
#ifdef Q_OS_UNIX
    termios old {};
    const bool tty = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &old) == 0;
    if (tty) {
        termios quiet = old;
        quiet.c_lflag &= ~tcflag_t(ECHO);
        tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
    }
#endif
    QTextStream in(stdin);
    const QString line = in.readLine();
#ifdef Q_OS_UNIX
    if (tty)
        tcsetattr(STDIN_FILENO, TCSANOW, &old);
#endif
    out << Qt::endl;
    return line;
}

int runRestore(const Args &cli, const Options &o)
{
    const QString dbPath = dbPathOf(cli, o);
    QDir().mkpath(QFileInfo(dbPath).absolutePath());
    QLockFile lock(dbPath + u".lock"_s);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        qCritical().noquote() << u"ViewTouch is running on %1. Stop it first "
                                 "(installed as a service: sudo systemctl stop vtmodern vtmodern-kiosk)."_s.arg(dbPath);
        return 1;
    }
    QString keptAs, error;
    QString backup = cli.value(o.restore);
    QTemporaryDir opened;
    if (vt::storage::isSealed(backup)) {
        // Encrypted: this store's own key opens it (same computer); else the password.
        const QString plain = opened.filePath(u"restore.db"_s);
        bool ok = false;
        if (QFile::exists(dbPath)) {
            if (const QByteArray key = vt::storage::backupKeyOf(dbPath).first; !key.isEmpty())
                ok = vt::storage::openSealedFileWithKey(backup, plain, key);
        }
        if (!ok) {
            QString password = qEnvironmentVariable("VTM_BACKUP_PASSWORD");
            if (password.isEmpty())
                password = askPassword(u"Backup password: "_s);
            QFile::remove(plain);
            if (!vt::storage::openSealedFile(backup, plain, password, &error)) {
                qCritical().noquote() << "Restore failed:" << error;
                return 1;
            }
        }
        backup = plain;
    }
    if (!vt::storage::restoreDatabase(backup, dbPath, &keptAs, &error)) {
        qCritical().noquote() << "Restore failed:" << error;
        return 1;
    }
    qInfo().noquote() << "Restored" << cli.value(o.restore) << "to" << dbPath;
    if (!keptAs.isEmpty())
        qInfo().noquote() << "The previous database is kept as" << keptAs;
    return 0;
}

// Environment that must be set before the application starts:
// - a server without a screen (and --help, --backup...) needs no display, so
//   it gets the offscreen platform unless the user chose one;
// - a kiosk must exit when its compositor dies (systemd then restarts both)
//   instead of waiting to reconnect, as KDE asks Qt apps to.
void prepareEnvironment(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i) {
        const QByteArrayView arg(argv[i]);
        const bool command = arg == "--backup" || arg == "--restore" || arg.startsWith("--restore=")
                             || arg == "--factory-reset" || arg == "--demo-data"
                             || arg == "--pairing-code" || arg == "-h"
                             || arg == "--export-reports" || arg.startsWith("--export-reports=")
                             || arg == "--help" || arg == "--help-all" || arg == "-v" || arg == "--version";
        // One-shot commands answer on the terminal, even through a pipe
        // (Qt would otherwise send the messages to the journal).
        if (command)
            qputenv("QT_FORCE_STDERR_LOGGING", "1");
        if ((command || arg == "--headless") && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
            qputenv("QT_QPA_PLATFORM", "offscreen");
        if (arg == "--kiosk")
            qunsetenv("QT_WAYLAND_RECONNECT");
    }
}


#ifdef Q_OS_UNIX
// systemctl stop (SIGTERM), Ctrl+C and SIGHUP end the event loop normally, so
// queued database writes are flushed and the database lock is released. The
// handler only writes to a socket; the event loop does the rest.
int signalPipe[2] = {-1, -1};

void onSignal(int)
{
    const char byte = 1;
    [[maybe_unused]] const auto n = ::write(signalPipe[0], &byte, 1);
}

void quitOnSignals(QCoreApplication &app)
{
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, signalPipe) != 0)
        return;
    auto *notifier = new QSocketNotifier(signalPipe[1], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier] {
        notifier->setEnabled(false);
        char byte;
        [[maybe_unused]] const auto n = ::read(signalPipe[1], &byte, 1);
        qInfo("Stopping");
        QCoreApplication::quit();
    });
    struct sigaction sa = {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    for (int sig : {SIGTERM, SIGINT, SIGHUP})
        ::sigaction(sig, &sa, nullptr);
}
#endif

} // namespace

int main(int argc, char *argv[])
{
    prepareEnvironment(argc, argv);
    QGuiApplication app(argc, argv);
    qml_register_types_ViewTouch();
    Q_INIT_RESOURCE(qmake_ViewTouch);
    Q_INIT_RESOURCE(vtm_ui_raw_qml_0);
    QGuiApplication::setApplicationVersion(vt::net::appBuild().version);   // 0.9.1283
    QGuiApplication::setApplicationName(u"ViewTouch"_s);
    QGuiApplication::setOrganizationName(u"ViewTouch"_s);
    QQuickStyle::setStyle(u"Fusion"_s);   // editor chrome; POS pages draw themselves
#ifdef Q_OS_UNIX
    quitOnSignals(app);
#endif

    const Options o;
    QCommandLineParser cli;
    cli.setApplicationDescription(u"ViewTouch point of sale.\n\n"
        "One machine keeps the data (standalone, or --serve for other terminals);\n"
        "other terminals run with --connect <server>."_s);
    cli.addHelpOption();
    cli.addVersionOption();
    const QList<QCommandLineOption> all = {o.config, o.dataDir, o.db, o.layout, o.resetLayout, o.resetMenu, o.serve,
        o.port, o.listen, o.headless, o.connect, o.pair, o.terminal, o.kiosk, o.selfOrder, o.touchKeyboard, o.customerDisplay, o.factoryReset, o.demoData, o.standby, o.pairOnly, o.windowed, o.screen, o.login, o.page, o.afterLogin, o.station, o.edit, o.select, o.size,
        o.screenshot, o.backupDir, o.backupKeep, o.backupEvery, o.backup, o.restore, o.pairingCode, o.exportDir,
        o.exportReports, o.eodPdf, o.reportsFrom, o.reportsTo,
        o.stress, o.stressMinutes, o.stressSpeed, o.stressServers, o.stressHours, o.stressLoad, o.stressExit};
    cli.addOptions(all);
    cli.process(app);

    Args args(cli);
    if (cli.isSet(o.config)) {
        QString error;
        if (!args.loadConfig(cli.value(o.config), all, &error)) {
            qCritical().noquote() << error;
            return 1;
        }
    }
#ifdef Q_OS_ANDROID
    // A tablet is a terminal of a store: find it and pair on screen, then
    // connect to it on every start.
    args.setDefault(o.connect, u"auto"_s);
    keepScreenOn();
    for (const char *font : {":/fonts/DejaVuSans.ttf", ":/fonts/DejaVuSans-Bold.ttf"})
        QFontDatabase::addApplicationFont(QString::fromLatin1(font));
#endif
    if (args.isSet(o.station))
        return runStation(args, o);
    // A stress test never touches a real store: a folder of its own.
    if (args.isSet(o.stress))
        args.setDefault(o.dataDir, QDir(Options::defaultDataDir()).filePath(
                                       u"stress-tests/"_s + QDateTime::currentDateTime().toString(u"yyyy-MM-dd-HHmmss"_s)));
    if (args.isSet(o.factoryReset)) {
        const int code = runFactoryReset(args, o);
        if (code != 0 || !args.isSet(o.demoData))
            return code;
    }
    if (args.isSet(o.demoData))
        return runDemoData(args, o);
    if (args.isSet(o.backup))
        return runBackup(args, o);
    if (args.isSet(o.exportReports))
        return runExportReports(args, o);
    if (args.isSet(o.restore))
        return runRestore(args, o);
    if (args.isSet(o.pairingCode))
        return runPairingCode(args, o);
    if (args.isSet(o.connect))
        return runTerminal(args, o);
    // The store's servers hand over to each other: a standby that took over
    // serves from then on; a server that finds the store served elsewhere
    // becomes the standby.
    int code = args.isSet(o.standby) ? runStandby(args, o) : runStore(args, o);
    while (code == kTookOver || code == kBecomeStandby) {
        if (code == kTookOver) {
            gServeHeadless = true;
            code = runStore(args, o);
        } else {
            code = runStandby(args, o);
        }
    }
    if (code != kFactoryReset)
        return code;
    // The stores are closed now: wipe, then start again - systemd does that
    // for the services; otherwise start a new ViewTouch with the same options.
    wipeStore(args, o);
    qInfo("Factory reset done; starting again.");
    if (qEnvironmentVariableIsSet("INVOCATION_ID") || qEnvironmentVariableIsSet("VTM_STATION"))
        return kFactoryReset;
    QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
    return 0;
}
