// PosService: Manager -> Dashboard. Today so far at a glance: sales against
// the same day last week (by this time), labor cost, open checks, kitchen
// times, who's on the clock, the best sellers and what's running low.

#include "app/pos_json.hh"
#include "app/i18n.hh"
#include "app/pos_service.hh"
#include "app/slow_log.hh"

#include <QDateTime>
#include <QElapsedTimer>
#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <map>
#include <optional>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

namespace {

constexpr std::int64_t kHour = 3'600'000;

QString clock(std::int64_t ms)
{
    return i18n::timeText(QDateTime::fromMSecsSinceEpoch(ms).time());
}

} // namespace

QVariantMap PosService::dashboardNow() const
{
    if (!user() || !user()->can(perm::Manager))
        return {};
    const std::int64_t t = now();
    const PosSettings &st = s_->settings;

    // Sales: today's closed checks (not practice).
    Money net;
    int checks = 0, guests = 0;
    for (const Check &c : s_->closedToday) {
        if (c.training)
            continue;
        net += c.totals(st.tax).subtotal;
        ++checks;
        guests += c.guests;
    }
    net -= refundedSalesToday();
    // The same weekday last week, up to this time of day.
    const QDateTime nowDt = QDateTime::fromMSecsSinceEpoch(t);
    const QDateTime weekAgo = nowDt.addDays(-7);
    if (s_->history && (lastWeekChecks_ < 0 || t - lastWeekAt_ > 5 * 60'000)) {
        lastWeekNet_ = Money();
        lastWeekChecks_ = 0;
        for (const Check &c : s_->history(QDateTime(weekAgo.date().startOfDay()).toMSecsSinceEpoch(),
                                          weekAgo.toMSecsSinceEpoch())) {
            if (c.training)
                continue;
            lastWeekNet_ += c.totals(st.tax).subtotal;
            ++lastWeekChecks_;
        }
        lastWeekAt_ = t;
    }
    QVariantMap sales{{u"net"_s, format(net)}, {u"checks"_s, checks}, {u"guests"_s, guests},
                      {u"average"_s, checks ? format(Money::fromCents(net.cents() / checks)) : format(Money())},
                      {u"lastWeekDay"_s, i18n::locale().toString(weekAgo.date(), u"ddd MMM d"_s)}};
    if (lastWeekChecks_ >= 0 && s_->history) {
        sales.insert(u"lastWeek"_s, format(lastWeekNet_));
        if (lastWeekNet_.cents() > 0)
            sales.insert(u"change"_s, int(std::lround(100.0 * double(net.cents() - lastWeekNet_.cents())
                                                      / double(lastWeekNet_.cents()))));
    }

    // Labor: today's shifts at the pay they were clocked in at; who's on now.
    double laborCents = 0;
    QVariantList onClock;
    for (const TimePunch &p : s_->punches) {
        laborCents += double(p.workedMs(t, st.paidBreaks)) / double(kHour) * double(p.rate.cents());
        if (p.open()) {
            const Employee *e = s_->employee(p.employeeId);
            const QVariantMap ot = overtimeFor(p.employeeId);
            onClock.append(QVariantMap{{u"name"_s, e ? qs(e->name) : qs(p.employeeId)},
                                       {u"job"_s, roleName(qs(p.job))}, {u"since"_s, clock(p.clockIn)},
                                       {u"onBreak"_s, p.onBreak()}, {u"overTwelve"_s, t - p.clockIn > 12 * kHour},
                                       {u"overtime"_s, ot.value(u"state"_s)}, {u"overtimeLeft"_s, ot.value(u"left"_s)}});
        }
    }
    const Money labor = Money::fromCents(std::llround(laborCents));
    QVariantMap laborInfo{{u"cost"_s, format(labor)}, {u"onClock"_s, onClock}};
    if (net.cents() > 0)
        laborInfo.insert(u"percent"_s, int(std::lround(100.0 * double(labor.cents()) / double(net.cents()))));

    // Open checks and what's still due on them.
    Money due;
    int open = 0;
    for (const auto &[id, c] : s_->open) {
        if (c.training)
            continue;
        ++open;
        due += c.totals(st.tax).balance;
    }

    // Kitchen: how long items took today (sent to made), and what's waiting.
    std::int64_t madeMs = 0;
    int made = 0, waiting = 0;
    std::int64_t oldestWait = 0;
    const auto kitchen = [&](const Check &c) {
        for (const OrderLine &l : c.lines) {
            if (!l.sent || l.voided || !l.forKitchen() || l.sentAt <= 0)
                continue;
            if (l.made && l.madeAt > l.sentAt) {
                madeMs += l.madeAt - l.sentAt;
                ++made;
            } else if (!l.made && !c.held(l)) {
                ++waiting;
                oldestWait = std::max(oldestWait, t - l.sentAt);
            }
        }
    };
    for (const Check &c : s_->closedToday)
        kitchen(c);
    for (const auto &[id, c] : s_->open)
        kitchen(c);
    QVariantMap kitchenInfo{{u"waiting"_s, waiting}, {u"oldestMinutes"_s, int(oldestWait / 60'000)}};
    if (made > 0)
        kitchenInfo.insert(u"averageMinutes"_s, i18n::locale().toString(double(madeMs) / made / 60'000.0, 'f', 1));

    // Best sellers today (how many of each).
    std::map<std::string, int> sold;
    const auto count = [&](const Check &c) {
        if (c.training)
            return;
        for (const OrderLine &l : c.lines)
            if (!l.isComment() && !l.voided && !l.isGiftCard())
                sold[l.itemId] += l.counted();
    };
    for (const Check &c : s_->closedToday)
        count(c);
    for (const auto &[id, c] : s_->open)
        count(c);
    std::vector<std::pair<int, std::string>> ranked;
    for (const auto &[id, n] : sold)
        ranked.emplace_back(n, id);
    std::ranges::stable_sort(ranked, [](const auto &a, const auto &b) { return a.first > b.first; });
    QVariantList top;
    for (const auto &[n, id] : ranked) {
        if (top.size() >= 5)
            break;
        const MenuItem *m = findItem(qs(id));
        top.append(QVariantMap{{u"name"_s, m ? qs(m->name) : qs(id)}, {u"count"_s, n}});
    }

    // Running low, and what's sold out.
    QVariantList low, out;
    for (const Ingredient &g : s_->ingredients)
        if (g.low())
            low.append(QVariantMap{{u"name"_s, qs(g.name)},
                                   {u"left"_s, i18n::locale().toString(std::max(0.0, g.onHand), 'g', 4) + u' ' + qs(g.unit)},
                                   {u"out"_s, g.onHand <= 0}});
    for (const MenuItem &m : s_->menu)
        if (!m.available && !m.isModifier)
            out.append(qs(m.name));

    return {{u"sales"_s, sales}, {u"labor"_s, laborInfo},
            {u"open"_s, QVariantMap{{u"count"_s, open}, {u"due"_s, format(due)}}},
            {u"kitchen"_s, kitchenInfo}, {u"top"_s, top}, {u"low"_s, low}, {u"soldOut"_s, out},
            {u"requestsWaiting"_s, requestsWaiting()}, {u"at"_s, clock(t)}};
}

// --- opening and closing checklists ------------------------------------------------

// The Opening list starts with tasks that record something (owner 2026-12-21, for the End of Day cover sheet):
// today's weather (when the store has a cover sheet) and each humidor's Humidity and TDS (required before the
// first sale). Then the store's own tasks. Each: {task (what a tick names: "weather", "humidor:Danbury", or the
// task's own words), label (shown, in the screen's language), kind ("", "weather", "humidor"), humidor}.
std::vector<PosService::ChecklistTask> PosService::checklistTasks(const QString &list) const
{
    const PosSettings &st = s_->settings;
    std::vector<ChecklistTask> out;
    if (list == u"opening") {
        if (!st.coverName.empty())
            out.push_back({"weather", tr("Today's weather").toStdString(), "weather", {}});
        for (const QString &h : humidorNames())
            out.push_back({"humidor:" + h.toStdString(), tr("Humidity and TDS: %1").arg(h).toStdString(), "humidor",
                           h.toStdString()});
    }
    for (const std::string &t : list == u"opening" ? st.openingChecklist : st.closingChecklist)
        out.push_back({t, t, {}, {}});
    return out;
}

QStringList PosService::humidorNames() const
{
    QStringList out;
    for (const QString &line : qs(s_->settings.humidors).split(u'\n'))
        if (const QString n = line.trimmed(); !n.isEmpty())
            out << n;
    return out;
}

const PosSettings::ChecklistTick *PosService::checklistTick(const QString &list, const std::string &task) const
{
    const PosSettings &st = s_->settings;
    if (st.checklistDayId != s_->day.id)
        return nullptr;
    for (const PosSettings::ChecklistTick &t : st.checklistTicks)
        if (qs(t.list) == list && t.task == task)
            return &t;
    return nullptr;
}

// Humidors with no reading yet today (asked before the first sale).
QStringList PosService::humidorsToRead() const
{
    QStringList out;
    for (const ChecklistTask &t : checklistTasks(u"opening"_s))
        if (t.kind == "humidor" && !checklistTick(u"opening"_s, t.task))
            out << qs(t.humidor);
    return out;
}

QVariantMap PosService::checklistsNow() const
{
    QVariantMap out;
    for (const QString &name : {u"opening"_s, u"closing"_s}) {
        QVariantList list;
        int done = 0;
        for (const ChecklistTask &task : checklistTasks(name)) {
            const PosSettings::ChecklistTick *tick = checklistTick(name, task.task);
            done += tick ? 1 : 0;
            QVariantMap row{{u"task"_s, qs(task.label)}, {u"done"_s, tick != nullptr},
                            {u"by"_s, tick ? qs(tick->by) : QString()}, {u"at"_s, tick ? clock(tick->at) : QString()},
                            {u"kind"_s, qs(task.kind)}, {u"value"_s, tick ? qs(tick->value) : QString()}};
            if (task.kind == "weather")
                row.insert(u"suggest"_s, qs(s_->weatherNow));   // the internet's, to confirm or change
            if (task.kind == "humidor") {
                row.insert(u"humidor"_s, qs(task.humidor));
                const QStringList v = tick ? qs(tick->value).split(u'|') : QStringList{};
                row.insert(u"humidity"_s, v.value(0));
                row.insert(u"tds"_s, v.value(1));
            }
            list.append(row);
        }
        out.insert(name, list);
        out.insert(name + u"Done"_s, done);
    }
    return out;
}

bool PosService::tickChecklist(const QString &list, int index)
{
    if (!user())
        return fail(tr("Log in first."));
    const std::vector<ChecklistTask> tasks = checklistTasks(list);
    if ((list != u"opening" && list != u"closing") || index < 0 || index >= int(tasks.size()))
        return fail(tr("There is no such task."));
    if (!tasks[index].kind.empty() && !checklistTick(list, tasks[index].task))
        return fail(tr("Type it in first."));
    return setChecklistTick(list, tasks[index].task, std::nullopt);
}

// A task that records something: the weather, or "humidity|tds". Empty: not done after all.
bool PosService::tickChecklistValue(const QString &list, int index, const QString &value)
{
    if (!user())
        return fail(tr("Log in first."));
    const std::vector<ChecklistTask> tasks = checklistTasks(list);
    if ((list != u"opening" && list != u"closing") || index < 0 || index >= int(tasks.size()))
        return fail(tr("There is no such task."));
    const ChecklistTask &task = tasks[index];
    const QString v = value.trimmed();
    if (task.kind == "humidor" && !v.isEmpty() && !humidorReading(v))
        return fail(tr("Type the humidity (a percent, such as 69) and the TDS (3 digits, such as 245 or 085)."));
    return setChecklistTick(list, task.task, v.left(80).toStdString());
}

// "69|245" (or "69%|245"): humidity 0-100, TDS 3 whole digits. The tick keeps it as typed, without the %.
bool PosService::humidorReading(const QString &value)
{
    const QStringList v = value.split(u'|');
    if (v.size() != 2)
        return false;
    bool okH = false;
    QString h = v[0].trimmed();
    h.remove(u'%');
    const double humidity = h.toDouble(&okH);
    // TDS: 3 digits, 000 to 999 (owner 2026-12-21).
    static const QRegularExpression tds(u"^[0-9]{3}$"_s);
    return okH && humidity >= 0 && humidity <= 100 && tds.match(v[1].trimmed()).hasMatch();
}

// The morning's readings from the Open the store sheet: [{humidor, humidity, tds}], every humidor asked.
bool PosService::saveHumidorReadings(const QVariantList &readings)
{
    if (!user())
        return fail(tr("Log in first."));
    const std::vector<ChecklistTask> tasks = checklistTasks(u"opening"_s);
    std::vector<std::pair<std::string, std::string>> ticks;
    for (const QString &h : humidorsToRead()) {
        QString value;
        for (const QVariant &r : readings) {
            const QVariantMap m = r.toMap();
            if (m.value(u"humidor"_s).toString() == h) {
                QString hum = m.value(u"humidity"_s).toString().trimmed();
                hum.remove(u'%');
                value = hum + u'|' + m.value(u"tds"_s).toString().trimmed();
            }
        }
        if (!humidorReading(value))
            return fail(tr("%1: type the humidity (a percent, such as 69) and the TDS (3 digits, such as 245 or 085).").arg(h));
        for (const ChecklistTask &t : tasks)
            if (t.kind == "humidor" && qs(t.humidor) == h)
                ticks.push_back({t.task, value.toStdString()});
    }
    for (const auto &[task, value] : ticks)
        setChecklistTick(u"opening"_s, task, value);
    return true;
}

namespace {
// "$1,204.50" as money; nothing when it isn't an amount over zero.
std::optional<Money> typedAmount(const QString &text)
{
    QString a = text.trimmed();
    a.remove(u'$');
    a.remove(u',');
    bool ok = false;
    const double value = a.toDouble(&ok);
    if (!ok || !(value > 0) || value > 1'000'000)
        return std::nullopt;
    return Money::fromCents(centsFromDecimal(value));
}
} // namespace

// Separate deposits (owner 2026-12-21): money banked apart from the day's cash — a house-account payment
// received, a cigarette promotion payment. Whoever takes it writes it down then (Cashier Duty, owner
// 2026-12-22; a manager takes one off); the End of Day cover sheet lists
// them with their own total, not in the Cash Deposit. Today's only.
std::vector<PosSettings::SeparateDeposit> &PosService::separateDepositsToday() const
{
    PosSettings &st = s_->settings;
    if (st.separateDepositDayId != s_->day.id) {
        st.separateDeposits.clear();
        st.separateDepositDayId = s_->day.id;
    }
    return st.separateDeposits;
}

bool PosService::addSeparateDeposit(const QString &type, const QString &from, const QString &checkNumber, const QString &amount)
{
    if (!user())
        return fail(tr("Log in first."));
    if (type != u"house" && type != u"promo")
        return fail(tr("Choose House Payment or Cig Promo."));
    if (from.trimmed().isEmpty())
        return fail(tr("Type who it is from."));
    const std::optional<Money> value = typedAmount(amount);
    if (!value)
        return fail(tr("Type the amount, such as 120.00."));
    std::vector<PosSettings::SeparateDeposit> &list = separateDepositsToday();
    std::int64_t id = 1;
    for (const auto &d : list)
        id = std::max(id, d.id + 1);
    list.push_back({id, now(), user()->name, ss(type), ss(from.trimmed().left(60)), ss(checkNumber.trimmed().left(30)),
                    *value});
    s_->saveSettings();
    emit s_->dayChanged();
    return true;
}

bool PosService::removeSeparateDeposit(qint64 id)
{
    if (!require(perm::Manager, tr("Taking off a separate deposit")))
        return false;
    std::vector<PosSettings::SeparateDeposit> &list = separateDepositsToday();
    if (std::erase_if(list, [&](const auto &d) { return d.id == id; }) == 0)
        return fail(tr("That deposit is not on today's list."));
    s_->saveSettings();
    emit s_->dayChanged();
    return true;
}

QVariantList PosService::separateDepositList() const
{
    QVariantList out;
    const PosSettings &st = s_->settings;
    if (st.separateDepositDayId != s_->day.id)
        return out;
    for (const auto &d : st.separateDeposits)
        out.append(QVariantMap{{u"id"_s, qint64(d.id)}, {u"type"_s, qs(d.type)},
                               {u"typeText"_s, d.type == "house" ? tr("House pmt") : tr("Cig promo")},
                               {u"from"_s, qs(d.from)}, {u"checkNumber"_s, qs(d.checkNumber)},
                               {u"amount"_s, format(d.amount)}, {u"by"_s, qs(d.by)}, {u"at"_s, i18n::timeText(QDateTime::fromMSecsSinceEpoch(d.at).time())}});
    return out;
}

// Deliveries written down as they come in (owner 2026-12-22), for the cover sheet's list. Only the list: nothing
// goes on hand. Paid in cash, the money comes out of this drawer as a Pay Out does (a manager's PIN, when the store asks for one), once.
bool PosService::logDelivery(const QString &vendor, const QString &invoice, const QString &amount, const QString &paid)
{
    if (!user())
        return fail(tr("Log in first."));
    if (vendor.trimmed().isEmpty())
        return fail(tr("Type the vendor's name."));
    // A slip without a total: none typed, unless it was paid in cash.
    const std::optional<Money> value = amount.trimmed().isEmpty() && paid != u"cash" ? Money() : typedAmount(amount);
    if (!value)
        return fail(tr("Type the amount, such as 120.00."));
    if (!paid.isEmpty() && paid != u"cash" && paid != u"check")
        return fail(tr("Choose how it was paid."));
    PosSettings &st = s_->settings;
    if (st.deliveryDayId != s_->day.id) {
        st.deliveries.clear();
        st.deliveryDayId = s_->day.id;
    }
    const std::string who = ss(vendor.trimmed().left(60)), number = ss(invoice.trimmed().left(30));
    if (!number.empty())   // Save touched twice, or two people writing down one delivery
        for (const auto &d : st.deliveries)
            if (!d.removed && qs(d.invoice).compare(qs(number), Qt::CaseInsensitive) == 0 && qs(d.vendor).compare(qs(who), Qt::CaseInsensitive) == 0)
                return fail(tr("Invoice #%1 from %2 is already on today's list.").arg(qs(number), qs(who)));
    PosSettings::LoggedDelivery d;
    if (paid == u"cash") {
        if (!require(payoutPermission(), tr("Paying out")))
            return false;
        DrawerSession *drawer = serverBank() ? ensureMyBank() : myDrawer();
        if (!drawer)
            return fail(noDrawerMessage());
        CashMovement m;
        m.id = drawer->nextMovementId++;
        m.kind = CashMovement::Kind::Payout;
        m.amount = *value;
        m.reason = who + (number.empty() ? "" : " #" + number);
        m.category = tr("Deliveries").toStdString();
        m.by = user()->name;
        m.at = now();
        d.drawerId = drawer->id;
        d.movementId = m.id;
        drawer->movements.push_back(m);
        if (s_->sink)
            s_->sink->saveDrawer(*drawer);
        if (s_->printer && !serverBank() && terminalHasDrawer())
            openCashDrawer();
        emit s_->drawerChanged();
    }
    for (const auto &x : st.deliveries)
        d.id = std::max(d.id, x.id);
    ++d.id;
    d.at = now();
    d.by = user()->name;
    d.vendor = who;
    d.invoice = number;
    d.paid = ss(paid);
    d.amount = *value;
    st.deliveries.push_back(d);
    s_->saveSettings();
    emit notice(paid == u"cash" ? tr("Paid out %1").arg(format(*value)) : tr("On today's deliveries: %1").arg(qs(who)));
    emit s_->dayChanged();
    return true;
}

// Taken off the list (a manager). Paid in cash: the money goes back in the same drawer as a Pay In, so both show.
bool PosService::removeDelivery(qint64 id)
{
    PosSettings &st = s_->settings;
    const auto it = std::ranges::find_if(st.deliveries, [&](const auto &d) { return d.id == id && !d.removed; });
    if (st.deliveryDayId != s_->day.id || it == st.deliveries.end())
        return fail(tr("That delivery is not on today's list."));
    if (!require(perm::Manager, tr("Taking off a delivery")))
        return false;
    if (it->movementId != 0) {
        const auto drawer = std::ranges::find_if(s_->drawers, [&](const DrawerSession &s) { return s.id == it->drawerId; });
        if (drawer == s_->drawers.end() || !drawer->open())
            return fail(tr("The drawer that paid it is counted already, so it stays on the list."));
        CashMovement m;
        m.id = drawer->nextMovementId++;
        m.kind = CashMovement::Kind::PaidIn;
        m.amount = it->amount;
        m.reason = tr("Delivery taken off the list: %1").arg(qs(it->vendor)).toStdString();
        m.by = user()->name;
        m.at = now();
        drawer->movements.push_back(m);
        if (s_->sink)
            s_->sink->saveDrawer(*drawer);
        emit s_->drawerChanged();
    }
    it->removed = true;
    s_->saveSettings();
    emit s_->dayChanged();
    return true;
}

QVariantList PosService::deliveryList() const
{
    QVariantList out;
    const PosSettings &st = s_->settings;
    if (st.deliveryDayId != s_->day.id)
        return out;
    for (const auto &d : st.deliveries)
        if (!d.removed)
            out.append(QVariantMap{{u"id"_s, qint64(d.id)}, {u"vendor"_s, qs(d.vendor)}, {u"invoice"_s, qs(d.invoice)},
                                   {u"amount"_s, d.amount.cents() ? format(d.amount) : tr("no total")}, {u"paid"_s, qs(d.paid)},
                                   {u"paidText"_s, d.paid == "cash" ? tr("Cash") : d.paid == "check" ? tr("Check") : tr("Not paid")},
                                   {u"by"_s, qs(d.by)}, {u"at"_s, i18n::timeText(QDateTime::fromMSecsSinceEpoch(d.at).time())}});
    return out;
}

bool PosService::setChecklistTick(const QString &list, const std::string &task, std::optional<std::string> value)
{
    PosSettings &st = s_->settings;
    if (st.checklistDayId != s_->day.id) {   // a new business day: a clean list
        st.checklistTicks.clear();
        st.checklistDayId = s_->day.id;
    }
    const auto it = std::ranges::find_if(st.checklistTicks, [&](const auto &t) { return qs(t.list) == list && t.task == task; });
    const bool had = it != st.checklistTicks.end();
    if (had)
        st.checklistTicks.erase(it);
    // A plain task touched again: not done after all. A value: typed again (empty: not done).
    const bool tick = value ? !value->empty() : !had;
    if (tick)
        st.checklistTicks.push_back({ss(list), task, user()->name, now(), value.value_or(std::string())});
    s_->saveSettings();
    emit s_->dayChanged();
    // Every screen's Open the store looks again: the humidors' popup stayed up after Save, until signing out
    // (owner 2026-12-28).
    emit s_->drawerChanged();
    return true;
}

Report PosService::checklistReport(const ReportContext &ctx) const
{
    Report r;
    r.id = "checklists";
    r.title = "Checklists";
    r.subtitle = ctx.period;
    r.columns = {"Task", "Done by", "At"};
    const QVariantMap lists = checklists();
    for (const auto &[name, title] : {std::pair{u"opening"_s, "Opening"}, std::pair{u"closing"_s, "Closing"}}) {
        const QVariantList tasks = lists.value(name).toList();
        if (tasks.isEmpty())
            continue;
        r.section(title);
        for (const QVariant &v : tasks) {
            const QVariantMap t = v.toMap();
            QString task = t.value(u"task"_s).toString();
            if (t.value(u"kind"_s).toString() == u"humidor" && t.value(u"done"_s).toBool())
                task += u": "_s + t.value(u"humidity"_s).toString() + u"% / "_s + t.value(u"tds"_s).toString();
            else if (!t.value(u"value"_s).toString().isEmpty())
                task += u": "_s + t.value(u"value"_s).toString();
            r.line({ss(task), t.value(u"done"_s).toBool() ? ss(t.value(u"by"_s).toString()) : "NOT DONE",
                    ss(t.value(u"at"_s).toString())});
        }
    }
    if (r.rows.empty())
        r.note("No checklists (Manager -> Settings: Opening / Closing checklist).");
    return r;
}

// What's the same on every screen (in its language), made once while the
// server updates them all.
QVariantList PosService::kitchenTickets() const
{
    return s_->memo(u"kitchenTickets "_s + language(), [this] { return QVariant(kitchenTicketsNow()); }).toList();
}
QVariantList PosService::expoTickets() const
{
    return s_->memo(u"expoTickets "_s + language(), [this] { return QVariant(expoTicketsNow()); }).toList();
}
QVariantMap PosService::dashboard() const
{
    if (!user() || !user()->can(perm::Manager))
        return {};
    return s_->memo(u"dashboard "_s + language(), [this] { return QVariant(dashboardNow()); }).toMap();
}
bool PosService::menuItemsCacheFresh() const
{
    return menuItemsCache_ && menuItemsCachePeriod_ == currentMealPeriod() && menuItemsCacheLanguage_ == language()
           && menuItemsCacheRevision_ == s_->adminRevision && menuItemsCacheSize_ == s_->menu.size();
}

QVariantList PosService::menuItems() const
{
    if (!user())
        return {};
    if (s_->memoOn())   // the server making every screen's update: once for all of them
        return s_->memo(u"menuItems "_s + language(), [this] { return QVariant(menuItemsNow()); }).toList();
    const std::string period = currentMealPeriod();
    const QString lang = language();
    // Also made again when the menu's revision or size moved without a signal reaching this screen.
    if (!menuItemsCacheFresh()) {
        QElapsedTimer t;
        t.start();
        menuItemsCache_ = menuItemsNow();
        if (SlowLog *slow = SlowLog::current())
            slow->addInside(u"menu list"_s, t.nsecsElapsed());
        menuItemsCachePeriod_ = period;
        menuItemsCacheLanguage_ = lang;
        menuItemsCacheRevision_ = s_->adminRevision;
        menuItemsCacheSize_ = s_->menu.size();
    }
    return *menuItemsCache_;
}
QVariantList PosService::orderItems() const
{
    if (!user())
        return {};
    return s_->memo(u"orderItems "_s + language(), [this] { return QVariant(orderItemsNow()); }).toList();
}
QVariantList PosService::menuCategories() const
{
    return s_->memo(u"menuCategories "_s + language(), [this] { return QVariant(menuCategoriesNow()); }).toList();
}
QVariantList PosService::choiceGroups() const
{
    return s_->memo(u"choiceGroups "_s + language(), [this] { return QVariant(choiceGroupsNow()); }).toList();
}

QVariantList PosService::closedChecks() const
{
    if (!can(QString::fromLatin1(perm::Manager)))
        return {};
    return s_->memo(u"closedChecks "_s + language(), [this] { return QVariant(closedChecksNow()); }).toList();
}
QVariantMap PosService::waitlistInfo() const
{
    if (!user())
        return {};
    return s_->memo(u"waitlistInfo "_s + language(), [this] { return QVariant(waitlistInfoNow()); }).toMap();
}
QVariantMap PosService::floor() const
{
    if (!user())
        return {};
    return s_->memo(u"floor "_s + language(), [this] { return QVariant(floorNow()); }).toMap();
}
QVariantMap PosService::stockLeft() const
{
    return s_->memo(u"stockLeft "_s + language(), [this] { return QVariant(stockLeftNow()); }).toMap();
}
QVariantMap PosService::dayInfo() const
{
    return s_->memo(u"dayInfo "_s + language(), [this] { return QVariant(dayInfoNow()); }).toMap();
}
QVariantList PosService::days() const
{
    return s_->memo(u"days "_s + language(), [this] { return QVariant(daysNow()); }).toList();
}
QVariantMap PosService::checklists() const
{
    return s_->memo(u"checklists "_s + language(), [this] { return QVariant(checklistsNow()); }).toMap();
}
QStringList PosService::popularItems() const
{
    return s_->memo(u"popularItems "_s + language(), [this] { return QVariant(popularItemsNow()); }).toStringList();
}

} // namespace vt::app
