// PosService: the End of Day archive (app/eod_archive.hh). At End of Day the day's summary PDF goes
// into <data>/eod-archive/<year>/, read-only, with a record in the database's hash chain; old days
// move to the long-term folder (Store Settings > Backups) when one is set; the whole archive is
// checked. Manager > Reports > End of Day archive lists the days and shows a day's PDF, page by
// page, drawn on the store's computer (tablets fetch the pages a part at a time).

#include "app/eod_archive.hh"
#include "app/i18n.hh"
#include "app/pos_json.hh"
#include "app/pos_service.hh"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThreadPool>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

namespace {

// "Mill Reynolds" -> "MR"; one word: its first two letters.
std::string initialsOf(const std::string &name)
{
    const QStringList words = QString::fromStdString(name).split(u' ', Qt::SkipEmptyParts);
    if (words.isEmpty())
        return {};
    if (words.size() == 1)
        return words[0].left(2).toUpper().toStdString();
    QString out;
    for (const QString &w : words)
        out += w.left(1).toUpper();
    return out.toStdString();
}

constexpr qint64 kPagePart = 256 * 1024;   // a page's JPEG goes to a tablet this much at a time
constexpr int kPageDpi = 110;

QVariantMap checkVariant(const eod::Check &c, std::int64_t at)
{
    QVariantMap status;
    for (const eod::DayStatus &s : c.status)
        status.insert(QString::number(s.seq), s.state);
    return {{u"ok"_s, c.ok}, {u"problem"_s, c.problem}, {u"days"_s, c.days}, {u"checked"_s, c.checked},
            {u"unreachable"_s, c.unreachable}, {u"at"_s, qint64(at)}, {u"status"_s, status}};
}

QString pagesDir(const PosShared *s)
{
    if (!s->archivePagesDir.isEmpty())
        return s->archivePagesDir;
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + u"/eod-archive-pages"_s;
}

} // namespace

QList<std::pair<QString, QString>> PosService::endOfDayReportChoices()
{
    return {{u"sales"_s, tr("Sales Summary")}, {u"deposit"_s, tr("Deposit and Balance")}, {u"drawer"_s, tr("Drawers")},
            {u"servers"_s, tr("Server Sales")}, {u"tips"_s, tr("Tips")}, {u"labor"_s, tr("Labor")},
            {u"categories"_s, tr("Sales by Category")}, {u"gp"_s, tr("Gross Profit by Department")},
            {u"items"_s, tr("Item Sales")}, {u"hourly"_s, tr("Sales by Hour")}, {u"expenses"_s, tr("Expenses")},
            {u"exceptions"_s, tr("Exceptions")},
            // Not in the usual list; a store can add them.
            {u"buydowns"_s, tr("Buydowns")}, {u"transfers"_s, tr("Transfers")}, {u"audit"_s, tr("Audit Trail")},
            {u"accounting"_s, tr("Accounting")}};
}

QStringList PosService::endOfDaySummaryIds(const std::string &chosen)
{
    static const QStringList usual = {u"sales"_s, u"deposit"_s, u"drawer"_s, u"servers"_s, u"tips"_s, u"labor"_s,
                                      u"categories"_s, u"gp"_s, u"items"_s, u"hourly"_s, u"expenses"_s, u"exceptions"_s};
    QStringList known;
    for (const auto &[id, title] : endOfDayReportChoices())
        known << id;
    QStringList out;
    for (const QString &line : QString::fromStdString(chosen).split(QRegularExpression(u"[\\n,]"_s), Qt::SkipEmptyParts)) {
        const QString id = line.trimmed();
        if (known.contains(id) && !out.contains(id))
            out << id;
    }
    return out.isEmpty() ? usual : out;
}

// The End of Day cover sheet (owner 2026-12-21; core/cover_sheet.hh): today's numbers as the envelope shows
// them. Only once the day's drawers are counted (End of Day): the Cash Deposit is what was counted.
CoverSheet PosService::coverSheet() const
{
    const PosSettings &st = s_->settings;
    const TaxRates &rates = st.tax;
    CoverSheet c;
    c.store = st.coverName.empty() ? st.storeName : st.coverName;
    const QDateTime opened = QDateTime::fromMSecsSinceEpoch(s_->day.openedAt ? dayBegan() : now());
    c.date = i18n::locale().toString(opened.date(), u"ddd M/d/yyyy"_s).toStdString();
    c.z = "Z #" + zNumber(s_->day.id);
    c.customers = std::to_string(customerCount());
    const auto clock = [](std::int64_t ms) { return i18n::timeText(QDateTime::fromMSecsSinceEpoch(ms).time()).toStdString(); };

    // The morning's ticks: the weather as the cashier confirmed it (else the internet's now), each humidor.
    const bool ticksToday = st.checklistDayId == s_->day.id;
    std::vector<std::string> humidity;
    for (const QString &name : humidorNames()) {
        const std::string h = name.toStdString();
        const std::string key = "humidor:" + h;
        for (const auto &t : st.checklistTicks)
            if (ticksToday && t.list == "opening" && t.task == key && !t.value.empty()) {
                const QStringList v = QString::fromStdString(t.value).split(u'|');
                humidity.push_back(h + "  " + v.value(0).toStdString() + "% / " + v.value(1).toStdString() + "   ·   "
                                   + clock(t.at) + "   ·   " + initialsOf(t.by));
            }
    }
    for (std::size_t i = 0; i < humidity.size(); ++i)
        c.humidity += (i ? "      " : "") + humidity[i];
    for (const auto &t : st.checklistTicks)
        if (ticksToday && t.list == "opening" && t.task == "weather" && !t.value.empty())
            c.weather = t.value;
    if (c.weather.empty())
        c.weather = s_->weatherNow;

    // Day totals.
    Money cards, mfr, bh, gcRedeemed, gcSold, deposit, overShort;
    for (const Check &k : s_->closedToday) {
        if (k.training)
            continue;
        for (const Payment &p : k.payments) {
            if (p.kind == TenderKind::Card)
                cards += p.amount;
            else if (p.kind == TenderKind::GiftCard)
                gcRedeemed += p.amount;
            else if (p.kind == TenderKind::Coupon) {
                // Manufacturer's coupons: MFR, MFG or Manufacturer in the payment type's name (as the scanned
                // coupon finds its button); every other coupon is the store's own (BUTTHEAD'S COUPON).
                const QString n = QString::fromStdString(p.tenderName).toLower();
                (n.contains(u"mfr"_s) || n.contains(u"mfg"_s) || n.contains(u"manufacturer"_s) ? mfr : bh) += p.amount;
            }
        }
        for (const OrderLine &l : k.lines)
            if (l.isGiftCard() && !l.voided)
                gcSold += l.total();
    }
    for (const DrawerSession &d : s_->drawers) {
        Money cash;
        for (const Check &k : s_->closedToday)
            if (k.drawerSession == d.id)
                cash += cashIntoDrawer(k, rates);
        const Money inDrawer = d.open() ? d.startingCash + cash + d.movementsTotal() : d.counted;
        deposit += inDrawer - d.startingCash;
        if (!d.open())
            overShort += d.overShort();
    }
    // The cards that really ran (owner 2026-12-29: "Actual cards not on eod cover sheet"): the card terminal's
    // total typed at the day's last count, not what was rung as a card. Cards rung since that count: it isn't
    // the whole day's, so what was rung is shown.
    const DrawerSession *terminal = nullptr;
    for (const DrawerSession &d : s_->drawers)
        if (!d.open() && d.cardTerminalEntered && (!terminal || d.closedAt > terminal->closedAt))
            terminal = &d;
    if (terminal && terminal->cardsRung != cardsRungBetween(s_->day.openedAt, now()))
        terminal = nullptr;
    if (terminal)
        cards = terminal->cardTerminal;
    const auto money = [&](Money m) { return format(m).toStdString(); };
    const auto signedMoney = [&](Money m) { return (m.cents() > 0 ? "+" : "") + money(m); };
    c.totals = {{"Credit Cards", money(cards)},       {"Cash Deposit", money(deposit)},
                {"Coupons (mfr)", money(mfr)},        {"BH Coupons", money(bh)},
                {"GCards Redeemed", money(gcRedeemed)}, {"GCards Sold", money(gcSold)},
                {"Over/Short", signedMoney(overShort)}};
    // Cards off from what was rung: by how much, and with the cash (a sale paid cash but rung as a card shows
    // on both and cancels), as the Z ends.
    if (terminal && terminal->cardTerminal != terminal->cardsRung) {
        const Money off = terminal->cardTerminal - terminal->cardsRung;
        c.totals.push_back({"Cards Over/Short", signedMoney(off)});
        c.totals.push_back({"Cash + Cards", signedMoney(overShort + off)});
    }
    // The day's first opening count here that had a last count to check against: taken as it was, or not.
    for (const DrawerSession &d : s_->drawers) {
        if (d.openHow.empty())
            continue;
        const Money off = d.startingCash + d.changeFund - d.leftTill - d.leftChange;
        c.openingCount = initialsOf(d.openedBy) + "  "
                         + (d.openHow == "accepted" ? tr("accepted") : d.openHow == "changed" ? tr("changed") : tr("counted new")).toStdString()
                         + (off.cents() != 0 ? (off.cents() > 0 ? " +" : " ") + money(off) : std::string());
        break;
    }
    if (const Employee *u = user())
        c.closedBy = initialsOf(u->name) + "  " + clock(now());

    // Deliveries: those written down today (Cashier Duty > Log Delivery), then every invoice received today that
    // isn't one of them. Paid: how it was (written down), or "Yes" when a pay out from a drawer matches it (its
    // amount, or its invoice number or vendor in the pay out's reason). Pay outs matching neither are listed too.
    std::vector<const CashMovement *> payouts;
    std::vector<bool> used;
    const bool loggedToday = st.deliveryDayId == s_->day.id;
    for (const DrawerSession &d : s_->drawers)
        for (const CashMovement &m : d.movements)
            if (m.kind == CashMovement::Kind::Payout && m.at >= s_->day.openedAt) {
                // A refund isn't a delivery, and isn't on the sheet: it's with the exception tickets (owner 2027-01-01).
                if (m.category == tr("Refunds").toStdString())
                    continue;
                payouts.push_back(&m);
                // A written-down delivery's own (or one taken off again: put back in the drawer).
                used.push_back(loggedToday && std::ranges::any_of(st.deliveries, [&](const auto &x) { return x.movementId == m.id && x.drawerId == d.id; }));
            }
    const auto paidOut = [&](const std::string &vendor, const std::string &invoice, std::int64_t cents) -> std::string {
        for (std::size_t i = 0; i < payouts.size(); ++i) {
            const QString why = QString::fromStdString(payouts[i]->reason);
            const bool match = (cents != 0 && payouts[i]->amount.cents() == cents)
                               || (!invoice.empty() && why.contains(QString::fromStdString(invoice)))
                               || (!vendor.empty() && why.contains(QString::fromStdString(vendor), Qt::CaseInsensitive));
            if (!used[i] && match) {
                used[i] = true;
                return tr("Yes").toStdString();
            }
        }
        return {};
    };
    if (loggedToday)
        for (const auto &d : st.deliveries)
            if (!d.removed)
                c.deliveries.push_back({{d.vendor, d.invoice, d.amount.cents() ? money(d.amount) : std::string(),
                                         d.paid == "cash" ? tr("Cash").toStdString() : d.paid == "check" ? tr("Check").toStdString()
                                                                                    : paidOut(d.vendor, d.invoice, d.amount.cents())}});
    // Since the last End of Day: one received that evening, after closing, is on the next day's sheet (opening the
    // store moves the day's start to the morning).
    std::int64_t received = s_->day.openedAt;
    for (const PastDay &p : s_->pastDays)   // newest first; today's own is there already when the sheet is archived
        if (p.day.id != s_->day.id) {
            if (p.day.closedAt > 0)
                received = std::min(received, p.day.closedAt);
            break;
        }
    for (const recv::Receipt &r : s_->retailReceipts) {
        if (r.historyOnly || r.at < received)
            continue;
        const std::int64_t cents = r.typedTotal >= 0 ? r.typedTotal : r.totals().total;
        // Written down at the door and received after: one delivery (the same invoice number and amount or vendor).
        const auto same = [&](const PosSettings::LoggedDelivery &d) {
            return !d.removed && !r.invoice.empty() && QString::fromStdString(d.invoice).compare(QString::fromStdString(r.invoice), Qt::CaseInsensitive) == 0
                   && (d.amount.cents() == cents || QString::fromStdString(d.vendor).compare(QString::fromStdString(r.vendorName), Qt::CaseInsensitive) == 0);
        };
        if (loggedToday && std::ranges::any_of(st.deliveries, same))
            continue;
        c.deliveries.push_back({{r.vendorName, r.invoice, money(Money::fromCents(cents)), paidOut(r.vendorName, r.invoice, cents)}});
    }
    for (std::size_t i = 0; i < payouts.size(); ++i)
        if (!used[i]) {
            const CashMovement &m = *payouts[i];
            const std::string what = !m.reason.empty() ? m.reason : !m.category.empty() ? m.category : tr("Paid out").toStdString();
            c.deliveries.push_back({{what, "", money(m.amount), tr("Yes").toStdString()}});
        }

    // Tax-exempt sales, sales on account, purchases by staff.
    for (const Check &k : s_->closedToday) {
        if (k.training)
            continue;
        const Totals t = k.totals(rates);
        const std::string number = "#" + std::to_string(k.id);
        if (!k.taxExempt.empty())
            c.taxExempt.push_back({{k.customer.name.empty() ? k.taxExempt : k.customer.name, number, money(t.total)}});
        Money onAccount;
        for (const Payment &p : k.payments)
            if (p.kind == TenderKind::HouseAccount)
                onAccount += p.amount;
        if (onAccount.cents() != 0) {
            std::string who = k.customer.name;
            for (const Payment &p : k.payments)
                if (p.kind == TenderKind::HouseAccount && who.empty())
                    for (const CustomerRecord &r : s_->customers)
                        if (r.id == p.reference)
                            who = r.name;
            c.onAccount.push_back({{who, number, money(onAccount)}});
        }
        // A purchase by one of the staff: the check's customer is marked Employee (owner 2026-12-21).
        if (const CustomerRecord *who = k.customerId.empty() ? nullptr : s_->customer(k.customerId); who && who->employee)
            c.employeeSales.push_back({{initialsOf(who->name) + "  ·  " + tr("check %1").arg(QString::fromStdString(number)).toStdString(),
                                        money(t.total)}});
    }

    // Separate deposits, with their own total.
    Money depTotal;
    if (st.separateDepositDayId == s_->day.id)
        for (const auto &d : st.separateDeposits) {
            const std::string kind = (d.type == "house" ? tr("House pmt") : tr("Cig promo")).toStdString();
            c.deposits.push_back({{kind + " · " + d.from + (d.checkNumber.empty() ? "" : " #" + d.checkNumber), money(d.amount)}});
            depTotal += d.amount;
        }
    c.depositsTotal = money(depTotal);

    for (const char *w : {QT_TR_NOOP("Daily Sales Reconciliation"), QT_TR_NOOP("Weather"), QT_TR_NOOP("Deliveries"), QT_TR_NOOP("Vendor"), QT_TR_NOOP("Invoice #"), QT_TR_NOOP("Amount"), QT_TR_NOOP("Paid"),
                          QT_TR_NOOP("Tax-exempt sales"), QT_TR_NOOP("Customer"), QT_TR_NOOP("Check #"), QT_TR_NOOP("Sales on account"), QT_TR_NOOP("Account"), QT_TR_NOOP("None to report"),
                          QT_TR_NOOP("DAY TOTALS"), QT_TR_NOOP("Customers"), QT_TR_NOOP("Credit Cards"), QT_TR_NOOP("Cash Deposit"), QT_TR_NOOP("Coupons (mfr)"), QT_TR_NOOP("BH Coupons"),
                          QT_TR_NOOP("GCards Redeemed"), QT_TR_NOOP("GCards Sold"), QT_TR_NOOP("Over/Short"), QT_TR_NOOP("Cards Over/Short"), QT_TR_NOOP("Cash + Cards"), QT_TR_NOOP("Closed by"), QT_TR_NOOP("Opening count"), QT_TR_NOOP("SEPARATE DEPOSITS"),
                          QT_TR_NOOP("(not in the Cash Deposit)"), QT_TR_NOOP("Total"), QT_TR_NOOP("EMPLOYEE SALES"), QT_TR_NOOP("Humidity / TDS (morning):"), QT_TR_NOOP("Not entered")})
        c.words[w] = tr(w).toStdString();
    return c;
}

void PosService::archiveEndOfDay()
{
    if (s_->archiveDir.isEmpty() || s_->archiveDb.isEmpty())
        return;
    QVariantMap news{{u"at"_s, qint64(now())}, {u"dayId"_s, qint64(s_->day.id)}};
    const QDate date = QDateTime::fromMSecsSinceEpoch(s_->day.openedAt ? dayBegan() : now()).date();
    std::vector<Report> summary;
    for (const QString &id : endOfDaySummaryIds(s_->settings.eodReports))
        summary.push_back(buildReport(id));
    // The cover sheet first, when the store has one (Store Settings > EOD Cover Page: its name).
    std::optional<CoverSheet> cover;
    if (!s_->settings.coverName.empty())
        cover = coverSheet();
    const auto tickets = exceptionTickets();
    const QByteArray pdf = s_->printer ? s_->printer->endOfDayPdf(s_->settings, summary, tickets, s_->day.id,
                                                                  dayBegan(), cover ? &*cover : nullptr)
                                       : QByteArray();
    if (cover && s_->printer && s_->settings.coverPrint) {
        const PrinterConfig *p = s_->settings.printer(s_->settings.coverPrinter);
        const QByteArray one = s_->printer->coverPdf(*cover);
        if (!p || p->effectiveFormat() != "pdf")
            emit notice(tr("The cover sheet was not printed: choose a full-page printer in Store Settings > EOD Cover Page."));
        else if (one.isEmpty())
            emit notice(tr("The cover sheet couldn't be made."));
        else
            s_->printer->printPdf(s_->settings, one, tr("Daily Sales Reconciliation"), p->id);
    }
    QString error;
    std::optional<eod::Entry> kept;
    if (!pdf.isEmpty())
        kept = eod::archiveDay(s_->archiveDb, s_->archiveDir, s_->day.id, date, pdf, now(), &error);
    if (kept) {
        news.insert(u"file"_s, kept->file);
        news.insert(u"kind"_s, kept->kind);
    } else {
        news.insert(u"error"_s, pdf.isEmpty() ? tr("The End of Day PDF couldn't be made.") : error);
        s_->noteProblem("eodArchive", {}, ss(news.value(u"error"_s).toString()));
        emit notice(tr("The day was closed, but its PDF was not archived: %1").arg(news.value(u"error"_s).toString()));
    }
    s_->archiveNews = news;
    // Someone still on the clock (the closer): a final copy once they've clocked out, beside this one
    // (refreshSavedPunches). Only the punches differ.
    s_->finishPdf = {};
    if (kept && std::ranges::any_of(s_->punches, [this](const TimePunch &p) { return p.open() && p.clockIn >= s_->day.openedAt; }))
        s_->finishPdf = [s = s_, summary, tickets, cover, date, dayId = s_->day.id, began = dayBegan()](std::int64_t day, const Report &sales,
                                                                                                        std::int64_t at) mutable {
            if (day != dayId || !s->printer)
                return false;
            for (Report &r : summary)
                if (r.id == sales.id)
                    r = sales;
            const QByteArray last = s->printer->endOfDayPdf(s->settings, summary, tickets, dayId, began, cover ? &*cover : nullptr);
            QString why;
            return !last.isEmpty() && eod::archiveDay(s->archiveDb, s->archiveDir, dayId, date, last, at, &why).has_value();
        };

    // Away from the screen: older days to the long-term folder, then every day checked.
    const QString db = s_->archiveDb, dir = s_->archiveDir;
    const QString longTerm = qs(s_->settings.longTermArchiveDir);
    const QString store = qs(s_->settings.storeName);
    const int days = s_->settings.longTermArchiveDays;
    const QDate today = QDateTime::fromMSecsSinceEpoch(now()).date();
    const std::int64_t at = now();
    s_->archiveChecking = true;
    QPointer<PosService> self(this);
    QThreadPool::globalInstance()->start([=] {
        const eod::MoveResult moved = eod::moveOld(db, dir, longTerm, store, days, today, at);
        const eod::Check check = eod::verify(db, dir);
        QMetaObject::invokeMethod(self, [self, moved, check, at] {
            if (!self)
                return;
            PosShared *s = self->s_;
            s->archiveChecking = false;
            s->archiveCheck = checkVariant(check, at);
            s->archiveNews.insert(u"moved"_s, moved.moved);
            s->archiveNews.insert(u"warning"_s, moved.warning);
            s->archiveNews.insert(u"checked"_s, true);
            if (!moved.warning.isEmpty()) {
                s->noteProblem("eodArchiveMove", {}, ss(moved.warning));
                emit self->notice(tr("End of Day archive: %1").arg(moved.warning));
            }
            if (!check.ok) {
                s->noteProblem("eodArchive", {}, ss(check.problem));
                emit self->notice(tr("End of Day archive check: %1").arg(check.problem));
            } else {
                emit self->notice(tr("End of Day archive: the day's PDF is kept, and all %n archived day(s) check out.", nullptr,
                                     check.days)
                                  + (moved.moved > 0 ? u' ' + tr("%n moved to the long-term folder.", nullptr, moved.moved) : QString()));
            }
            emit s->dayChanged();
        }, Qt::QueuedConnection);
    });
}

QVariantMap PosService::eodArchive()
{
    if (!require(perm::Manager, tr("The End of Day archive")))
        return {{u"error"_s, tr("Managers only.")}};
    if (s_->archiveDb.isEmpty())
        return {{u"error"_s, tr("This computer keeps no End of Day archive (it isn't the store's server).")}};
    QString error;
    const std::vector<eod::Entry> all = eod::entries(s_->archiveDb, &error);
    const QVariantMap status = s_->archiveCheck.value(u"status"_s).toMap();
    QVariantList days;
    for (auto it = all.rbegin(); it != all.rend(); ++it) {
        const eod::Entry &e = *it;
        if (e.kind == u"moved"_s)
            continue;
        const QString path = eod::currentPath(all, e, s_->archiveDir);
        const bool away = QDir::isAbsolutePath(path) && path != QDir(s_->archiveDir).filePath(e.file);
        days << QVariantMap{{u"seq"_s, qint64(e.seq)}, {u"dayId"_s, qint64(e.dayId)}, {u"date"_s, e.date},
                            {u"kind"_s, e.kind}, {u"size"_s, qint64(e.size)}, {u"sha"_s, e.pdfSha},
                            {u"place"_s, away ? u"longTerm"_s : u"here"_s},
                            {u"reachable"_s, QFileInfo::exists(path)},
                            {u"file"_s, QFileInfo(path).fileName()},
                            {u"state"_s, status.value(QString::number(e.seq)).toString()},
                            {u"at"_s, qint64(e.at)}};
    }
    const QString longTerm = qs(s_->settings.longTermArchiveDir);
    return {{u"days"_s, days}, {u"error"_s, error}, {u"check"_s, s_->archiveCheck},
            {u"checking"_s, s_->archiveChecking}, {u"news"_s, s_->archiveNews},
            {u"longTerm"_s, QVariantMap{{u"folder"_s, longTerm}, {u"days"_s, s_->settings.longTermArchiveDays},
                                        {u"reachable"_s, !longTerm.isEmpty() && eod::longTermReachable(longTerm, s_->archiveDir)}}}};
}

QVariantMap PosService::checkEodArchiveNow()
{
    if (!require(perm::Manager, tr("Checking the End of Day archive")))
        return {{u"error"_s, tr("Managers only.")}};
    s_->archiveCheck = checkVariant(eod::verify(s_->archiveDb, s_->archiveDir), now());
    return s_->archiveCheck;
}

bool PosService::checkEodArchive()
{
    if (!require(perm::Manager, tr("Checking the End of Day archive")))
        return false;
    if (s_->archiveDb.isEmpty() || s_->archiveChecking)
        return true;
    s_->archiveChecking = true;
    const QString db = s_->archiveDb, dir = s_->archiveDir;
    const std::int64_t at = now();
    QPointer<PosService> self(this);
    QThreadPool::globalInstance()->start([=] {
        const eod::Check check = eod::verify(db, dir);
        QMetaObject::invokeMethod(self, [self, check, at] {
            if (!self)
                return;
            self->s_->archiveChecking = false;
            self->s_->archiveCheck = checkVariant(check, at);
            emit self->s_->dayChanged();
        }, Qt::QueuedConnection);
    });
    return true;
}

QVariantMap PosService::eodArchivePagePart(qint64 seq, int page, qint64 at)
{
    QVariantMap out{{u"seq"_s, seq}, {u"page"_s, page}, {u"at"_s, at}};
    if (!require(perm::Manager, tr("The End of Day archive"))) {
        out.insert(u"error"_s, tr("Managers only."));
        return out;
    }
    const std::vector<eod::Entry> all = eod::entries(s_->archiveDb);
    const auto e = std::ranges::find_if(all, [&](const eod::Entry &x) { return x.seq == seq && x.kind != u"moved"_s; });
    if (e == all.end()) {
        out.insert(u"error"_s, tr("No such archived day."));
        return out;
    }
    const QString path = eod::currentPath(all, *e, s_->archiveDir);
    if (!QFileInfo::exists(path)) {
        out.insert(u"error"_s, path != QDir(s_->archiveDir).filePath(e->file)
                                   ? tr("In the long-term archive, which is not reachable now.")
                                   : tr("The PDF is missing."));
        return out;
    }
    // Drawn once per page (an archived PDF never changes; a changed one shows on the check).
    const QString dir = pagesDir(s_);
    QDir().mkpath(dir);
    const QString count = QDir(dir).filePath(u"%1-%2.pages"_s.arg(seq).arg(e->pdfSha.left(16)));
    int pages = 0;
    {
        QFile f(count);
        if (f.open(QIODevice::ReadOnly))
            pages = f.readAll().trimmed().toInt();
    }
    if (pages <= 0) {
        QFile pdf(path);
        if (pdf.open(QIODevice::ReadOnly))
            pages = std::max(1, eod::pdfPageCount(pdf.readAll()));
        QFile f(count);
        if (f.open(QIODevice::WriteOnly))
            f.write(QByteArray::number(pages));
    }
    out.insert(u"pages"_s, pages);
    page = std::clamp(page, 1, pages);
    out.insert(u"page"_s, page);
    const QString jpeg = QDir(dir).filePath(u"%1-%2-%3.jpg"_s.arg(seq).arg(e->pdfSha.left(16)).arg(page));
    if (!QFileInfo::exists(jpeg)) {
        QString error;
        const QByteArray drawn = eod::renderPage(path, page, kPageDpi, &error);
        QFile f(jpeg);
        if (drawn.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(drawn) != drawn.size()) {
            f.remove();
            out.insert(u"error"_s, error.isEmpty() ? tr("The page couldn't be drawn.") : error);
            return out;
        }
    }
    QFile f(jpeg);
    if (!f.open(QIODevice::ReadOnly) || at < 0 || at > f.size() || !f.seek(at)) {
        out.insert(u"error"_s, tr("The page couldn't be read."));
        return out;
    }
    out.insert(u"size"_s, f.size());
    out.insert(u"data"_s, QString::fromLatin1(f.read(kPagePart).toBase64()));
    return out;
}

// The archived End of Day PDF of that day (the newest copy); empty: none.
QByteArray PosService::archivedEndOfDayPdf(std::int64_t dayId) const
{
    if (s_->archiveDb.isEmpty())
        return {};
    const std::vector<eod::Entry> all = eod::entries(s_->archiveDb);
    for (auto e = all.rbegin(); e != all.rend(); ++e)
        if (e->dayId == dayId && e->kind != u"moved"_s) {
            QFile f(eod::currentPath(all, *e, s_->archiveDir));
            if (f.open(QIODevice::ReadOnly))
                return f.readAll();
        }
    return {};
}

bool PosService::printEodArchive(qint64 seq, int sides)
{
    if (!require(perm::Manager, tr("Printing from the End of Day archive")))
        return false;
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    const std::vector<eod::Entry> all = eod::entries(s_->archiveDb);
    const auto e = std::ranges::find_if(all, [&](const eod::Entry &x) { return x.seq == seq && x.kind != u"moved"_s; });
    if (e == all.end())
        return fail(tr("No such archived day."));
    const QString path = eod::currentPath(all, *e, s_->archiveDir);
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(tr("The PDF can't be read now: %1").arg(f.errorString()));
    const QByteArray pdf = f.readAll();
    const QString title = tr("End of Day %1 (Z #%2)").arg(e->date, qs(zNumber(e->dayId)));
    // A full-page printer when the store has one; else the pages, small, on the receipt printer.
    for (const PrinterConfig &p : s_->settings.printers)
        if (p.effectiveFormat() == "pdf") {
            s_->printer->printPdf(s_->settings, pdf, title, p.id, sides ? sides : 2);   // both sides, as Reports > Print
            emit notice(tr("Printing %1 on %2").arg(title, qs(p.name)));
            return true;
        }
    std::vector<QByteArray> pages;
    const int n = std::max(1, eod::pdfPageCount(pdf));
    QString error;
    for (int i = 1; i <= n; ++i) {
        const QByteArray jpeg = eod::renderPage(path, i, 100, &error);
        if (jpeg.isEmpty())
            return fail(error);
        pages.push_back(jpeg);
    }
    s_->printer->printPictures(s_->settings, pages, title, receiptPrinter());
    emit notice(tr("Printing %1").arg(title));
    return true;
}

} // namespace vt::app
