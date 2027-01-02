// PosService: business day, cash drawer, reports, receipts, split checks.

#include "app/pos_json.hh"
#include "app/i18n.hh"
#include "app/pos_service.hh"
#include "core/legacy_sales.hh"

#include <algorithm>
#include <set>
#include <QDateTime>
#include <QDebug>
#include <QThreadPool>
#include <QPointer>
#include <QLocale>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

namespace {

QString clockText(std::int64_t ms)
{
    return i18n::timeText(QDateTime::fromMSecsSinceEpoch(ms).time());
}

// A report's words in the screen's language: its title, columns, and each
// cell that is a phrase on its own ("Net sales"; amounts and names stay).
QString reportWords(const std::string &text)
{
    return i18n::phrase(i18n::current(), qs(text));
}

QVariantMap toVariant(const Report &r)
{
    QVariantList rows;
    for (const ReportRow &row : r.rows) {
        QStringList cells;
        for (const std::string &c : row.cells)
            cells << reportWords(c);
        QString kind = u"line"_s;
        if (row.kind == ReportRow::Kind::Section) kind = u"section"_s;
        else if (row.kind == ReportRow::Kind::Total) kind = u"total"_s;
        else if (row.kind == ReportRow::Kind::Note) kind = u"note"_s;
        rows.append(QVariantMap{{u"kind"_s, kind}, {u"cells"_s, cells}});
    }
    QStringList columns;
    for (const std::string &c : r.columns)
        columns << reportWords(c);
    return {{u"id"_s, qs(r.id)}, {u"title"_s, reportWords(r.title)}, {u"subtitle"_s, reportWords(r.subtitle)},
            {u"columns"_s, columns}, {u"rows"_s, rows}};
}

const QStringList kReportIds = {u"sales"_s, u"items"_s, u"categories"_s, u"hourly"_s, u"servers"_s, u"tips"_s,
                                u"labor"_s, u"drawer"_s, u"expenses"_s, u"purchases"_s, u"audit"_s, u"accounts"_s, u"gc_activated"_s, u"gc_balances"_s, u"gc_inactive"_s, u"gc_tx"_s, u"kitchen"_s, u"foodcost"_s, u"engineering"_s, u"turns"_s,
                                u"exceptions"_s, u"deposit"_s, u"customers"_s,
                                u"royalty"_s, u"accounting"_s, u"checklists"_s, u"drivers"_s, u"changes"_s, u"stock"_s, u"employee_items"_s, u"timeclock"_s, u"costdiffs"_s, u"barvariance"_s, u"kegs"_s,
                                u"buydowns"_s, u"transfers"_s, u"retailpurchases"_s, u"retailcostdiffs"_s, u"gp"_s};

// "buydowns|sonoma": the Buydowns report, only that buydown (its id, ID number or part of its name).
bool isBuydowns(const QString &id) { return id == u"buydowns" || id.startsWith(u"buydowns|"); }
// "employee_items|cohiba": the Sales by Employee and Item report, only items matching "cohiba".
bool isEmployeeItems(const QString &id) { return id == u"employee_items" || id.startsWith(u"employee_items|"); }
std::string reportFilter(const QString &id) { return id.section(u'|', 1).trimmed().toStdString(); }
// "timeclock|78": the Time Clock report, only employee 78's punches.
bool isTimeClock(const QString &id) { return id == u"timeclock" || id.startsWith(u"timeclock|"); }
std::int64_t startOfDay(QDate d) { return QDateTime(d, QTime(0, 0)).toMSecsSinceEpoch(); }

} // namespace

void PosShared::startDay()
{
    day = BusinessDay{++lastDayId, now(), 0};
    if (sink)
        sink->saveDay(day, {});
}

QString PosService::dayLabel(const BusinessDay &day) const
{
    const QDateTime opened = QDateTime::fromMSecsSinceEpoch(day.openedAt);
    return i18n::locale().toString(opened.date(), QLocale::ShortFormat) + u"  "_s + clockText(day.openedAt);
}

// When the business began today, for its date (the cover sheet, the archive, the list of days): the first drawer
// opened, or the first clock-in that same date. The day itself may have started the evening before (last night's
// End of Day) and stay there when something was already on it (startDay below): BHDAN's Wednesday 12/23/2026
// printed as Tuesday.
std::int64_t PosService::dayBegan() const
{
    const std::int64_t since = s_->day.openedAt;
    std::int64_t first = 0;
    for (const DrawerSession &d : s_->drawers)
        if (d.openedAt >= since && (first == 0 || d.openedAt < first))
            first = d.openedAt;
    const auto dateOf = [](std::int64_t ms) { return QDateTime::fromMSecsSinceEpoch(ms).date(); };
    if (since <= 0 || first == 0 || dateOf(first) == dateOf(since))
        return since;
    for (const TimePunch &t : s_->punches)
        if (t.clockIn >= since && t.clockIn < first && dateOf(t.clockIn) == dateOf(first))
            first = t.clockIn;
    return first;
}

Money PosService::refundedSalesToday() const
{
    Money back;
    for (const Refund &r : s_->refundsToday)
        back += r.sales;
    return back;
}

ReportContext PosService::reportContext(const QString &period) const
{
    // The pay week started on the last weekStartsOn day (0 Sunday) at midnight.
    const QDate today = QDateTime::fromMSecsSinceEpoch(now()).date();
    const int back = (today.dayOfWeek() % 7 - s_->settings.weekStartsOn + 7) % 7;
    const std::int64_t weekStart = QDateTime(today.addDays(-back), QTime(0, 0)).toMSecsSinceEpoch();
    return ReportContext{s_->settings, ss(period), [](std::int64_t ms) { return ss(clockText(ms)); }, now(),
                         [](std::int64_t ms) { return QDateTime::fromMSecsSinceEpoch(ms).time().hour(); },
                         [](std::int64_t ms) { return int(QDateTime::fromMSecsSinceEpoch(ms).date().toJulianDay()); },
                         weekStart,
                         [](std::int64_t ms) {
                             return ss(i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(ms).date(), u"MMM d"_s));
                         }};
}

// --- receipts ------------------------------------------------------------------------

bool PosService::printReceipt()
{
    const Check *c = currentCheck();
    if (!c) {
        for (const Check &closed : s_->closedToday) {
            if (closed.id == lastClosedId_)
                c = &closed;
        }
    }
    if (!c)
        return fail(tr("No check to print."));
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    if (askReceiptPrinter()) {   // a handheld: where?
        offerReceipt(*c, true);
        return true;
    }
    s_->printer->printReceipt(s_->settings, *c, receiptPrinter());
    notePrinted(c->id);
    emit notice(tr("Printing receipt for %1").arg(qs(c->label)));
    return true;
}

void PosService::notePrinted(std::int64_t checkId)
{
    const auto it = s_->open.find(checkId);
    if (it == s_->open.end())
        return;
    Check &c = it->second;
    if (std::ranges::any_of(c.events, [](const CheckEvent &e) { return e.kind == "printed"; }))
        return;
    noteEvent(c, tr("Check printed for the guests"), "printed");
    saveAnyCheck(c);
    emit s_->dayChanged();
}

bool PosService::noSale()
{
    if (!require(perm::Settle, tr("Opening the drawer")))
        return false;
    if (!terminalHasDrawer())
        return fail(tr("%1 has no cash drawer.").arg(terminal_));
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    // Why the drawer opens (Store Settings > Voids, comps and No Sale): asked with buttons first.
    if (!haveReason("noSale", tr("Open the drawer with no sale")))
        return false;
    const std::string why = takeReason();
    CashMovement m;
    m.kind = CashMovement::Kind::NoSale;
    m.reason = why;
    m.by = user() ? user()->name : std::string();
    m.at = now();
    // Numbered for the day across all drawers: No Sale #1, #2...
    int number = 1;
    for (const DrawerSession &ds : s_->drawers)
        number += static_cast<int>(std::ranges::count_if(
            ds.movements, [](const CashMovement &x) { return x.kind == CashMovement::Kind::NoSale; }));
    DrawerSession *d = myDrawer();
    // The slip ("****No Sale****", no logo) and the drawer kick: only on this terminal's own
    // printer, when its drawer is wired there. Otherwise still recorded, and the screen says so.
    const QString shut = drawerProblem();
    s_->printer->printNoSale(s_->settings, m, number, d ? d->name : std::string(), receiptPrinter());
    if (!shut.isEmpty())
        noteDrawerMiss(shut);
    // Kept with the drawer: who opened it with nothing sold, and why (exceptions report).
    if (d) {
        m.id = d->nextMovementId++;
        d->movements.push_back(m);
        if (s_->sink)
            s_->sink->saveDrawer(*d);
        emit s_->drawerChanged();
    }
    emit s_->dayChanged();   // the managers' alerts look again
    emit notice(shut.isEmpty() ? tr("Drawer opened (No Sale #%1)").arg(number)
                              : tr("No Sale #%1 recorded, but the drawer did not open: %2").arg(number).arg(shut));
    return true;
}

// --- split check ---------------------------------------------------------------------

void PosService::setCheckFilter(const QString &label)
{
    if (label == checkFilter_)
        return;
    checkFilter_ = label;
    emit openChecksChanged();   // this terminal only
}

Check &PosService::splitOff(qint64 fromId)
{
    const Check &from = s_->open.at(fromId);
    Check n;
    n.id = ++s_->lastCheckId;
    n.type = from.type;
    n.label = from.label;
    n.guests = 1;
    n.serverId = from.serverId;
    n.serverName = from.serverName;
    n.openedAt = now();
    n.openedOn = terminalHere();   // split off here (its lines keep where they were rung)
    n.training = from.training;
    const auto id = n.id;
    return s_->open.emplace(id, std::move(n)).first->second;
}

bool PosService::splitLine(qint64 targetCheckId, bool all)
{
    if (!require(perm::Order, tr("Splitting checks")))
        return false;
    Check *c = current();
    if (!c)
        return fail(tr("No check is open."));
    if (!c->line(selectedLine_))
        return fail(tr("Touch an item on the check first."));
    if (!c->payments.empty())
        return fail(tr("Remove payments before splitting this check."));

    Check *target = nullptr;
    if (targetCheckId != 0) {
        auto it = s_->open.find(targetCheckId);
        if (it == s_->open.end() || it->second.label != c->label)
            return fail(tr("That check is not at this table."));
        if (!it->second.payments.empty())
            return fail(tr("Remove payments on check #%1 first.").arg(targetCheckId));
        if (const QString holder = lockHolder(targetCheckId); !holder.isEmpty())
            return fail(tr("Check #%1 is open on %2.").arg(targetCheckId).arg(holder));
        target = &it->second;
    } else {
        target = &splitOff(c->id);
        c = current();   // map insert keeps references, but be explicit
    }

    // One at a time (2 × Cheeseburger: one moves, one stays), or the line.
    std::optional<OrderLine> line = all ? c->takeLine(selectedLine_) : c->takeOne(selectedLine_);
    const int moved = line->quantity;
    const QString name = qs(line->displayName());
    target->adoptLine(std::move(*line));
    // What's left of it stays chosen, so another touch moves the next one.
    if (!c->line(selectedLine_))
        selectedLine_ = 0;
    if (s_->sink) {
        s_->sink->saveCheck(*target);
        s_->sink->saveCheck(*c);
    }
    emit notice(moved > 1 ? tr("Moved %1 × %2 to check #%3").arg(moved).arg(name).arg(target->id)
                          : tr("Moved %1 to check #%2").arg(name).arg(target->id));
    emit checkChanged();
    emit s_->checksChanged();
    return true;
}

bool PosService::shareLine(int parts)
{
    if (!require(perm::Order, tr("Splitting checks")))
        return false;
    Check *c = current();
    OrderLine *l = c ? c->line(selectedLine_) : nullptr;
    if (!l)
        return fail(tr("Touch an item on the check first."));
    if (!c->payments.empty())
        return fail(tr("Remove payments before splitting this check."));
    if (l->isComment() || l->voided)
        return fail(tr("%1 can't be shared.").arg(qs(l->displayName())));
    if (l->isShare())
        return fail(tr("%1 is already shared: Put Back Together first.").arg(qs(l->displayName())));
    parts = std::clamp(parts, 2, 20);
    // 2 × Wine: one of them is shared, the other stays as it is.
    if (l->quantity > 1) {
        OrderLine one = *c->takeOne(l->id);
        selectedLine_ = c->adoptLine(std::move(one)).id;
    }
    const QString name = qs(c->line(selectedLine_)->displayName());
    const std::vector<std::int64_t> ids = c->shareLine(selectedLine_, parts, c->id * 1000000 + selectedLine_);
    if (ids.empty())
        return fail(tr("%1 can't be shared.").arg(name));
    noteEvent(*c, tr("%1 shared %2 ways").arg(name).arg(parts), "split");
    selectedLine_ = ids[1];   // the next one to move
    changed(*c);
    emit notice(tr("%1 is in %2 pieces: move each to its check.").arg(name).arg(parts));
    return true;
}

bool PosService::splitEvenly(int ways)
{
    if (!require(perm::Order, tr("Splitting checks")))
        return false;
    Check *c = current();
    if (!c)
        return fail(tr("No check is open."));
    if (!c->payments.empty())
        return fail(tr("Remove payments before splitting this check."));
    ways = std::clamp(ways, 2, 20);
    std::vector<std::int64_t> ids;
    for (const OrderLine &l : c->lines) {
        if (l.isShare())
            return fail(tr("%1 is already shared: Put Back Together first.").arg(qs(l.displayName())));
        if (!l.voided && !l.isComment())
            ids.push_back(l.id);
    }
    if (ids.empty())
        return fail(tr("Nothing on this check to split."));

    const std::int64_t here = c->id;
    std::vector<std::int64_t> checks{here};
    for (int i = 1; i < ways; ++i)
        checks.push_back(splitOff(here).id);
    c = &s_->open.at(here);
    // Every item split even: whole ones while they go around, the rest in
    // pieces, one on each check. Which check gets the first piece (and a
    // leftover cent) turns, so the cents spread out.
    int turn = 0;
    for (const std::int64_t id : ids) {
        // 4 × Tacos 3 ways: a whole one on each check, the last one shared.
        const int quantity = c->line(id)->quantity;
        const int each = quantity / ways;
        for (int k = 0; k < ways && each > 0; ++k) {
            const qint64 to = checks[k];
            if (to == here)
                continue;
            OrderLine whole = *c->line(id);
            whole.quantity = each;
            c->line(id)->quantity -= each;
            s_->open.at(to).adoptLine(std::move(whole));
        }
        std::vector<std::int64_t> ones;
        if (quantity % ways) {
            // What's left: one at a time, each in pieces.
            OrderLine *l = c->line(id);
            const int rest = quantity % ways;
            if (each > 0) {
                l->quantity = each;
                for (int k = 0; k < rest; ++k) {
                    OrderLine one = *l;
                    one.quantity = 1;
                    ones.push_back(c->adoptLine(std::move(one)).id);
                }
            } else {
                ones.push_back(id);
                for (int k = 1; k < rest; ++k)
                    ones.push_back(c->adoptLine(*c->takeOne(id)).id);
            }
        }
        for (const std::int64_t one : ones) {
            const std::vector<std::int64_t> pieces = c->shareLine(one, ways, here * 1000000 + one);
            for (int k = 0; k < ways; ++k) {
                const qint64 to = checks[(k + turn) % ways];
                if (to == here)
                    continue;
                if (std::optional<OrderLine> p = c->takeLine(pieces[k]))
                    s_->open.at(to).adoptLine(std::move(*p));
            }
            ++turn;
        }
    }
    // Courses, seats... stay as they were; the guests spread out.
    const int guests = c->guests;
    for (std::size_t i = 0; i < checks.size(); ++i) {
        Check &k = s_->open.at(checks[i]);
        k.guests = std::max(1, guests / ways + (int(i) < guests % ways ? 1 : 0));
        noteEvent(k, i == 0 ? tr("Split evenly %1 ways").arg(ways) : tr("1 of %1 from check #%2").arg(ways).arg(here), "split");
        if (s_->sink)
            s_->sink->saveCheck(k);
    }
    selectedLine_ = 0;
    emit notice(tr("%1: split evenly into %2 checks").arg(qs(c->label)).arg(ways));
    emit checkChanged();
    emit s_->checksChanged();
    return true;
}

bool PosService::unshareLine()
{
    if (!require(perm::Order, tr("Splitting checks")))
        return false;
    Check *c = current();
    const OrderLine *l = c ? c->line(selectedLine_) : nullptr;
    if (!l || !l->isShare())
        return fail(tr("Touch a shared item first."));
    const std::int64_t group = l->shareGroup;
    // Every piece must be at this table, on a check nobody is paying.
    std::vector<qint64> holding;
    int found = 0;
    for (auto &[id, k] : s_->open) {
        if (std::ranges::none_of(k.lines, [&](const OrderLine &x) { return x.isShare() && x.shareGroup == group; }))
            continue;
        if (k.label != c->label)
            return fail(tr("A piece of it is on check #%1, at %2.").arg(id).arg(qs(k.label)));
        if (!k.payments.empty())
            return fail(tr("Remove payments on check #%1 first.").arg(id));
        if (id != c->id)
            if (const QString holder = lockHolder(id); !holder.isEmpty())
                return fail(tr("Check #%1 is open on %2.").arg(id).arg(holder));
        holding.push_back(id);
        for (const OrderLine &x : k.lines)
            if (x.isShare() && x.shareGroup == group) {
                if (x.voided)
                    return fail(tr("A piece of it was voided."));
                ++found;
            }
    }
    // A piece already paid for (its check closed): the rest stay pieces.
    if (found < l->shareOf)
        return fail(tr("A piece of it was already paid for."));
    std::optional<OrderLine> whole;
    for (const qint64 id : holding) {
        Check &k = s_->open.at(id);
        std::vector<std::int64_t> ids;
        for (const OrderLine &x : k.lines)
            if (x.isShare() && x.shareGroup == group)
                ids.push_back(x.id);
        for (const std::int64_t x : ids) {
            OrderLine p = *k.takeLine(x);
            if (!whole || p.share == 1)
                whole = std::move(p);
        }
        if (id != c->id && s_->sink)
            s_->sink->saveCheck(k);
    }
    c = &s_->open.at(c->id);
    whole->share = 0;
    whole->shareOf = 0;
    whole->shareGroup = 0;
    const QString name = qs(whole->displayName());
    selectedLine_ = c->adoptLine(std::move(*whole)).id;
    emit notice(tr("%1 is back together").arg(name));
    changed(*c);
    emit s_->checksChanged();
    return true;
}

bool PosService::splitBySeat()
{
    if (!require(perm::Order, tr("Splitting checks")))
        return false;
    Check *c = current();
    if (!c || c->type != CheckType::DineIn)
        return fail(tr("Open a table's check first."));
    if (!c->payments.empty())
        return fail(tr("Remove payments before splitting this check."));
    std::set<int> seats;
    bool unseated = false;
    for (const OrderLine &l : c->lines) {
        if (l.seat > 0)
            seats.insert(l.seat);
        else
            unseated = true;
    }
    if (seats.empty() || (seats.size() == 1 && !unseated))
        return fail(tr("Give the items seats first (Seat − / +), then split by seat."));
    // Items with no seat stay here; else the first seat does.
    const int stays = unseated ? 0 : *seats.begin();
    const std::int64_t here = c->id;
    int made = 0;
    for (const int seat : seats) {
        if (seat == stays)
            continue;
        Check n;
        n.id = ++s_->lastCheckId;
        n.type = c->type;
        n.label = c->label;
        n.guests = 1;
        n.serverId = c->serverId;
        n.serverName = c->serverName;
        n.openedAt = now();
        n.openedOn = terminalHere();
        n.training = c->training;
        const auto id = n.id;
        s_->open.emplace(id, std::move(n));
        c = &s_->open.at(here);
        Check &target = s_->open.at(id);
        std::vector<std::int64_t> ids;
        for (const OrderLine &l : c->lines)
            if (l.seat == seat)
                ids.push_back(l.id);
        for (const std::int64_t lineId : ids)
            if (std::optional<OrderLine> line = c->takeLine(lineId))
                target.adoptLine(std::move(*line));
        noteEvent(target, tr("Seat %1 from check #%2").arg(seat).arg(here), "split");
        if (s_->sink)
            s_->sink->saveCheck(target);
        ++made;
    }
    selectedLine_ = 0;
    noteEvent(*c, tr("Split by seat into %1 more checks").arg(made), "split");
    if (s_->sink)
        s_->sink->saveCheck(*c);
    emit notice(tr("%1: one check per seat (%2 checks)").arg(qs(c->label)).arg(made + 1));
    emit checkChanged();
    emit s_->checksChanged();
    return true;
}

bool PosService::testPrinter(const QString &printerId, bool kickDrawer)
{
    if (!require(perm::Manager, tr("Testing printers")))
        return false;
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    const auto it = std::ranges::find_if(s_->settings.printers, [&](const PrinterConfig &p) { return qs(p.id) == printerId; });
    if (it == s_->settings.printers.end())
        return fail(tr("Save the printer first."));
    if (it->type == "none")
        return fail(tr("%1 is off (Connection: Off).").arg(qs(it->name)));
    if (!s_->printer->printTestPage(s_->settings, it->id, kickDrawer))
        return fail(tr("Save the printer first."));
    emit notice(kickDrawer && it->drawerKick ? tr("Test page sent to %1, and its drawer opened").arg(qs(it->name))
                                             : tr("Test page sent to %1").arg(qs(it->name)));
    return true;
}

bool PosService::printerHasDrawer(const QString &printerId)
{
    if (!require(perm::Manager, tr("Changing settings")))
        return false;
    const auto it = std::ranges::find_if(s_->settings.printers, [&](const PrinterConfig &p) { return qs(p.id) == printerId; });
    if (it == s_->settings.printers.end())
        return fail(tr("That printer is gone."));
    if (!it->drawerKick) {
        it->drawerKick = true;
        settingsChanged();
        logChange(tr("Printers"), qs(it->name), tr("Cash drawer is connected to this printer"), tr("no"), tr("yes"));
    }
    // The screens whose drawer didn't open on it: fixed now.
    std::erase_if(s_->drawerMisses, [&](const auto &m) { return drawerProblemFor(m.first).isEmpty(); });
    ++s_->adminRevision;
    emit s_->adminChanged();
    emit s_->networkChanged();
    emit notice(tr("%1: cash drawer on. Cash sales and No Sale open it.").arg(qs(it->name)));
    return true;
}

bool PosService::printTableChecks()
{
    const QVariantList checks = tableChecks();
    if (checks.isEmpty())
        return fail(tr("Open a table's check first."));
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    for (const QVariant &v : checks)
        if (const auto it = s_->open.find(v.toMap().value(u"id"_s).toLongLong()); it != s_->open.end())
            s_->printer->printReceipt(s_->settings, it->second, receiptPrinter());
    for (const QVariant &v : checks)
        notePrinted(v.toMap().value(u"id"_s).toLongLong());
    emit notice(tr("Printing %n receipt(s)", nullptr, int(checks.size())));
    return true;
}

bool PosService::combineTableChecks()
{
    const Check *c = currentCheck();
    if (!c || c->type != CheckType::DineIn)
        return fail(tr("Open a table's check first."));
    const std::int64_t here = c->id;
    // Check first, so it's all or nothing.
    for (const QVariant &v : tableChecks()) {
        const std::int64_t id = v.toMap().value(u"id"_s).toLongLong();
        if (id == here)
            continue;
        if (const QString holder = lockHolder(id); !holder.isEmpty())
            return fail(tr("Check #%1 is open on %2.").arg(id).arg(holder));
    }
    int merged = 0;
    for (const QVariant &v : tableChecks())
        if (const std::int64_t id = v.toMap().value(u"id"_s).toLongLong(); id != here) {
            if (!mergeCheck(id))
                return false;
            ++merged;
        }
    if (merged == 0)
        return fail(tr("This is the table's only check."));
    emit notice(tr("%1: one check again").arg(qs(currentCheck()->label)));
    return true;
}

// --- drawers (one per terminal) or server banks (one per person) ----------------------

namespace {
// Drawers from before per-terminal drawers have no terminal: any terminal may
// use them. Server banks are never a terminal's drawer.
bool belongsTo(const DrawerSession &d, const std::string &terminal)
{
    return d.employeeId.empty() && (d.terminal.empty() || d.terminal == terminal);
}
} // namespace

DrawerSession *PosShared::openBankFor(const std::string &employeeId)
{
    for (DrawerSession &d : drawers) {
        if (d.open() && !employeeId.empty() && d.employeeId == employeeId)
            return &d;
    }
    return nullptr;
}

const DrawerSession *PosShared::latestBankFor(const std::string &employeeId) const
{
    const DrawerSession *latest = nullptr;
    for (const DrawerSession &d : drawers) {
        if (!employeeId.empty() && d.employeeId == employeeId && (!latest || d.id > latest->id))
            latest = &d;
    }
    return latest;
}

QString PosService::noDrawerMessage() const
{
    return terminalHasDrawer()
               ? tr("Open this terminal's cash drawer first (Drawer…).")
               : tr("%1 has no cash drawer. Take cash on a terminal with one, or use your own bank.").arg(terminal_);
}

QString PosService::noDrawerRefundMessage() const
{
    return tr("No cash drawer here: touch SUSPEND and finish the refund at the register.");
}

QString PosService::drawerProblemFor(const std::string &terminal) const
{
    // The terminal's own printer only: another printer's drawer is never opened instead.
    const std::string id = s_->settings.receiptPrinterFor(terminal);
    const PrinterConfig *p = s_->settings.printer(id);
    if (!p)
        return tr("No cash drawer for %1: its printer \"%2\" isn't set up (Manager → Terminals) — the drawer was not opened.")
            .arg(qs(terminal), qs(id));
    if (!p->drawerKick)
        return tr("No cash drawer on %1 (Printers > Cash drawer is Off) — the drawer was not opened.").arg(qs(p->name));
    return {};
}

void PosService::noteDrawerMiss(const QString &why)
{
    const std::string terminal = terminal_.toStdString();
    s_->drawerMisses[terminal] = ss(why);
    s_->noteProblem("drawer", terminal, ss(why));   // Store Check's problems (it emits networkChanged)
    emit s_->networkChanged();                       // this screen's printer alert
}

// Open Drawer on the count screens (owner 2026-12-04): the drawer pops so the till can be counted; no
// slip. At closing it's kept with the drawer as a No Sale "Opened to count" (exceptions report).
bool PosService::openDrawerToCount()
{
    if (!require(perm::Settle, tr("Opening the drawer")))
        return false;
    if (!terminalHasDrawer())
        return fail(tr("%1 has no cash drawer.").arg(terminal_));
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    if (!openCashDrawer())
        return false;
    if (DrawerSession *d = myDrawer()) {
        CashMovement m;
        m.kind = CashMovement::Kind::NoSale;
        m.reason = tr("Opened to count").toStdString();
        m.by = user() ? user()->name : std::string();
        m.at = now();
        m.id = d->nextMovementId++;
        d->movements.push_back(m);
        if (s_->sink)
            s_->sink->saveDrawer(*d);
        emit s_->drawerChanged();
    }
    emit notice(tr("Drawer opened."));
    return true;
}

bool PosService::openCashDrawer()
{
    if (!s_->printer)
        return false;
    const QString why = drawerProblem();
    if (!why.isEmpty()) {
        noteDrawerMiss(why);
        emit notice(why);
        return false;
    }
    s_->printer->openDrawer(s_->settings, receiptPrinter());
    if (s_->drawerMisses.erase(terminal_.toStdString()))
        emit s_->networkChanged();
    return true;
}

QString PosService::unlistedScreensText() const
{
    QStringList names;
    const auto see = [&](const QString &name) {
        if (!name.isEmpty() && !names.contains(name) && !s_->settings.listsTerminal(ss(name)))
            names << name;
    };
    see(terminal_);
    if (s_->network)
        for (const QVariant &v : s_->network().value(u"terminals"_s).toList())
            see(v.toMap().value(u"name"_s).toString());
    if (names.isEmpty())
        return {};
    if (const PrinterConfig *r = s_->settings.printer("receipt"))
        return tr("Not listed in Terminals: %1. They print receipts on %2 (%3).")
            .arg(names.join(u", "_s), qs(r->name), r->drawerKick ? tr("has cash drawer") : tr("no cash drawer"));
    return tr("Not listed in Terminals: %1. There's no Receipt printer, so they print no receipts and open no drawer.")
        .arg(names.join(u", "_s));
}

bool PosService::mustCloseChecksToCheckOut() const
{
    if (const Employee *e = user(); e && !e->checkout.empty())
        return e->checkout == "closeChecks";
    return s_->settings.checkoutNeedsClosedChecks;
}

bool PosService::serverBank() const
{
    if (const Employee *e = user(); e && !e->cashMode.empty())
        return e->cashMode == "serverBank";
    if (const Employee *e = user(); e && e->role == "driver")
        return true;   // drivers carry their own bank (the cash they collect, change, tips)
    return s_->settings.cashMode == CashMode::ServerBank;
}

DrawerSession *PosService::myDrawer()
{
    if (serverBank())
        return user() ? s_->openBankFor(user()->id) : nullptr;
    return s_->openDrawerFor(terminal_.toStdString());
}

const DrawerSession *PosService::latestMyDrawer() const
{
    if (serverBank())
        return user() ? s_->latestBankFor(user()->id) : nullptr;
    return s_->latestDrawerFor(terminal_.toStdString());
}

DrawerSession *PosService::ensureMyBank(Money start)
{
    if (DrawerSession *mine = myDrawer())
        return mine;
    const Employee *e = user();
    if (!e)
        return nullptr;
    DrawerSession d;
    d.id = ++s_->lastDrawerId;
    d.name = ss(tr("%1's bank").arg(qs(e->name)));
    d.employeeId = e->id;
    d.openedAt = now();
    d.openedBy = e->name;
    d.startingCash = start;
    s_->drawers.push_back(d);
    if (s_->sink)
        s_->sink->saveDrawer(d);
    return &s_->drawers.back();
}

Money PosService::expectedNow(const DrawerSession &d) const
{
    return d.open() ? expectedCash(d, s_->closedToday, s_->settings.tax) : d.expected;
}

DrawerSession *PosShared::openDrawerFor(const std::string &terminal)
{
    for (DrawerSession &d : drawers) {
        if (d.open() && belongsTo(d, terminal))
            return &d;
    }
    return nullptr;
}

const DrawerSession *PosShared::latestDrawerFor(const std::string &terminal) const
{
    const DrawerSession *latest = nullptr;
    for (const DrawerSession &d : drawers) {
        if (belongsTo(d, terminal) && (!latest || d.id > latest->id))
            latest = &d;
    }
    return latest;
}

bool PosService::openDrawerSession()
{
    if (!require(perm::Settle, serverBank() ? tr("Starting a bank") : tr("Opening a drawer")))
        return false;
    if (serverBank()) {
        if (myDrawer())
            return fail(tr("Your bank is already open."));
        const DrawerSession *d = ensureMyBank(Money::fromCents(entry_.toLongLong()));
        entry_.clear();
        emit entryChanged();
        emit notice(tr("%1 started with %2").arg(qs(d->name), format(d->startingCash)));
        emit s_->drawerChanged();
        emit s_->dayChanged();
        return true;
    }
    if (!terminalHasDrawer())
        return fail(tr("%1 has no cash drawer.").arg(terminal_));
    const std::string terminal = terminal_.toStdString();
    if (const DrawerSession *open = s_->openDrawerFor(terminal))
        return fail(tr("%1 is already open.").arg(qs(open->name)));
    // A store that banks its drawer counts it, bill by bill, however it's started (owner 2026-12-24: on 12-23
    // Start Drawer opened BHDAN's at $0.00, and the $100 till then counted as $100 over and into the deposit).
    if (s_->settings.bankBeforeSales && !trainingOn_ && !selfOrder_) {
        clearEntry();
        skippedOpening_.clear();
        startAsked_ = true;
        emit s_->drawerChanged();   // Open the store's count comes up
        return true;
    }
    const DrawerSession &d = startTerminalDrawer(Money::fromCents(entry_.toLongLong()), {});
    entry_.clear();
    emit entryChanged();
    emit notice(tr("%1 opened with %2").arg(qs(d.name), format(d.startingCash)));
    return true;
}

DrawerSession &PosService::startTerminalDrawer(Money till, Money change, const std::string &terminal, bool kick)
{
    DrawerSession d;
    d.id = ++s_->lastDrawerId;
    d.terminal = terminal.empty() ? terminal_.toStdString() : terminal;
    d.name = ss(tr("%1 drawer").arg(qs(d.terminal)));
    d.openedAt = now();
    d.openedBy = user() ? user()->name : std::string();
    d.startingCash = till;
    d.changeFund = change;
    // Open: what the last count left here has been used.
    if (std::erase_if(s_->settings.leftTills, [&](const PosSettings::LeftTill &t) { return t.terminal == d.terminal; }) > 0)
        s_->saveSettings();
    s_->drawers.push_back(d);
    DrawerSession &added = s_->drawers.back();
    if (s_->sink)
        s_->sink->saveDrawer(added);
    if (s_->printer && kick)
        openCashDrawer();
    emit s_->drawerChanged();
    emit s_->dayChanged();
    return added;
}

// --- Open the store (PosSettings::bankBeforeSales, owner 2026-11-28) -------------------

// Before the first sale: the drawer (Bank the drawer before the first sale), then each humidor's morning
// Humidity and TDS (owner 2026-12-21: required, on every screen; they print on the End of Day cover sheet).
QVariantMap PosService::openingInfo() const
{
    QVariantMap out = openingBankInfo();
    if (!out.value(u"ask"_s).toString().isEmpty() || !user() || trainingOn_ || selfOrder_)
        return out;
    if (out.contains(u"notStarted"_s))   // the humidors' readings come with the count, not before office work
        return out;
    const QStringList humidors = humidorsToRead();
    if (humidors.isEmpty())
        return out;
    out[u"ask"_s] = u"humidor"_s;
    out[u"humidors"_s] = humidors;
    out[u"who"_s] = userName();
    return out;
}

QVariantMap PosService::openingBankInfo() const
{
    const auto amount = [&](std::int64_t cents) {
        return cents % 100 ? QString::number(double(cents) / 100.0, 'f', 2) : QString::number(cents / 100);
    };
    QVariantMap out{{u"ask"_s, QString()}};
    if (!s_->settings.bankBeforeSales || !user() || trainingOn_ || selfOrder_ || serverBank())
        return out;
    // Not now (a manager, for price book or office work before opening): not asked, but every page says the day
    // isn't started until the drawer is counted (owner 2026-12-24).
    const bool skipped = !skippedOpening_.empty() && skippedOpening_ == user()->id;
    const bool anyRegisterOpen = std::ranges::any_of(s_->drawers, [](const DrawerSession &d) {
        return d.open() && d.employeeId.empty();
    });
    if (terminalHasDrawer()) {
        if (s_->openDrawerFor(terminal_.toStdString()))
            return out;
        // Counted at close today (drawers are kept for the day): the day is closing, not opening (owner
        // 2026-12-02: after Close drawer it asked to open the store again). Close Day starts a new day
        // with no drawers, so the next morning asks as usual; Start Drawer on the drawer page still works.
        if (const DrawerSession *last = s_->latestDrawerFor(terminal_.toStdString()); last && !last->open() && !startAsked_)
            return out;
        if (skipped) {
            out[u"notStarted"_s] = u"bank"_s;
            return out;
        }
        // Filled in from Store Settings; with none set, the last till this terminal started with.
        std::int64_t till = s_->settings.openingTillCents;
        if (till == 0)
            if (const DrawerSession *last = latestMyDrawer())
                till = last->startingCash.cents();
        out[u"ask"_s] = u"bank"_s;
        out[u"name"_s] = tr("%1 drawer").arg(terminal_);
        out[u"till"_s] = amount(till);
        out[u"change"_s] = amount(s_->settings.openingChangeCents);
        out[u"tillCents"_s] = qint64(till);
        out[u"changeCents"_s] = qint64(s_->settings.openingChangeCents);
        QVariantList pieces;
        for (std::int64_t cents : s_->settings.cashDenominations)
            pieces.append(QVariantMap{{u"cents"_s, qint64(cents)}, {u"text"_s, format(Money::fromCents(cents))}});
        out[u"denominations"_s] = pieces;
        // The last count here (last night's), to fill it in with: checked against the drawer, a line fixed if it's
        // off (owner 2026-12-24). Left out when it can't be shown whole in today's bills and coins.
        for (const PosSettings::LeftTill &t : s_->settings.leftTills) {
            if (t.terminal != terminal_.toStdString())
                continue;
            const auto worth = [&](const Pieces &p, QVariantList &counts) {
                std::int64_t sum = 0, all = 0;
                for (std::int64_t cents : s_->settings.cashDenominations) {
                    int n = 0;
                    for (const auto &[c, k] : p)
                        n += c == cents ? k : 0;
                    counts.append(n);
                    sum += cents * n;
                }
                for (const auto &[c, k] : p)
                    all += c * k;
                return sum == all;
            };
            QVariantList till, change;
            if (!worth(t.till, till) || !worth(t.change, change))
                break;
            const QDateTime at = QDateTime::fromMSecsSinceEpoch(t.at);
            out[u"last"_s] = QVariantMap{{u"by"_s, qs(t.by)}, {u"at"_s, qint64(t.at)},
                                         {u"when"_s, i18n::locale().toString(at.date(), u"ddd M/d"_s) + u' ' + clockText(t.at)},
                                         {u"till"_s, till}, {u"change"_s, change}, {u"otherCents"_s, qint64(t.other.cents())}};
            break;
        }
    } else {
        // A tablet or another screen without a drawer: it waits for a register (one with a drawer).
        bool registers = false;
        for (const TerminalConfig &t : s_->settings.terminals)
            registers = registers || s_->settings.hasDrawer(t.name);
        if (!registers || anyRegisterOpen)
            return out;
        if (skipped) {
            out[u"notStarted"_s] = u"wait"_s;
            return out;
        }
        out[u"ask"_s] = u"wait"_s;
    }
    out[u"manager"_s] = can(QString::fromLatin1(perm::Manager));
    out[u"who"_s] = userName();
    return out;
}

bool PosService::startDay(const QVariantList &till, const QVariantList &change, qint64 otherCents, bool filledIn)
{
    if (otherCents < 0 || otherCents > 10'000'000)
        return fail(tr("That count doesn't look right."));
    if (!require(perm::Settle, tr("Opening the store")))
        return false;
    if (serverBank())
        return fail(tr("Your bank starts with your first cash sale."));
    if (!terminalHasDrawer())
        return fail(tr("%1 has no cash drawer: the register's drawer is started at the register.").arg(terminal_));
    if (const DrawerSession *open = s_->openDrawerFor(terminal_.toStdString()))
        return fail(tr("%1 is already open.").arg(qs(open->name)));
    // Counted bill by bill (owner 2026-11-29): what's in each store's drawers, to know what change to send.
    const auto t = piecesOf(till);
    const auto c = piecesOf(change);
    if (!t || !c)
        return fail(tr("That count doesn't look right."));
    std::optional<PosSettings::LeftTill> last;   // (opening the drawer lets go of it)
    if (const auto it = std::ranges::find(s_->settings.leftTills, terminal_.toStdString(), &PosSettings::LeftTill::terminal);
        it != s_->settings.leftTills.end())
        last = *it;
    DrawerSession &d = startTerminalDrawer(Money::fromCents(t->second + otherCents), Money::fromCents(c->second));
    if (last) {
        const auto sum = [](const Pieces &p) {
            std::int64_t cents = 0;
            for (const auto &[worth, n] : p)
                cents += worth * n;
            return Money::fromCents(cents);
        };
        const bool same = t->first == last->till && c->first == last->change && otherCents == last->other.cents();
        d.openHow = !filledIn ? "counted" : same ? "accepted" : "changed";
        d.leftBy = last->by;
        d.leftTill = sum(last->till) + last->other;
        d.leftChange = sum(last->change);
    }
    d.tillOther = Money::fromCents(otherCents);
    d.tillPieces = t->first;
    d.changePieces = c->first;
    if (s_->sink)
        s_->sink->saveDrawer(d);
    // The business day starts when the store opens, not when last night's End of Day made it (owner
    // 2026-12-15: "Business day should be opened around 8AM ... We are not a 24 hour operation"). The first
    // drawer opened in a day where nothing happened yet moves its start here, or to the first clock-in if
    // someone clocked in before.
    {
        const std::int64_t since = s_->day.openedAt;
        // An order kept for another day, opened before, is nothing of today's.
        const bool quiet = s_->closedToday.empty()
                           && std::ranges::none_of(s_->open, [&](const auto &kv) { return kv.second.openedAt >= since; })
                           && std::ranges::none_of(s_->drawers, [&](const DrawerSession &o) {
                                  return o.id != d.id && o.openedAt >= since;
                              });
        if (quiet && since > 0 && d.openedAt > since) {
            std::int64_t start = d.openedAt;
            for (const TimePunch &t : s_->punches)
                if (t.clockIn >= since && t.clockIn < start)
                    start = t.clockIn;
            s_->day.openedAt = start;
            if (s_->sink)
                s_->sink->saveDay(s_->day, {});
        }
    }
    // The opening slip: what was counted, bill by bill (owner 2026-11-29).
    if (s_->printer)
        s_->printer->printReport(s_->settings, openingReport(d, reportContext(tr("Drawer opened"))), receiptPrinter());
    skippedOpening_.clear();
    startAsked_ = false;
    emit notice(c->second ? tr("%1 opened: till %2, change fund %3").arg(qs(d.name), format(d.startingCash), format(d.changeFund))
                          : tr("%1 opened with %2").arg(qs(d.name), format(d.startingCash)));
    return true;
}

bool PosService::skipOpening()
{
    if (!require(perm::Manager, tr("Opening without a bank")))
        return false;
    skippedOpening_ = user()->id;
    startAsked_ = false;
    const std::string what = terminalHasDrawer() ? ss(tr("Opened without a bank by %1").arg(userName()))
                                                 : ss(tr("Rang sales before the register was banked: %1").arg(userName()));
    qInfo().noquote() << "Open the store:" << terminal_ << qs(what);
    s_->noteProblem("opening", terminal_.toStdString(), what);
    emit s_->drawerChanged();   // this screen's Open the store goes away
    emit notice(tr("The day isn't started until the drawer is counted."));
    return true;
}

bool PosService::countDrawer()
{
    if (!require(perm::Settle, serverBank() ? tr("Checking out") : tr("Counting the drawer")))
        return false;
    DrawerSession *open = myDrawer();
    if (!open)
        return fail(serverBank() ? tr("You have no bank open.") : tr("No drawer is open on this terminal."));
    if (serverBank() && mustCloseChecksToCheckOut()) {
        const auto mine = std::ranges::count_if(s_->open, [&](const auto &entry) {
            return entry.second.serverId == user()->id;
        });
        if (mine > 0)
            return fail(mine == 1 ? tr("Close or hand over your open check before checking out.")
                                  : tr("Close or hand over your %1 open checks before checking out.").arg(mine));
    }
    return closeDrawer(*open);
}

std::optional<std::pair<PosService::Pieces, std::int64_t>> PosService::piecesOf(const QVariantList &counts) const
{
    // How many of each bill and coin, in the order of the store's list.
    Pieces pieces;
    std::int64_t total = 0;
    const auto &worth = s_->settings.cashDenominations;
    for (qsizetype i = 0; i < counts.size() && i < qsizetype(worth.size()); ++i) {
        const int n = counts[i].toInt();
        if (n < 0 || n > 100000)
            return std::nullopt;
        if (n > 0) {
            pieces.emplace_back(worth[i], n);
            total += worth[i] * n;
        }
    }
    return std::pair{pieces, total};
}

void PosService::carryOver(qint64 countedId)
{
    const auto it = std::ranges::find(s_->drawers, std::int64_t(countedId), &DrawerSession::id);
    if (it == s_->drawers.end() || it->open() || it->terminal.empty() || !it->employeeId.empty())
        return;
    const DrawerSession counted = *it;   // (starting the next one may move the list)
    if (s_->openDrawerFor(counted.terminal))
        return;
    DrawerSession &next = startTerminalDrawer(counted.counted, counted.changeFund.cents() > 0 ? counted.changeCounted : Money(),
                                              counted.terminal, false);
    next.tillPieces = counted.countedPieces;
    next.tillOther = counted.countedOther;
    next.changePieces = counted.changeCountedPieces;
    if (s_->sink)
        s_->sink->saveDrawer(next);
    emit notice(tr("Shift count done: %1 carries on with %2").arg(qs(next.name), format(next.startingCash)));
}

Money PosService::cardsRungBetween(std::int64_t from, std::int64_t to) const
{
    Money total;
    for (const Check &c : s_->closedToday) {
        if (c.training || c.closedAt < from || c.closedAt > to)
            continue;
        bool card = false;
        for (const Payment &p : c.payments)
            if (p.kind == TenderKind::Card) {
                total += p.amount;
                card = true;
            }
        if (card)
            total += c.totals(s_->settings.tax).tips;
    }
    for (const Refund &x : s_->refundsToday)
        if (x.method != "cash" && x.at >= from && x.at <= to)
            total -= x.amount;
    return total;
}

bool PosService::countDrawerPieces(qint64 drawerId, const QVariantList &counts, const QVariant &change, qint64 otherCents,
                                   bool keepGoing, qint64 cardCents, qint64 depositCents)
{
    countCard_ = cardCents >= 0 && cardCents <= 100'000'000 ? cardCents : -1;
    // A shift count (owner 2026-11-29): the drawer is counted (printed, in the audit) and carries on
    // with what was counted, no new opening count. Only a terminal's drawer (a server's bank checks out).
    qint64 countedId = drawerId;
    if (countedId == 0)
        if (const DrawerSession *mine = latestMyDrawer(); mine && mine->open())
            countedId = mine->id;
    if (otherCents < 0 || otherCents > 10'000'000 || depositCents < 0 || depositCents > 100'000'000)
        return fail(tr("That count doesn't look right."));
    // The change fund under the drawer: its bills and coins (a list, like counts) or an amount in cents.
    changeCount_ = -1;
    changeCountPieces_.clear();
    if (change.typeId() == QMetaType::QVariantList) {
        const auto c = piecesOf(change.toList());
        if (!c)
            return fail(tr("That count doesn't look right."));
        changeCountPieces_ = c->first;
        changeCount_ = c->second;
    } else if (!change.isNull() && change.toLongLong() >= 0 && change.toLongLong() <= 10'000'000) {
        changeCount_ = change.toLongLong();
    }
    const auto counted = piecesOf(counts);
    if (!counted)
        return fail(tr("That count doesn't look right."));
    const auto &[pieces, total] = *counted;
    entry_ = QString::number(total + otherCents + depositCents);
    countOther_ = otherCents;
    countDeposit_ = depositCents;
    countedPieces_ = pieces;
    countKeepsGoing_ = keepGoing;
    const bool done = drawerId == 0 ? countDrawer() : countDrawerById(drawerId);
    countKeepsGoing_ = false;
    changeCount_ = -1;
    changeCountPieces_.clear();
    countOther_ = 0;
    countDeposit_ = 0;
    countCard_ = -1;
    if (done && keepGoing)
        carryOver(countedId);
    if (!done) {
        countedPieces_.clear();
        entry_.clear();
    }
    emit entryChanged();
    return done;
}

bool PosService::blindCount() const
{
    const Employee *e = user();
    if (e && !e->blindCount.empty())
        return e->blindCount == "blind";
    return s_->settings.blindDrawerCount && !can(QString::fromLatin1(perm::Manager));
}

bool PosService::countDrawerById(qint64 drawerId)
{
    if (!require(perm::Manager, tr("Counting another drawer")))
        return false;
    for (DrawerSession &d : s_->drawers) {
        if (d.id == drawerId && d.open())
            return closeDrawer(d);
    }
    return fail(tr("That drawer is not open."));
}

// The change fund a drawer is counted for: its own, else (an open drawer that started without one) the
// store's, when the store keeps one under the drawer.
Money PosService::changeFundOf(const DrawerSession &d) const
{
    if (d.changeFund.cents() > 0 || !d.open() || s_->settings.openingChangeCents <= 0)
        return d.changeFund;
    return Money::fromCents(s_->settings.openingChangeCents);
}

bool PosService::closeDrawer(DrawerSession &d)
{
    if (entry_.isEmpty())
        return fail(d.employeeId.empty() ? tr("Count the cash, enter the amount, then Count Drawer.")
                                         : tr("Count the cash, enter the amount, then Check Out."));
    // A drawer opened without its change fund (opened before the store set one, or carried over from such a
    // drawer) while the store keeps one under the drawer: counted against the store's amount (owner
    // 2026-12-01: the EOD count asked only for the till).
    if (d.changeFund.cents() == 0 && changeCount_ >= 0 && s_->settings.openingChangeCents > 0)
        d.changeFund = Money::fromCents(s_->settings.openingChangeCents);
    // The change fund under the drawer: counted on its own (Count Drawer's last line).
    if (d.changeFund.cents() > 0 && changeCount_ < 0)
        return fail(tr("Count the change fund under the drawer too (it started with %1).").arg(format(d.changeFund)));
    if (d.changeFund.cents() > 0) {
        d.changeCounted = Money::fromCents(changeCount_);
        d.changeCountedPieces = changeCountPieces_;
    }
    d.counted = Money::fromCents(entry_.toLongLong());
    d.countedOther = Money::fromCents(std::exchange(countOther_, 0));
    d.countedDeposit = Money::fromCents(std::exchange(countDeposit_, 0));
    // The card terminal's total (until cards run through ViewTouch), beside what was rung here.
    if (countCard_ >= 0 && d.employeeId.empty()) {
        // The terminal's batch is the day so far: so are the cards rung. The day's previous count
        // with a card total gives the over/short this count starts from.
        d.cardTerminalEntered = true;
        d.cardTerminal = Money::fromCents(countCard_);
        d.cardsRung = cardsRungBetween(s_->day.openedAt, now());
        d.cardDiffBefore = Money();
        std::int64_t latest = -1;
        for (const DrawerSession &o : s_->drawers)
            if (&o != &d && !o.open() && o.cardTerminalEntered && o.closedAt > latest) {
                latest = o.closedAt;
                d.cardDiffBefore = o.cardTerminal - o.cardsRung;
            }
    }
    d.countedPieces = std::exchange(countedPieces_, {});
    d.blind = blindCount();
    d.expected = expectedCash(d, s_->closedToday, s_->settings.tax);
    d.closedAt = now();
    d.closedBy = user()->name;
    entry_.clear();
    emit entryChanged();
    if (s_->sink)
        s_->sink->saveDrawer(d);
    // What it leaves for the next opening count, when it was counted bill by bill (and a slip says so).
    if (!d.terminal.empty() && d.employeeId.empty()) {
        std::erase_if(s_->settings.leftTills, [&](const PosSettings::LeftTill &t) { return t.terminal == d.terminal; });
        std::int64_t till = d.countedOther.cents(), change = 0;
        for (const auto &[worth, n] : d.countedPieces)
            till += worth * n;
        for (const auto &[worth, n] : d.changeCountedPieces)
            change += worth * n;
        if (!d.blind && till > 0 && till == (d.counted - d.countedDeposit).cents() && change == d.changeCounted.cents())
            s_->settings.leftTills.push_back({d.terminal, d.closedBy, d.closedAt, d.countedPieces, d.countedOther, d.changeCountedPieces});
        s_->saveSettings();
    }
    const Money diff = d.overShort();
    if (s_->printer) {
        s_->printer->printReport(s_->settings, drawerReport({d}, s_->closedToday, reportContext(tr("Drawer count"))),
                                 receiptPrinter());
        // Closed for the day: a short slip of what's left, for the opener. With a deposit taken out, or, at a store
        // that counts the drawer to open it, with none too (a day with no sales: BHDAN 2026-12-25, no slip). Not at
        // a shift count: the drawer carries on.
        const bool opensByCount = s_->settings.bankBeforeSales && !d.terminal.empty() && d.employeeId.empty()
                                  && !d.countedPieces.empty() && !countKeepsGoing_;
        if ((d.countedDeposit.cents() > 0 || opensByCount) && !d.blind)
            s_->printer->printReport(s_->settings, nextShiftSlip(d, reportContext(tr("Left for next shift"))),
                                     receiptPrinter());
    }
    const QString who = qs(d.name);
    emit notice(d.blind ? tr("%1 counted: %2").arg(who, format(d.counted))
                : diff.cents() == 0 ? tr("%1 balanced").arg(who)
                : diff.cents() < 0 ? tr("%1 is short %2").arg(who, format(-diff))
                                   : tr("%1 is over %2").arg(who, format(diff)));
    emit s_->drawerChanged();
    emit s_->dayChanged();
    return true;
}

bool PosService::payout(CashMovement::Kind kind)
{
    if (kind == CashMovement::Kind::TipPayout)
        return cashOutTips();
    if (!require(kind == CashMovement::Kind::PaidIn ? perm::Manager : payoutPermission(),
                 kind == CashMovement::Kind::PaidIn ? tr("Paying in") : tr("Paying out")))
        return false;
    const Money amount = Money::fromCents(entry_.toLongLong());
    if (amount.cents() <= 0)
        return fail(tr("Enter the amount on the keypad first."));
    // A pay out is an expense: what was it for?
    if (kind == CashMovement::Kind::Payout && expenseCategory_.isEmpty() && !s_->settings.expenseCategories.empty()) {
        QStringList names;
        for (const std::string &c : s_->settings.expenseCategories)
            names << qs(c);
        return fail(tr("Choose what it was for: %1.").arg(names.join(u", "_s)));
    }
    DrawerSession *d = serverBank() ? ensureMyBank() : myDrawer();   // a bank starts with the first cash
    if (!d)
        return fail(noDrawerMessage());
    CashMovement m;
    m.id = d->nextMovementId++;
    m.kind = kind;
    m.amount = amount;
    m.reason = ss(text_.trimmed());
    m.by = user()->name;
    m.at = now();
    if (kind == CashMovement::Kind::Payout)
        m.category = ss(expenseCategory_);
    d->movements.push_back(m);
    entry_.clear();
    text_.clear();
    expenseCategory_.clear();
    emit entryChanged();
    if (s_->sink)
        s_->sink->saveDrawer(*d);
    if (s_->printer && !serverBank() && terminalHasDrawer())
        openCashDrawer();
    emit notice(kind == CashMovement::Kind::PaidIn ? tr("Paid in %1").arg(format(amount))
                                                   : tr("Paid out %1").arg(format(amount)));
    emit s_->drawerChanged();
    emit s_->dayChanged();
    return true;
}

void PosService::setExpenseCategory(const QString &category)
{
    expenseCategory_ = category == expenseCategory_ ? QString() : category;
    emit drawerChanged();
}

bool PosService::cashOutTips()
{
    if (!require(perm::Order, tr("Cashing out tips")))
        return false;
    const Employee *e = user();
    const Money owed = tipShareFor(e->id).owed();
    if (owed.cents() <= 0)
        return fail(tr("No tips are owed to %1.").arg(qs(e->name)));
    // With server banks the tips come out of the server's own cash.
    DrawerSession *d = serverBank() ? ensureMyBank() : myDrawer();
    if (!d)
        return fail(noDrawerMessage());
    CashMovement m;
    m.id = d->nextMovementId++;
    m.kind = CashMovement::Kind::TipPayout;
    m.amount = owed;
    m.reason = e->name;
    m.by = e->name;
    m.employeeId = e->id;
    m.at = now();
    d->movements.push_back(m);
    if (s_->sink)
        s_->sink->saveDrawer(*d);
    if (s_->printer && !serverBank() && terminalHasDrawer())
        openCashDrawer();
    emit notice(tr("Paid %1 in tips to %2").arg(format(owed), qs(e->name)));
    emit s_->drawerChanged();
    emit s_->dayChanged();
    return true;
}

QString PosService::tipsOwed() const
{
    const Employee *e = user();
    if (!e)
        return {};
    // Several screens of one person: worked out once a round.
    return s_->memo(u"tipsOwed "_s + language() + u' ' + qs(e->id),
                    [this, e] { return QVariant(format(tipShareFor(e->id).owed())); }).toString();
}

std::map<std::string, TipShare> PosService::allTipShares() const
{
    if (!s_->memoOn())
        return allTipSharesNow();
    if (!s_->tipSharesMemo)
        s_->tipSharesMemo = allTipSharesNow();
    return *s_->tipSharesMemo;
}

std::map<std::string, TipShare> PosService::allTipSharesNow() const
{
    // Hours worked today, for splitting the tip pools.
    std::map<std::string, double> hours;
    std::map<std::string, std::string> jobToday;   // someone who bartended today is in the bar's pool
    std::map<std::string, Money> cash;             // cash tips told at clock out
    for (const TimePunch &p : s_->punches) {
        hours[p.employeeId] += double(p.workedMs(now(), s_->settings.paidBreaks)) / 3'600'000.0;
        if (p.cashTipsDeclared)
            cash[p.employeeId] += p.cashTips;
        if (!p.job.empty())
            jobToday[p.employeeId] = p.job;
    }
    std::vector<Employee> staff = s_->employees;
    for (Employee &e : staff) {
        // Managers and supervisors may not share in the tip pool or tip-outs
        // (federal law; California Labor Code 351), whatever job they worked
        // today: they keep the tips on their own tables only.
        if (permissionsOf(e).contains(perm::Manager)) {
            e.role = "manager";
            continue;
        }
        if (const auto it = jobToday.find(e.id); it != jobToday.end())
            e.role = it->second;
    }
    return core::tipShares(s_->closedToday, s_->drawers, s_->settings, staff, hours, cash);
}

TipShare PosService::tipShareFor(const std::string &employeeId) const
{
    const auto shares = allTipShares();
    const auto it = shares.find(employeeId);
    return it == shares.end() ? TipShare{} : it->second;
}

QVariantMap PosService::drawerInfo() const
{
    QVariantMap out = drawerState();
    out.insert(u"opening"_s, openingInfo());
    out.insert(u"payoutOpen"_s, user() && permissionsOf(*user()).contains(payoutPermission()));   // the expense keys show
    out.insert(u"askCardTotal"_s, s_->settings.askCardTerminalTotal && !serverBank());
    // Every drawer counted and closed, and the day had sales: it's waiting for Close the Day. Shown on the
    // drawer screen until the day is closed, not only right after the count (owner 2026-12-17: Mill counted,
    // went back to settle an open check, came back and the Close the Day offer was gone).
    out.insert(u"dayToClose"_s, !s_->closedToday.empty()
                                    && std::ranges::none_of(s_->drawers, [](const DrawerSession &o) { return o.open(); }));
    out.insert(u"openChecks"_s, qint64(s_->open.size()));
    return out;
}

QVariantMap PosService::drawerState() const
{
    const QString mode = serverBank() ? u"serverBank"_s : u"drawer"_s;   // this person's
    const DrawerSession *latest = latestMyDrawer();
    // Managers see everyone else's open drawers and banks, to count them.
    QVariantList others;
    if (can(QString::fromLatin1(perm::Manager))) {
        for (const DrawerSession &o : s_->drawers) {
            if (o.open() && &o != latest)
                others.append(QVariantMap{{u"id"_s, qint64(o.id)}, {u"name"_s, qs(o.name)},
                                          {u"changeFundCents"_s, qint64(changeFundOf(o).cents())},
                                          {u"openedBy"_s, qs(o.openedBy)}, {u"expected"_s, format(expectedNow(o))}});
        }
    }
    // Counting it by bills and coins: what each is worth.
    QVariantList pieces;
    for (std::int64_t cents : s_->settings.cashDenominations)
        pieces.append(QVariantMap{{u"cents"_s, qint64(cents)}, {u"text"_s, format(Money::fromCents(cents))}});
    if (!latest) {
        return {{u"exists"_s, false}, {u"open"_s, false}, {u"mode"_s, mode}, {u"others"_s, others},
                {u"hasDrawer"_s, terminalHasDrawer()}, {u"denominations"_s, pieces},
                {u"name"_s, serverBank() ? (user() ? tr("%1's bank").arg(userName()) : tr("Bank"))
                                         : tr("%1 drawer").arg(terminal_)}};
    }
    const DrawerSession &d = *latest;
    Money cash;
    for (const Check &c : s_->closedToday) {
        if (c.drawerSession == d.id)
            cash += cashIntoDrawer(c, s_->settings.tax);
    }
    QVariantList movements;
    for (const CashMovement &m : d.movements) {
        const QString what = m.kind == CashMovement::Kind::PaidIn ? tr("Paid in")
                             : m.kind == CashMovement::Kind::TipPayout ? tr("Tips to %1").arg(qs(m.reason))
                             : m.category.empty() ? tr("Paid out") : tr("Paid out · %1").arg(qs(m.category));
        movements.append(QVariantMap{{u"what"_s, m.kind == CashMovement::Kind::TipPayout || m.reason.empty()
                                                    ? what : what + u": "_s + qs(m.reason)},
                                     {u"amount"_s, format(m.effect())}, {u"time"_s, clockText(m.at)}});
    }
    const Money expected = expectedNow(d);
    // Counted blind: what should be there stays hidden until it's counted,
    // and then whether it came out over or short.
    const bool blind = blindCount();
    QVariantList counted;
    for (const auto &[cents, n] : d.countedPieces)
        counted.append(QVariantMap{{u"text"_s, u"%1 × %2"_s.arg(n).arg(format(Money::fromCents(cents)))},
                                   {u"amount"_s, format(Money::fromCents(cents * n))}});
    return {
        {u"blind"_s, blind && d.open()}, {u"hideResult"_s, blind && !d.open()},
        // Why it can't be checked out yet (open checks), before counting it.
        {u"countBlocked"_s, [&] {
             if (!d.open() || d.employeeId.empty() || !user() || d.employeeId != user()->id || !mustCloseChecksToCheckOut())
                 return QString();
             const auto mine = std::ranges::count_if(s_->open, [&](const auto &e) { return e.second.serverId == user()->id; });
             return mine > 0 ? tr("Close or hand over your open checks before checking out.") : QString();
         }()},
        {u"denominations"_s, pieces}, {u"countedPieces"_s, counted},
        {u"exists"_s, true}, {u"open"_s, d.open()}, {u"name"_s, qs(d.name)},
        {u"mode"_s, mode}, {u"others"_s, others}, {u"hasDrawer"_s, terminalHasDrawer()},
        {u"openedBy"_s, qs(d.openedBy)}, {u"opened"_s, clockText(d.openedAt)},
        {u"startingCash"_s, format(d.startingCash)}, {u"cashSales"_s, blind ? QString() : format(cash)},
        {u"changeFund"_s, format(changeFundOf(d))}, {u"changeFundCents"_s, qint64(changeFundOf(d).cents())},
        {u"changeCounted"_s, format(d.changeCounted)},
        {u"changeOverShortCents"_s, d.open() ? qint64(0) : qint64((d.changeCounted - d.changeFund).cents())},
        {u"changeOverShort"_s, d.open() ? QString() : format(d.changeCounted - d.changeFund)},
        {u"movements"_s, movements},
        {u"expected"_s, blind ? QString() : format(expected)}, {u"counted"_s, format(d.counted)},
        // At close (owner 2026-12-02): what goes to the bank leaving the till it started with, and the
        // deposit typed (the counted pieces are then the till left in the drawer).
        {u"expectedDeposit"_s, blind ? QString() : format(expected - d.startingCash)},
        {u"expectedDepositCents"_s, blind ? qint64(-1) : qint64((expected - d.startingCash).cents())},
        {u"deposit"_s, format(d.countedDeposit)}, {u"depositCents"_s, qint64(d.countedDeposit.cents())},
        {u"tillLeft"_s, format(d.counted - d.countedDeposit)},
        {u"closedBy"_s, qs(d.closedBy)}, {u"overShort"_s, blind ? QString() : format(d.overShort())},
        {u"categories"_s, [&] {
             QVariantList out;
             for (const std::string &c : s_->settings.expenseCategories)
                 out.append(QVariantMap{{u"name"_s, qs(c)}, {u"chosen"_s, qs(c) == expenseCategory_}});
             return out;
         }()},
        {u"overShortCents"_s, blind ? qint64(0) : qint64(d.overShort().cents())},
    };
}

// --- tips and gratuity ----------------------------------------------------------------

bool PosService::setCashTip()
{
    if (!require(perm::Settle, tr("Adding tips")))
        return false;
    Check *c = current();
    if (!c)
        return fail(tr("No check is open."));
    const Money tip = entry_.isEmpty() ? Money() : Money::fromCents(entry_.toLongLong());
    entry_.clear();
    emit entryChanged();
    c->cashTip = tip;
    const QString server = c->serverName.empty() ? tr("the server") : qs(c->serverName);
    noteEvent(*c, tip.cents() ? tr("Cash tip for %1: %2").arg(server, format(tip)) : tr("Cash tip taken off"), "tip", tip);
    emit notice(tip.cents() ? tr("Cash tip %1 for %2: keep it with your cash; it's owed to them.").arg(format(tip), server)
                            : tr("Cash tip taken off"));
    changed(*c);
    return true;
}

bool PosService::addTip(std::int64_t percentBp)
{
    if (!require(perm::Settle, tr("Adding tips")))
        return false;
    Check *c = current();
    if (!c)
        return fail(tr("No check is open."));
    // The selected card payment, else the most recent card payment.
    Payment *target = nullptr;
    for (Payment &p : c->payments) {
        if (p.kind == TenderKind::Card && (!target || p.id == selectedPayment_ || target->id != selectedPayment_))
            target = &p;
    }
    if (!target)
        return fail(tr("Tips go on a card payment. Add one first."));
    const Totals t = c->totals(s_->settings.tax);
    Money tip;
    if (percentBp > 0) {
        tip = (t.subtotal + t.tax).percent(percentBp);   // on the check before gratuity
    } else {
        if (entry_.isEmpty())
            return fail(tr("Type the tip on the keypad, then Tip."));
        tip = Money::fromCents(entry_.toLongLong());
        entry_.clear();
        emit entryChanged();
    }
    target->tip = tip;
    emit notice(tip.cents() ? tr("Tip %1 on %2").arg(format(tip), qs(target->tenderName)) : tr("Tip removed"));
    changed(*c);
    return true;
}

Money PosService::tipFor(const Check &c) const
{
    if (tipChoice_.none)
        return {};
    if (tipChoice_.percentBp > 0) {
        const Totals t = c.totals(s_->settings.tax);
        return (t.subtotal + t.tax).percent(tipChoice_.percentBp);
    }
    return tipChoice_.amount;
}

bool PosService::askForTip()
{
    if (!require(perm::Settle, tr("Asking for a tip")))
        return false;
    const Check *c = currentCheck();
    if (!c)
        return fail(tr("No check is open."));
    tipChoice_ = {true, false, false, 0, {}, c->id};
    emit notice(tr("The guest is choosing a tip"));
    emit checkChanged();
    return true;
}

bool PosService::customerTip(const QString &kind, std::int64_t value)
{
    Check *c = current();
    if (!c || !tipChoice_.asked || tipChoice_.checkId != c->id)
        return fail(tr("No tip was asked for."));
    tipChoice_.chosen = true;
    tipChoice_.none = kind == u"none";
    tipChoice_.percentBp = kind == u"percent" ? std::clamp<std::int64_t>(value, 0, 10000) : 0;
    tipChoice_.amount = kind == u"amount" ? Money::fromCents(std::clamp<std::int64_t>(value, 0, 1'000'000)) : Money();
    const Money tip = tipFor(*c);
    // On the card payment if there is one; else it waits for the card.
    Payment *card = nullptr;
    for (Payment &p : c->payments) {
        if (p.kind == TenderKind::Card)
            card = &p;
    }
    if (card) {
        card->tip = tip;
        changed(*c);
    }
    emit notice(tipChoice_.none ? tr("The guest chose no tip") : tr("The guest chose a %1 tip").arg(format(tip)));
    emit checkChanged();
    return true;
}

QVariantMap PosService::customerPrompt() const
{
    const Check *c = currentCheck();
    const bool mine = c && tipChoice_.asked && tipChoice_.checkId == c->id;
    QVariantList choices;
    if (mine) {
        const Totals t = c->totals(s_->settings.tax);
        for (int p : s_->settings.tipPercents)
            choices.append(QVariantMap{{u"percent"_s, p}, {u"amount"_s, format((t.subtotal + t.tax).percent(p * 100))}});
    }
    // Loyalty: who is on the check, their points, what this check earns.
    QVariantMap loyalty{{u"enabled"_s, s_->settings.loyaltyEnabled}};
    if (s_->settings.loyaltyEnabled && c) {
        const CustomerRecord *r = s_->customer(c->customerId);
        // On a screen the room can see: a first name, never the phone number.
        const std::string digits = r ? CustomerRecord::digits(r->phone) : std::string();
        loyalty.insert(u"member"_s, !r ? QString()
                                    : !r->name.empty() ? qs(r->name.substr(0, r->name.find(' ')))
                                    : tr("...%1").arg(qs(digits.size() > 4 ? digits.substr(digits.size() - 4) : digits)));
        loyalty.insert(u"named"_s, r && !r->name.empty());
        loyalty.insert(u"hasEmail"_s, r && !r->email.empty());
        loyalty.insert(u"points"_s, r ? r->points : 0);
        // The register's box (RegisterPhoneAsk.qml): ask for the phone, or what the guest is typing now.
        const QString step = guestStepCheck_ == c->id ? guestStep_ : QString();
        loyalty.insert(u"step"_s, step);
        loyalty.insert(u"ask"_s, !step.isEmpty() || wantsPhone(*c));
        loyalty.insert(u"stops"_s, guestStops_);
        loyalty.insert(u"guestHere"_s, guestHere_);
        // Cigarette customers are asked to join like anyone (owner 2027-01-01); the screens say these earn nothing.
        loyalty.insert(u"cigarettes"_s, std::ranges::any_of(c->lines, [this](const OrderLine &l) {
                           return !l.voided && cigaretteLine(l);
                       }));
        loyalty.insert(u"earning"_s, pointsFor(*c));
        QVariantList rewards;
        for (int i = 0; i < int(s_->settings.rewards.size()); ++i) {
            const PosSettings::Reward &w = s_->settings.rewards[i];
            rewards.append(QVariantMap{{u"index"_s, i}, {u"points"_s, w.points}, {u"value"_s, format(w.value)},
                                       {u"ready"_s, r && r->points >= w.points}});
        }
        loyalty.insert(u"rewards"_s, rewards);
    }
    QVariantList slides;
    for (const std::string &sl : s_->settings.displaySlides)
        slides.append(qs(sl));
    for (const QVariant &p : promotionsNow())
        slides.append(tr("Now: %1").arg(p.toString()));
    return {
        {u"askingTip"_s, mine && !tipChoice_.chosen}, {u"tipChosen"_s, mine && tipChoice_.chosen},
        {u"tip"_s, mine && tipChoice_.chosen ? format(tipFor(*c)) : QString()},
        {u"choices"_s, choices}, {u"loyalty"_s, loyalty}, {u"slides"_s, slides},
        {u"logo"_s, qs(s_->settings.displayLogo)}, {u"accent"_s, qs(s_->settings.displayAccent)},
        {u"privacy"_s, qs(privacyText(s_->settings, false))},
        {u"panel"_s, qs(s_->settings.displayPanel)}, {u"video"_s, qs(s_->settings.displayVideo)},
        {u"canText"_s, bool(s_->sendText) && !s_->settings.textWebhook.empty()},
        {u"askReceipt"_s, s_->settings.displayAskReceipt},
        {u"contest"_s, contestPrompt()}, {u"contestResult"_s, contestResult_},
        {u"label"_s, c ? qs(c->label) : QString()}, {u"checkId"_s, c ? qint64(c->id) : 0},
    };
}

bool PosService::setGratuity(std::int64_t percentBp)
{
    if (!require(perm::Order, tr("Changing gratuity")))
        return false;
    Check *c = current();
    if (!c)
        return fail(tr("No check is open."));
    if (percentBp < 0 || percentBp > 10000)
        return fail(tr("Gratuity is between 0 and 100%."));
    if (c->autoGratuity && percentBp < c->gratuityBp && !require(perm::Manager, tr("Lowering the party gratuity")))
        return false;
    c->gratuityBp = percentBp;
    c->autoGratuity = false;
    emit notice(percentBp ? tr("Gratuity %1%").arg(double(percentBp) / 100.0) : tr("Gratuity removed"));
    changed(*c);
    return true;
}

// --- business day --------------------------------------------------------------------

QVariantMap PosService::dayInfoNow() const
{
    QStringList blockers;
    if (!s_->open.empty())
        blockers << (s_->open.size() == 1 ? tr("1 check is still open")
                                       : tr("%1 checks are still open").arg(s_->open.size()));
    for (const DrawerSession &d : s_->drawers) {
        if (d.open())
            blockers << tr("%1 has not been counted").arg(qs(d.name));
    }
    Money net;
    for (const Check &c : s_->closedToday)
        net += c.totals(s_->settings.tax).subtotal;
    net -= refundedSalesToday();
    const bool anyOpen = std::ranges::any_of(s_->drawers, &DrawerSession::open);
    // Who's still on the clock: closing up, or they forgot (over 12 hours).
    QVariantList clockedIn;
    for (const TimePunch &p : s_->punches) {
        if (!p.open())
            continue;
        const Employee *e = s_->employee(p.employeeId);
        const QDate day = QDateTime::fromMSecsSinceEpoch(p.clockIn).date();
        const bool today = day == QDateTime::fromMSecsSinceEpoch(now()).date();
        clockedIn.append(QVariantMap{
            {u"id"_s, qint64(p.id)}, {u"name"_s, e ? qs(e->name) : qs(p.employeeId)},
            {u"since"_s, today ? clockText(p.clockIn) : i18n::locale().toString(day, u"ddd"_s) + u' ' + clockText(p.clockIn)},
            {u"overTwelve"_s, now() - p.clockIn > 12LL * 3'600'000}, {u"onBreak"_s, p.onBreak()},
        });
    }
    return {
        {u"clockedIn"_s, clockedIn},
        {u"closingLeft"_s, [&] {
             int left = 0;
             for (const QVariant &v : checklists().value(u"closing"_s).toList())
                 left += v.toMap().value(u"done"_s).toBool() ? 0 : 1;
             return left;
         }()},
        {u"separateDeposits"_s, separateDepositList()},
        {u"deliveries"_s, deliveryList()},
        {u"payoutNeedsManager"_s, s_->settings.payoutNeedsManager},
        {u"vendorNames"_s, [&] {
             QStringList names;
             for (const auto &v : s_->settings.vendors)
                 names << qs(v.name);
             names.sort(Qt::CaseInsensitive);
             names.removeDuplicates();
             return names;
         }()},
        {u"id"_s, qint64(s_->day.id)}, {u"opened"_s, dayLabel({s_->day.id, dayBegan(), s_->day.closedAt})},
        {u"openChecks"_s, int(s_->open.size())}, {u"closedChecks"_s, int(s_->closedToday.size())},
        {u"netSales"_s, format(net)}, {u"drawerOpen"_s, anyOpen},
        {u"blockers"_s, blockers}, {u"ready"_s, blockers.isEmpty()},
        {u"backup"_s, s_->backup},
    };
}

bool PosService::clockOutPunch(qint64 punchId)
{
    if (!require(perm::Manager, tr("Clocking someone out")))
        return false;
    for (TimePunch &p : s_->punches) {
        if (p.id != punchId || !p.open())
            continue;
        p.clockOut = now();
        if (p.onBreak())
            p.breaks.back().end = p.clockOut;
        if (s_->sink)
            s_->sink->savePunch(p);
        const Employee *e = s_->employee(p.employeeId);
        logPunchChange(p, tr("clocked out at %1").arg(clockText(p.clockOut)), tr("End of Day: still clocked in"));
        refreshSavedPunches(p.clockIn);
        emit notice(tr("%1 clocked out").arg(e ? qs(e->name) : qs(p.employeeId)));
        emit sessionChanged();
        emit s_->dayChanged();
        emit s_->staffChanged();
        return true;
    }
    return fail(tr("They're not clocked in anymore."));
}

QVariantList PosService::daysNow() const
{
    QVariantList out{QVariantMap{{u"id"_s, qint64(0)}, {u"label"_s, tr("Today (since %1)").arg(clockText(s_->day.openedAt))}}};
    for (const PastDay &p : s_->pastDays)
        out.append(QVariantMap{{u"id"_s, qint64(p.day.id)}, {u"label"_s, dayLabel(p.day) + u"  Z #"_s + qs(zNumber(p.day.id))}});
    return out;
}

bool PosService::endOfDay()
{
    if (!require(perm::CloseDay, tr("End of day")))
        return false;
    // Practice checks left open don't hold up the day.
    for (auto it = s_->open.begin(); it != s_->open.end();) {
        if (it->second.training && !s_->lockedBy.contains(it->first)) {
            it->second.status = CheckStatus::Discarded;
            it->second.closedAt = now();
            it->second.closedOn = terminalHere();
            if (s_->sink)
                s_->sink->saveCheck(it->second);
            it = s_->open.erase(it);
        } else {
            ++it;
        }
    }
    // 86'd for today: back on the menu.
    bool back = false;
    if (s_->settings.soldOutBackNextDay)
        for (int i = 0; i < int(s_->menu.size()); ++i) {
            MenuItem &m = s_->menu[i];
            if (!m.soldOutToday)
                continue;
            m.soldOutToday = false;
            m.available = true;
            back = true;
            if (s_->sink)
                s_->sink->saveMenuItem(m, i);
        }
    if (back) {
        ++s_->adminRevision;
        emit s_->adminChanged();
    }
    // Event tickets sold today stay sold (their checks leave closedToday).
    for (int i = 0; i < int(s_->menu.size()); ++i) {
        MenuItem &m = s_->menu[i];
        if (m.ticketCapacity <= 0)
            continue;
        int today = 0;
        for (const Check &c : s_->closedToday)
            if (!c.training)
                for (const OrderLine &l : c.lines)
                    if (!l.voided && l.itemId == m.id)
                        today += l.counted();
        if (today > 0) {
            m.ticketsSoldBefore += today;
            if (s_->sink)
                s_->sink->saveMenuItem(m, i);
        }
    }
    // Orders for another day wait for their day.
    const auto stillOpen = std::ranges::count_if(s_->open, [this](const auto &kv) { return !forAnotherDay(kv.second); });
    if (stillOpen > 0)
        return fail(stillOpen == 1 ? tr("Settle the open check first.")
                                   : tr("Settle the %1 open checks first.").arg(stillOpen));
    for (const DrawerSession &d : s_->drawers) {
        if (d.open())
            return fail(tr("Count %1 first.").arg(qs(d.name)));
    }

    QJsonObject reports;
    for (const QString &id : kReportIds)
        reports.insert(id, toJson(buildReport(id)));
    const std::int64_t began = dayBegan();
    s_->day.closedAt = now();
    BusinessDay closed = s_->day;
    closed.openedAt = began;   // the date it's listed under from now on
    if (s_->sink)
        s_->sink->saveDay(closed, reports);
    s_->pastDays.insert(s_->pastDays.begin(), PastDay{closed, reports});
    if (s_->printer)
        s_->printer->printReport(s_->settings, buildXReport(true), receiptPrinter());   // the Z report
    // The day's summary PDF (the reports, then the exception tickets as pictures) into the End of Day
    // archive beside the database, write-once: nothing to staple, nothing on the desktop.
    archiveEndOfDay();

    s_->closedToday.clear();
    s_->kitchenDone.clear();
    s_->expoDone.clear();
    s_->refundsToday.clear();
    s_->cancelledToday.clear();
    s_->changesToday.clear();
    // Finished punches stay a week, for weekly overtime.
    for (const TimePunch &p : s_->punches) {
        if (!p.open())
            s_->earlierPunches.push_back(p);
    }
    std::erase_if(s_->punches, [](const TimePunch &p) { return !p.open(); });
    std::erase_if(s_->earlierPunches, [this](const TimePunch &p) { return p.clockIn < now() - 8LL * 24 * 3'600'000; });
    // What's kept in memory is today's or a window, as when it starts up (a
    // register on for months grew these every day): the day's parties that
    // are done (the waiting and the booked stay), deliveries and closed days
    // 60 days back, the last 50 tickets bumped (for Recall).
    std::erase_if(s_->parties, [](const Party &p) { return p.done(); });
    std::erase_if(s_->deliveries, [this](const Delivery &d) { return d.at < now() - 60LL * 24 * 3'600'000; });
    if (s_->pastDays.size() > 60)
        s_->pastDays.resize(60);   // newest first
    for (auto *bumps : {&s_->bumped, &s_->served})
        if (bumps->size() > 50)
            bumps->erase(bumps->begin(), bumps->end() - 50);
    s_->drawers.clear();
    lastClosedId_ = 0;
    const std::int64_t closedId = s_->day.id;
    s_->startDay();
    // Whoever is still on the clock: asked now (ClockAskOverlay.qml), the closer last of all.
    closedBy_ = userId_;
    closedByManager_ = can(QString::fromLatin1(perm::Manager));
    emit notice(tr("Z #%1: the day is closed. A new day has started.").arg(qs(zNumber(closedId))));
    emit s_->drawerChanged();
    emit s_->dayChanged();
    return true;
}

// --- exception tickets ------------------------------------------------------------------

std::vector<PosPrinter::ExceptionTicket> PosService::exceptionTickets() const
{
    std::vector<PosPrinter::ExceptionTicket> out;
    // Checks with something an employee did: voids, error corrects, their discounts and comps,
    // payments or discounts taken back, reopened, item returns and refunds (owner 2026-12-16: a return was
    // in the Exceptions report but had no ticket), IDs typed by hand or refused. Coupons and rewards are the system's.
    static const std::vector<std::pair<std::string, std::string>> kinds = {
        {"void", "void"}, {"errorCorrect", "error correct"}, {"discount", "discount"},
        {"undiscount", "discount taken back"}, {"unpay", "payment taken back"}, {"reopen", "reopened"},
        {"taxExempt", "tax exempt"}, {"itemReturn", "item return"}, {"refund", "refund"},
        {"ageHand", "ID date of birth typed"}, {"ageRefused", "ID refused"}};   // owner 2026-12-21
    std::vector<const Check *> checks;
    for (const Check &c : s_->closedToday)
        checks.push_back(&c);
    for (const auto &[id, c] : s_->open)
        checks.push_back(&c);
    std::ranges::sort(checks, {}, &Check::id);
    for (const Check *c : checks) {
        if (c->training)
            continue;
        std::vector<std::string> why;
        const auto note = [&](const std::string &w) {
            if (std::ranges::find(why, w) == why.end())
                why.push_back(w);
        };
        for (const CheckEvent &e : c->events)
            for (const auto &[kind, words] : kinds)
                if (e.kind == kind)
                    note(words);
        for (const OrderLine &l : c->lines) {
            if (l.voided)
                note(l.corrected ? "error correct" : "void");
            else if (l.isReturn())
                note("item return");
        }
        // A purchase by one of the staff (owner 2026-12-21: its receipt kept with the day, as the paper one was).
        if (const CustomerRecord *who = c->customerId.empty() ? nullptr : s_->customer(c->customerId);
            who && who->employee && c->status == CheckStatus::Closed)
            note("employee sale");
        if (why.empty())
            continue;
        std::string title = "Check #" + std::to_string(c->id) + ": ";
        for (std::size_t i = 0; i < why.size(); ++i)
            title += (i ? ", " : "") + why[i];
        for (const PaymentChange &p : paymentChanges(*c)) {
            const CheckEvent &e = c->events[p.event];
            title += ". Paid by " + p.from + " " + format(e.amount).toStdString() + ", changed to " + p.to
                     + (e.who.empty() ? "" : " by " + e.who) + ", " + clockText(e.at).toStdString();
        }
        out.push_back({"check-" + std::to_string(c->id), title, *c, std::nullopt, 0, {}});
    }
    // Each cancelled sale (Cancel #n), as it stood.
    for (const Check &c : s_->cancelledToday) {
        std::string reason;
        for (const CheckEvent &e : c.events)
            if (e.kind == "cancel")
                reason = e.reason;
        out.push_back({"cancel-" + std::to_string(c.cancelNumber),
                       "Cancel #" + std::to_string(c.cancelNumber) + (reason.empty() ? "" : ": " + reason), c,
                       std::nullopt, 0, {}});
    }
    // Each No Sale slip, numbered for the day as printed.
    std::vector<std::pair<const CashMovement *, const DrawerSession *>> noSales;
    for (const DrawerSession &d : s_->drawers)
        for (const CashMovement &m : d.movements)
            if (m.kind == CashMovement::Kind::NoSale)
                noSales.push_back({&m, &d});
    std::ranges::stable_sort(noSales, {}, [](const auto &x) { return x.first->at; });
    int n = 0;
    for (const auto &[m, d] : noSales) {
        ++n;
        std::string title = "No Sale #" + std::to_string(n) + (m->reason.empty() ? "" : ": " + m->reason);
        out.push_back({"nosale-" + std::to_string(n), title, std::nullopt, *m, n, d->name});
    }
    // The drawer slips (owner 2026-11-29): each opening count, bill by bill, and each drawer count,
    // as they printed, so the audit sees what was in every drawer and its change fund.
    for (const DrawerSession &d : s_->drawers) {
        const std::string key = std::to_string(d.id);
        if (!d.tillPieces.empty() || !d.changePieces.empty())
            out.push_back({"opened-" + key, "Drawer opened: " + d.name + " (" + format(d.startingCash + d.changeFund).toStdString() + ")",
                           std::nullopt, std::nullopt, 0, d.name, openingReport(d, reportContext(tr("Drawer opened")))});
        if (!d.open()) {
            const Money diff = d.overShort();
            std::string title = "Drawer count: " + d.name + " (" +
                                (diff.cents() == 0 ? std::string("balanced")
                                                   : (diff.cents() < 0 ? "short " : "over ") + format(diff).toStdString()) + ")";
            out.push_back({"count-" + key, title, std::nullopt, std::nullopt, 0, d.name,
                           drawerReport({d}, s_->closedToday, reportContext(tr("Drawer count")))});
        }
    }
    return out;
}

core::Report PosService::buildXReport(bool closing) const
{
    Report x;
    x.id = closing ? "z" : "x";
    // End of Day prints the same as a Z report (owner 2026-12-01): the sales and every drawer's count, so the
    // full End of Day report isn't needed to look the day over.
    x.title = closing ? "Z REPORT #" + zNumber(s_->day.id) : "X REPORT";
    x.subtitle = closing ? "Day closed and totals reset. " + ss(clockText(now()))
                         : "Mid-shift: nothing is closed or reset. " + ss(clockText(now()));
    for (const QString &id : {u"sales"_s, u"drawer"_s}) {
        const Report part = buildReport(id);
        x.section(part.title);
        for (const ReportRow &row : part.rows)
            x.rows.push_back(row.kind == ReportRow::Kind::Section ? ReportRow{ReportRow::Kind::Line, {"-- " + (row.cells.empty() ? std::string() : row.cells.front()) + " --"}}
                                                                  : row);
    }
    return x;
}

bool PosService::xReport()
{
    if (!require(perm::Settle, tr("Printing an X report")))
        return false;
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    s_->printer->printReport(s_->settings, buildXReport(), receiptPrinter());
    emit notice(tr("X report printed"));
    return true;
}

bool PosService::saveExceptionTickets()
{
    // Nothing is saved to the desktop any more (owner 2026-11-17).
    return fail(tr("Exception tickets are kept in each day's End of Day archive PDF. Find them with Manager > Reports > "
                   "Exceptions search, or End of Day archive."));
}

// --- reports ---------------------------------------------------------------------------

// Gross profit by department: each sold line's department (its item's category), retail without tax, cost at
// the time of sale (none: a no-cost line), its buydown (shown; the maker pays it back, so the retail stands),
// discounts on it, and whole-sale discounts shared out by retail. Owner 2026-12-15: GP numbers on the End of
// Day report.
void PosService::eachSoldLine(const Check &c, const std::function<void(const OrderLine &, const SoldLine &)> &each) const
{
    if (c.training || c.status != CheckStatus::Closed)
        return;
    const TaxRates &rates = c.ratesFor(s_->settings.tax);
    const Totals t = c.totals(rates);
    Money wholeSale;   // discounts on the whole sale (not on one line)
    std::map<std::int64_t, Money> onLine;
    for (const Payment &p : c.payments)
        if (p.kind == TenderKind::Discount) {
            const auto it = t.discountBy.find(p.id);
            const Money off = it == t.discountBy.end() ? Money() : it->second;
            (p.lineId != 0 ? onLine[p.lineId] : wholeSale) += off;
        }
    Money retailAll;
    const OrderLine *lastLine = nullptr;
    for (const OrderLine &l : c.lines)
        if (!l.voided && !l.itemId.empty() && !l.isGiftCard()) {
            retailAll += c.lineSales(l, rates);
            lastLine = &l;
        }
    Money shared;   // whole-sale discount given out so far (the last line takes what's left)
    for (const OrderLine &l : c.lines) {
        if (l.voided || l.itemId.empty() || l.isGiftCard())
            continue;
        SoldLine sold;
        sold.sales = c.lineSales(l, rates);
        sold.cost = l.costAtSale();
        sold.off = onLine.contains(l.id) ? onLine[l.id] : Money();
        if (wholeSale.cents() != 0 && retailAll.cents() != 0) {
            const Money part = &l == lastLine ? wholeSale - shared
                                              : Money::fromCents(wholeSale.cents() * sold.sales.cents() / retailAll.cents());
            shared += part;
            sold.off += part;
        }
        each(l, sold);
    }
}

// The same GP $ as the Gross Profit report's, for one check (Sales by Hour, owner 2026-12-22).
Money PosService::checkProfit(const Check &c) const
{
    Money profit;
    eachSoldLine(c, [&profit](const OrderLine &, const SoldLine &sold) {
        if (sold.cost)
            profit += sold.sales - sold.off - *sold.cost;
    });
    return profit;
}

Report PosService::gpReport(const std::vector<Check> &closed, const ReportContext &ctx) const
{
    std::map<std::string, std::string> names;
    for (const MenuCategory &cat : s_->categories())
        names[cat.id] = cat.name;
    std::map<std::string, core::legacy::GroupRow> rows;
    for (const Check &c : closed)
        eachSoldLine(c, [&](const OrderLine &l, const SoldLine &sold) {
            const MenuItem *m = findItem(qs(l.itemId));
            const std::string dept = m ? m->family : std::string();
            core::legacy::GroupRow &g = rows[dept];
            if (g.label.empty())
                g.label = names.contains(dept) ? names[dept] : (dept.empty() ? std::string("(no department)") : dept);
            g.units += l.quantity;
            g.sales += sold.sales;
            ++g.lines;
            if (sold.cost)
                g.cost += *sold.cost;
            else
                g.noCostSales += sold.sales;
            g.buydowns -= l.buydownTotal();
            g.discounts -= sold.off;
        });
    // Refunds: off what the department sold (the goods' cost stays: an Item Return brings that back).
    Money back;
    if (ctx.refunds)
        for (const Refund &x : *ctx.refunds)
            for (const Refund::Part &p : x.parts) {
                if (!x.split || p.giftCard)
                    continue;
                const MenuItem *m = findItem(qs(p.itemId));
                const std::string dept = m ? m->family : std::string();
                core::legacy::GroupRow &g = rows[dept];
                if (g.label.empty())
                    g.label = names.contains(dept) ? names[dept] : (dept.empty() ? std::string("(no department)") : dept);
                g.sales -= p.amount;
                if (p.noCost)
                    g.noCostSales -= p.amount;
                back += p.amount;
            }
    std::vector<core::legacy::GroupRow> list;
    for (auto &[key, g] : rows)
        list.push_back(std::move(g));
    std::ranges::sort(list, [](const auto &a, const auto &b) { return a.sales > b.sales; });
    Report r = core::legacy::gpByDepartment(list, ctx);
    if (back.cents() != 0)
        r.note("Refunds are taken off Retail: " + ctx.money(-back) + " (the day the money went back).");
    return r;
}

// The End of Day summary on one screen (owner 2026-12-18): the reports in the End of Day PDF, in Store
// Settings' order, one after another, each under its title; empty ones left out, as in the PDF.
Report PosService::endOfDaySummary(const std::function<Report(const QString &)> &one) const
{
    Report out;
    out.id = "eod";
    out.title = tr("End of Day summary").toStdString();
    for (const QString &id : endOfDaySummaryIds(s_->settings.eodReports)) {
        const Report r = one(id);
        if (std::ranges::none_of(r.rows, [](const ReportRow &row) { return row.kind != ReportRow::Kind::Note; }))
            continue;
        if (out.subtitle.empty())
            out.subtitle = r.subtitle;
        out.rows.push_back({ReportRow::Kind::Section, {"== " + r.title + " =="}});
        if (!r.columns.empty())
            out.rows.push_back({ReportRow::Kind::Section, r.columns});
        out.rows.insert(out.rows.end(), r.rows.begin(), r.rows.end());
    }
    if (out.rows.empty())
        out.rows.push_back({ReportRow::Kind::Note, {tr("Nothing yet today.").toStdString()}});
    return out;
}

Report PosService::buildReport(const QString &id) const
{
    if (id == u"eod")
        return endOfDaySummary([this](const QString &one) { return buildReport(one); });
    ReportContext ctx = reportContext(tr("Today, since %1").arg(clockText(s_->day.openedAt)));
    ctx.refunds = &s_->refundsToday;   // off today's sales
    if (id == u"coach")
        return coachReport(ctx);
    if (id == u"service")   // Responsible Service: the audit file since the day opened (pos_over_service.cpp)
        return serviceReport(s_->day.openedAt, now() + 1, qs(ctx.period));
    if (id == u"items")
        return itemSales(s_->closedToday, s_->menu, ctx);
    if (isEmployeeItems(id))
        return employeeItemSales(s_->closedToday, s_->menu, s_->categories(), reportFilter(id), ctx);
    if (isBuydowns(id))
        return buydownsReport(s_->closedToday, s_->settings.buydowns, s_->menu, ctx, reportFilter(id));
    if (id == u"checklists")
        return checklistReport(ctx);
    if (id == u"servers")
        return serverSales(s_->closedToday, ctx);
    if (id == u"drivers")
        return driverReport(s_->closedToday, ctx);
    if (id == u"labor") {
        Money net;
        for (const Check &c : s_->closedToday)
            if (!c.training)
                net += c.totals(s_->settings.tax).subtotal;
        net -= refundedSalesToday();
        return laborReport(s_->punches, s_->employees, ctx, s_->earlierPunches, net);
    }
    if (isTimeClock(id)) {   // today: today's punches and any still open
        const QDate today = QDateTime::fromMSecsSinceEpoch(now()).date();
        return timeClockReport(id, startOfDay(today), startOfDay(today.addDays(1)), s_->punches, false);
    }
    if (id == u"drawer")
        return drawerReport(s_->drawers, s_->closedToday, ctx);
    if (id == u"changes")
        return changesReport(s_->changesToday, ctx);
    if (id == u"stock")
        return stockCountReport(ctx);
    if (id == u"expenses")
        return expensesReport(s_->drawers, ctx);
    if (id == u"purchases")
        return purchasesReport(ctx);
    if (id == u"costdiffs")
        return costDifferencesReport(ctx);
    if (id == u"kegs")
        return kegReport(s_->day.openedAt, now() + 1, ctx);
    if (id == u"transfers")   // between stores (pos_transfers.cpp)
        return transfersReport(s_->day.openedAt, now() + 1, ctx);
    if (id == u"retailpurchases")   // retail invoices received today (pos_receiving.cpp)
        return retailPurchasesReport(s_->day.openedAt, now() + 1, ctx, true);
    if (id == u"retailcostdiffs")
        return retailCostDiffsReport(s_->day.openedAt, now() + 1, ctx, true);
    if (id == u"barvariance") {
        // Today's bar counts; none today: the latest one.
        std::int64_t from = s_->day.openedAt;
        const auto barCount = [&](const StockCount &c) {
            return std::ranges::any_of(c.lines, [&](const StockCount::Line &l) {
                const Ingredient *g = s_->ingredient(l.ingredientId);
                return g && g->bar() && g->kind != "keg";
            });
        };
        if (std::ranges::none_of(s_->stockCounts, [&](const StockCount &c) { return c.at >= from && barCount(c); }))
            for (auto it = s_->stockCounts.rbegin(); it != s_->stockCounts.rend(); ++it)
                if (barCount(*it)) {
                    from = it->at;
                    break;
                }
        return barVarianceReport(from, now() + 1, ctx);
    }
    if (id == u"tips")
        return tipsReport(allTipShares(), ctx);
    if (id == u"hourly")
        return hourlySales(s_->closedToday, ctx, [this](const Check &c) { return checkProfit(c); });
    if (id == u"categories")
        return categorySales(s_->closedToday, s_->menu, ctx);
    if (id == u"gp")
        return gpReport(s_->closedToday, ctx);
    if (id == u"foodcost")
        return foodCostReport(s_->closedToday, ctx);
    if (id == u"engineering")
        return menuEngineeringReport(s_->closedToday, ctx);
    if (id == u"turns")
        return tableTurns(s_->closedToday, ctx);
    if (id == u"customers")
        return customersReport(s_->closedToday, ctx);
    if (id == u"royalty" || id == u"accounting")
        return rangeCapableReport(id, s_->closedToday, ctx);
    if (id == u"kitchen") {
        std::vector<const Check *> checks;
        for (const Check &c : s_->closedToday)
            checks.push_back(&c);
        for (const auto &[cid, c] : s_->open)
            if (!c.training)
                checks.push_back(&c);
        return kitchenReport(checks, s_->settings.kitchenLateMinutes, ctx);
    }
    if (id == u"accounts")
        return accountsReport(s_->giftCards, s_->customers, s_->day.openedAt, ctx);
    if (id.startsWith(u"gc_"))
        return giftCardsSubReport(ss(id), s_->giftCards, s_->closedToday, 0, 0, ctx, can(u"manager"_s));
    if (id == u"audit" || id == u"exceptions" || id == u"losswatch") {
        std::vector<const Check *> checks;
        for (const Check &c : s_->closedToday)
            checks.push_back(&c);
        for (const auto &[id, c] : s_->open)
            if (!c.training)
                checks.push_back(&c);
        for (const Check &c : s_->cancelledToday)   // Cancel Sale: not sales, but exceptions
            checks.push_back(&c);
        if (id == u"losswatch")
            return lossWatchReport(checks, s_->drawers, ctx);
        return id == u"audit" ? auditReport(checks, ctx) : exceptionsReport(checks, s_->drawers, ctx);
    }
    if (id == u"deposit") {
        std::vector<const Check *> open;
        for (const auto &[cid, c] : s_->open)
            if (!c.training)
                open.push_back(&c);
        return depositReport(s_->drawers, s_->closedToday, open, ctx, s_->refundsToday);
    }
    Report r = salesSummary(s_->closedToday, ctx, &s_->refundsToday);
    // Who worked (owner 2027-01-02): not a shift of the day before, still on after its End of Day.
    std::vector<TimePunch> mine;
    std::ranges::copy_if(s_->punches, std::back_inserter(mine), [this](const TimePunch &p) { return p.clockIn >= s_->day.openedAt; });
    core::addTimePunches(r, mine, s_->employees, ctx, true);
    return r;
}

QStringList PosService::endOfDayReportIds()
{
    return kReportIds;
}

Report PosService::timeClockReport(const QString &id, std::int64_t from, std::int64_t to,
                                   const std::vector<TimePunch> &punches, bool paper) const
{
    TimeClockOptions o;
    o.from = from;
    o.to = to;
    o.employeeId = reportFilter(id);
    o.paper = paper;
    o.words = [](const std::string &english) { return ss(i18n::phrase(i18n::current(), qs(english))); };
    return core::timeClockReport(punches, s_->employees, reportContext({}), o);
}

// --- reports over a range ---------------------------------------------------------

namespace {
const QStringList kRangeReports = {u"sales"_s, u"items"_s, u"categories"_s, u"hourly"_s, u"servers"_s,
                                   u"kitchen"_s, u"audit"_s, u"foodcost"_s, u"engineering"_s, u"turns"_s, u"exceptions"_s, u"losswatch"_s, u"customers"_s,
                                   u"royalty"_s, u"accounting"_s, u"accounts"_s, u"gc_activated"_s, u"gc_balances"_s, u"gc_inactive"_s, u"gc_tx"_s,
                                   u"employee_items"_s, u"buydowns"_s, u"gp"_s};
// Over a range: the report's own id, without a filter ("employee_items|cohiba" -> "employee_items").
bool rangeCapable(const QString &id) { return kRangeReports.contains(id.section(u'|', 0, 0)); }
} // namespace

Report PosService::rangeCapableReport(const QString &id, const std::vector<Check> &closed, const ReportContext &ctx,
                                      const std::vector<Refund> *refunds, const std::vector<DrawerSession> *drawers) const
{
    std::vector<const Check *> ptrs;
    for (const Check &c : closed)
        ptrs.push_back(&c);
    if (id == u"items")
        return itemSales(closed, s_->menu, ctx);
    if (isEmployeeItems(id))
        return employeeItemSales(closed, s_->menu, s_->categories(), reportFilter(id), ctx);
    if (isBuydowns(id))
        return buydownsReport(closed, s_->settings.buydowns, s_->menu, ctx, reportFilter(id));
    if (id == u"categories")
        return categorySales(closed, s_->menu, ctx);
    if (id == u"gp")
        return gpReport(closed, ctx);
    if (id == u"hourly")
        return hourlySales(closed, ctx, [this](const Check &c) { return checkProfit(c); });
    if (id == u"servers")
        return serverSales(closed, ctx);
    if (id == u"drivers")
        return driverReport(closed, ctx);
    if (id == u"kitchen")
        return kitchenReport(ptrs, s_->settings.kitchenLateMinutes, ctx);
    if (id == u"audit")
        return auditReport(ptrs, ctx);
    if (id == u"exceptions")   // (no sales: the drawers of those days, when read)
        return exceptionsReport(ptrs, drawers ? *drawers : std::vector<DrawerSession>{}, ctx);
    if (id == u"losswatch")
        return lossWatchReport(ptrs, drawers ? *drawers : std::vector<DrawerSession>{}, ctx);
    if (id == u"foodcost")
        return foodCostReport(closed, ctx);
    if (id == u"engineering")
        return menuEngineeringReport(closed, ctx);
    if (id == u"turns")
        return tableTurns(closed, ctx);
    if (id == u"customers")
        return customersReport(closed, ctx);
    if (id == u"accounts")
        return accountsReport(s_->giftCards, s_->customers, 0, ctx);
    if (id.startsWith(u"gc_")) {
        std::int64_t minAt = 0, maxAt = 0;
        for (const Check &c : closed) {
            if (c.closedAt > 0 && (minAt == 0 || c.closedAt < minAt)) minAt = c.closedAt;
            if (c.closedAt > maxAt) maxAt = c.closedAt;
        }
        return giftCardsSubReport(ss(id), s_->giftCards, closed, minAt, maxAt, ctx, can(u"manager"_s));
    }
    if (id == u"royalty")
        return royaltyReport(closed, ctx);
    if (id == u"accounting") {
        std::map<std::string, std::string> familyOf;
        for (const MenuItem &m : s_->menu)
            familyOf[m.id] = m.family;
        return accountingReport(closed, familyOf, ctx);
    }
    return salesSummary(closed, ctx, refunds);
}

bool PosService::requestRangeReport(const QString &id, const QString &period, const QString &fromText,
                                    const QString &toText, bool compare)
{
    if (!require(perm::Manager, tr("Reports")))
        return false;
    const QDate today = QDateTime::fromMSecsSinceEpoch(now()).date();
    QDate from, to = today;
    if (period == u"week") {
        from = today.addDays(-((today.dayOfWeek() % 7 - s_->settings.weekStartsOn + 7) % 7));
    } else if (period == u"lastWeek") {
        to = today.addDays(-((today.dayOfWeek() % 7 - s_->settings.weekStartsOn + 7) % 7) - 1);
        from = to.addDays(-6);
    } else if (period == u"month") {
        from = QDate(today.year(), today.month(), 1);
    } else if (period == u"lastMonth") {
        from = QDate(today.year(), today.month(), 1).addMonths(-1);
        to = QDate(today.year(), today.month(), 1).addDays(-1);
    } else if (period == u"year") {
        from = QDate(today.year(), 1, 1);
    } else {
        from = QDate::fromString(fromText.trimmed(), u"yyyy-MM-dd"_s);
        to = QDate::fromString(toText.trimmed(), u"yyyy-MM-dd"_s);
        if (!from.isValid() || !to.isValid())
            return fail(tr("Dates are written like 2026-09-01."));
        if (to < from)
            std::swap(from, to);
        if (from.daysTo(to) > 366)
            return fail(tr("Choose at most a year at a time."));
    }
    const auto startOf = [](QDate d) { return QDateTime(d, QTime(0, 0)).toMSecsSinceEpoch(); };
    const QString label = from == to ? i18n::locale().toString(from, u"ddd MMM d, yyyy"_s)
                                     : tr("%1 - %2").arg(i18n::locale().toString(from, u"MMM d"_s),
                                                         i18n::locale().toString(to, u"MMM d, yyyy"_s));
    const QString beforeLabel = from.addYears(-1).year() == to.addYears(-1).year()
                                    ? QString::number(from.year() - 1) : tr("A year before");
    const std::int64_t a = startOf(from), b = startOf(to.addDays(1));
    const std::int64_t a0 = startOf(from.addYears(-1)), b0 = startOf(to.addDays(1).addYears(-1));

    const int request = ++rangeRequest_;
    // The days read, too: the screen's From and To show the very days the report is for.
    rangeReport_ = {{u"loading"_s, true}, {u"id"_s, id}, {u"period"_s, period}, {u"label"_s, label},
                    {u"from"_s, from.toString(u"yyyy-MM-dd"_s)}, {u"to"_s, to.toString(u"yyyy-MM-dd"_s)}};
    emit sessionChanged();

    // The bar's bottle and keg variance: from the counts and kegs kept here.
    if (id == u"retailpurchases" || id == u"retailcostdiffs") {   // kept here, by the invoices' dates
        const ReportContext ctx = reportContext(label);
        QVariantMap out = rangeReport_;
        out.insert(u"loading"_s, false);
        out.insert(u"report"_s, toVariant(id == u"retailpurchases" ? retailPurchasesReport(a, b, ctx) : retailCostDiffsReport(a, b, ctx)));
        rangeReport_ = out;
        emit sessionChanged();
        return true;
    }
    if (id == u"transfers") {   // kept here, by date
        const ReportContext ctx = reportContext(label);
        QVariantMap out = rangeReport_;
        out.insert(u"loading"_s, false);
        out.insert(u"report"_s, toVariant(transfersReport(a, b, ctx)));
        rangeReport_ = out;
        emit sessionChanged();
        return true;
    }
    if (id == u"barvariance" || id == u"kegs") {
        const ReportContext ctx = reportContext(label);
        QVariantMap out = rangeReport_;
        out.insert(u"loading"_s, false);
        out.insert(u"report"_s, toVariant(id == u"kegs" ? kegReport(a, b, ctx) : barVarianceReport(a, b, ctx)));
        rangeReport_ = out;
        emit sessionChanged();
        return true;
    }
    // Time Clock: the punches clocked in on these days - those in memory (today's, the last week's,
    // Time Punches' month, as a manager may just have fixed them), then the rest from the store.
    // Sales Summary lists who worked as well.
    std::vector<TimePunch> known;
    std::set<std::int64_t> ids;
    if (isTimeClock(id) || id == u"sales")
        for (const std::vector<TimePunch> *list : {&s_->punches, &s_->earlierPunches, &s_->olderPunches})
            for (const TimePunch &p : *list)
                if (p.clockIn >= a && p.clockIn < b && ids.insert(p.id).second)
                    known.push_back(p);
    auto punchHistory = isTimeClock(id) || id == u"sales" ? s_->punchHistory : nullptr;
    if (isTimeClock(id)) {
        QPointer<PosService> self(this);
        QThreadPool::globalInstance()->start([=, known = std::move(known), ids = std::move(ids)]() mutable {
            if (punchHistory)
                for (TimePunch &p : punchHistory(a, b))
                    if (ids.insert(p.id).second)
                        known.push_back(std::move(p));
            QMetaObject::invokeMethod(self, [self, request, id, a, b, known = std::move(known)] {
                if (!self || request != self->rangeRequest_)
                    return;   // a newer request replaced it
                self->timeClockPaper_ = self->timeClockReport(id, a, b, known, true);
                QVariantMap out = self->rangeReport_;
                out.insert(u"loading"_s, false);
                out.insert(u"report"_s, toVariant(self->timeClockReport(id, a, b, known, false)));
                self->rangeReport_ = out;
                emit self->sessionChanged();
            }, Qt::QueuedConnection);
        });
        return true;
    }

    // Responsible Service: the audit file's entries on these days (no checks to read).
    if (id == u"service") {
        QVariantMap out = rangeReport_;
        out.insert(u"loading"_s, false);
        out.insert(u"report"_s, toVariant(serviceReport(a, b, label)));
        rangeReport_ = out;
        emit sessionChanged();
        return true;
    }

    // Read the checks away from the screen, then build here.
    auto history = s_->history;
    auto refundHistory = s_->refundHistory;
    // No sales: the drawers of those days (today's in memory may not be written yet).
    const bool needDrawers = id == u"exceptions" || id == u"losswatch";
    auto drawerHistory = needDrawers ? s_->drawerHistory : nullptr;
    // Cancel Sales: not sales, but exceptions (as on today's report).
    auto cancelledHistory = needDrawers ? s_->cancelledHistory : nullptr;
    std::vector<Check> cancelledNow;
    if (needDrawers)
        for (const Check &c : s_->cancelledToday)
            if (c.closedAt >= a && c.closedAt < b)
                cancelledNow.push_back(c);
    std::vector<DrawerSession> drawersNow;
    if (needDrawers)
        for (const DrawerSession &d : s_->drawers)
            if (d.openedAt >= a && d.openedAt < b)
                drawersNow.push_back(d);
    std::vector<Check> today_ = s_->closedToday;
    std::vector<Refund> refundsToday = s_->refundsToday;
    QPointer<PosService> self(this);
    QThreadPool::globalInstance()->start([=, today_ = std::move(today_), refundsToday = std::move(refundsToday),
                                          drawersNow = std::move(drawersNow), cancelledNow = std::move(cancelledNow),
                                          known = std::move(known), ids = std::move(ids)]() mutable {
        if (punchHistory)
            for (TimePunch &p : punchHistory(a, b))
                if (ids.insert(p.id).second)
                    known.push_back(std::move(p));
        std::vector<Check> now = history ? history(a, b) : std::vector<Check>{};
        {
            std::vector<Check> cancels = cancelledHistory ? cancelledHistory(a, b) : std::vector<Check>{};
            for (Check &c : cancelledNow)
                if (std::ranges::none_of(cancels, [&](const Check &x) { return x.id == c.id; }))
                    cancels.push_back(std::move(c));
            for (Check &c : cancels)
                now.push_back(std::move(c));
        }
        std::vector<DrawerSession> drawers = drawerHistory ? drawerHistory(a, b) : std::vector<DrawerSession>{};
        for (DrawerSession &d : drawersNow) {
            const auto it = std::ranges::find_if(drawers, [&](const DrawerSession &x) { return x.id == d.id; });
            if (it == drawers.end())
                drawers.push_back(std::move(d));
            else
                *it = std::move(d);   // (the newer, in memory)
        }
        std::vector<Check> before = history && compare ? history(a0, b0) : std::vector<Check>{};
        // Refunds by when they were made (today's may not be written yet).
        std::vector<Refund> refundsNow = refundHistory ? refundHistory(a, b) : std::vector<Refund>{};
        std::vector<Refund> refundsBefore = refundHistory && compare ? refundHistory(a0, b0) : std::vector<Refund>{};
        for (const Refund &r : refundsToday)
            if (r.at >= a && r.at < b && std::ranges::none_of(refundsNow, [&](const Refund &x) { return x.id == r.id; }))
                refundsNow.push_back(r);
        // Today's closed checks may not be written yet: the ones in memory count.
        for (Check &c : today_) {
            if (c.closedAt >= a && c.closedAt < b
                && std::ranges::none_of(now, [&](const Check &x) { return x.id == c.id; }))
                now.push_back(std::move(c));
        }
        const bool byDate = bool(refundHistory) || !refundsNow.empty();
        QMetaObject::invokeMethod(self, [self, request, id, label, beforeLabel, compare, now = std::move(now),
                                         drawers = std::move(drawers), known = std::move(known), oneDay = from == to,
                                         before = std::move(before), refundsNow = std::move(refundsNow),
                                         refundsBefore = std::move(refundsBefore), byDate] {
            if (!self || request != self->rangeRequest_)
                return;   // a newer request replaced it
            ReportContext ctx = self->reportContext(label);
            ctx.refunds = byDate ? &refundsNow : nullptr;
            Report r = self->rangeCapableReport(rangeCapable(id) ? id : u"sales"_s, now, ctx,
                                                byDate ? &refundsNow : nullptr, &drawers);
            if (!rangeCapable(id))
                r.note(tr("That report is one day at a time (pick Day). Showing sales.").toStdString());
            if (compare) {
                ReportContext was = self->reportContext(beforeLabel);
                was.refunds = byDate ? &refundsBefore : nullptr;
                r = compareReports(r, self->rangeCapableReport(rangeCapable(id) ? id : u"sales"_s, before, was,
                                                               byDate ? &refundsBefore : nullptr),
                                   beforeLabel.toStdString());
            }
            if (id == u"sales" && !compare)   // one day: each shift; longer: each person's hours (Time Clock has them all)
                core::addTimePunches(r, known, self->s_->employees, self->reportContext(label), oneDay);
            QVariantMap out = self->rangeReport_;
            out.insert(u"loading"_s, false);
            out.insert(u"report"_s, toVariant(r));
            out.insert(u"checks"_s, int(now.size()));
            self->rangeReport_ = out;
            emit self->sessionChanged();
        }, Qt::QueuedConnection);
    });
    return true;
}

QVariantMap PosService::reportVariant(const Report &r) const
{
    return toVariant(r);
}

QVariantMap PosService::report(const QString &id, qint64 dayId)
{
    if (dayId == 0 || dayId == s_->day.id)
        return toVariant(buildReport(id));
    if (id == u"service")   // read from the audit file for that day's hours, not saved at End of Day
        for (const PastDay &p : s_->pastDays)
            if (p.day.id == dayId)
                return toVariant(serviceReport(p.day.openedAt, p.day.closedAt ? p.day.closedAt : now() + 1, dayLabel(p.day)));
    if (id == u"eod")   // a closed day's: from the reports saved that night
        for (const PastDay &p : s_->pastDays)
            if (p.day.id == dayId)
                return toVariant(endOfDaySummary([&p](const QString &one) {
                    const QJsonObject stored = p.reports.value(one).toObject();
                    return stored.isEmpty() ? Report{} : reportFromJson(stored);
                }));
    for (const PastDay &p : s_->pastDays) {
        if (p.day.id == dayId) {
            // A closed day's reports were saved at End of Day, unfiltered.
            const QJsonObject stored = p.reports.value(isEmployeeItems(id) ? u"employee_items"_s
                                                       : isTimeClock(id) ? u"timeclock"_s
                                                       : isBuydowns(id) ? u"buydowns"_s : id).toObject();
            if (stored.isEmpty())
                return {{u"title"_s, tr("No report")}, {u"rows"_s, QVariantList()}};
            Report r = reportFromJson(stored);
            if (!reportFilter(id).empty())
                r.rows.insert(r.rows.begin(), ReportRow{ReportRow::Kind::Note,
                    {(isTimeClock(id) ? tr("A past day shows everyone; for one person, pick Dates… (that day to that day).")
                                      : tr("A past day shows every item; to filter, pick Dates… (that day to that day)."))
                         .toStdString()}});
            return toVariant(r);
        }
    }
    return {{u"title"_s, tr("No such day")}, {u"rows"_s, QVariantList()}};
}

bool PosService::printReport(const QString &id, qint64 dayId, int sides)
{
    if (!require(perm::Manager, tr("Printing reports")))
        return false;
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    Report r;
    if (id == u"forecast") {   // the one last shown
        if (forecast_.rows.empty())
            return fail(tr("Show the forecast first."));
        r = forecast_;
    } else if (isTimeClock(id) && dayId < 0) {   // the days last shown (Last Week, Dates…)
        if (timeClockPaper_.rows.empty())
            return fail(tr("Show the report first."));
        r = timeClockPaper_;
    } else if (isTimeClock(id) && (dayId == 0 || dayId == s_->day.id)) {   // today, two lines a punch
        const QDate today = QDateTime::fromMSecsSinceEpoch(now()).date();
        r = timeClockReport(id, startOfDay(today), startOfDay(today.addDays(1)), s_->punches, true);
    } else if (dayId == 0 || dayId == s_->day.id) {
        r = buildReport(id);
    } else if (id == u"service") {
        for (const PastDay &p : s_->pastDays)
            if (p.day.id == dayId)
                r = serviceReport(p.day.openedAt, p.day.closedAt ? p.day.closedAt : now() + 1, dayLabel(p.day));
    } else {
        for (const PastDay &p : s_->pastDays) {
            if (p.day.id == dayId)
                r = reportFromJson(p.reports.value(isTimeClock(id) ? u"timeclock"_s : id).toObject());
        }
    }
    // A full-page printer for reports (Store Settings > End of Day report: Reports print on).
    if (const PrinterConfig *page = s_->settings.printer(s_->settings.reportPrinter); page && page->effectiveFormat() == "pdf") {
        QByteArray pdf;
        if (id == u"eod" && dayId != 0 && dayId != s_->day.id)
            pdf = archivedEndOfDayPdf(dayId);   // that night's, cover sheet and all
        if (pdf.isEmpty()) {
            std::vector<Report> pages;
            if (id == u"eod" && (dayId == 0 || dayId == s_->day.id))
                for (const QString &each : endOfDaySummaryIds(s_->settings.eodReports))
                    pages.push_back(buildReport(each));
            else
                pages.push_back(r);
            pdf = s_->printer->endOfDayPdf(s_->settings, pages, {}, dayId ? dayId : s_->day.id,
                                           dayBegan());
        }
        if (pdf.isEmpty())
            return fail(tr("The report couldn't be made into pages."));
        s_->printer->printPdf(s_->settings, pdf, qs(r.title), page->id,
                                sides ? sides : id == u"eod" ? 2 : 0);   // End of Day: both sides (owner 2026-12-22)
        emit notice(tr("Printing %1 on %2").arg(qs(r.title), qs(page->name)));
        return true;
    }
    s_->printer->printReport(s_->settings, r, receiptPrinter());
    emit notice(tr("Printing %1").arg(qs(r.title)));
    return true;
}

QVariantMap PosService::reportPrinterInfo(bool archive) const
{
    const PrinterConfig *page = nullptr;
    if (archive) {   // as printEodArchive picks it
        for (const PrinterConfig &p : s_->settings.printers)
            if (!page && p.effectiveFormat() == "pdf")
                page = &p;
    } else {
        page = s_->settings.printer(s_->settings.reportPrinter);
    }
    const bool full = page && page->effectiveFormat() == "pdf";
    return {{u"fullPage"_s, full}, {u"name"_s, full ? qs(page->name) : QString()}};
}

bool PosService::printPdfPages(const QString &base64, const QString &title, int sides)
{
    if (!require(perm::Manager, tr("Printing reports")))
        return false;
    const QByteArray pdf = QByteArray::fromBase64(base64.toLatin1());
    if (!pdf.startsWith("%PDF") || pdf.size() > 20 * 1024 * 1024)
        return fail(tr("The report couldn't be made into pages."));
    const PrinterConfig *page = s_->settings.printer(s_->settings.reportPrinter);
    if (!s_->printer || !page || page->effectiveFormat() != "pdf")
        return fail(tr("Choose a full-page printer first: Store Settings > End of Day report > Reports print on."));
    s_->printer->printPdf(s_->settings, pdf, title, page->id, sides);
    emit notice(tr("Printing %1 on %2").arg(title, qs(page->name)));
    return true;
}

} // namespace vt::app
