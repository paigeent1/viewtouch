#include "app/pos_service.hh"

#include "app/i18n.hh"
#include "app/pos_json.hh"

#include <QDateTime>

#include <algorithm>

// Clock in before selling, clock out after End of Day (owner 2027-01-02; Store Settings > Staff hours). Opening: someone
// runs in late to open and forgets to punch in, so a box is the first thing they get. Closing: who closes is on duty
// until everything reconciles, so they're asked after End of Day, may say Still Working, and the closed day's
// Sales Summary gets their hours when they do clock out.

namespace vt::app {

using namespace Qt::StringLiterals;
using namespace core;

namespace {
constexpr std::int64_t kDay = 24LL * 3'600'000;
} // namespace

bool PosService::mustClockIn() const
{
    const Employee *e = user();
    if (!e || !s_->settings.timeClockAsks || e->noTimeClock || e->training || trainingOn_ || selfOrder_)
        return false;
    if (!scheduleCheck(*e).isEmpty())   // (off the schedule: a manager's business)
        return false;
    return std::ranges::none_of(s_->punches, [&](const TimePunch &p) { return p.employeeId == e->id && p.open(); });
}

// The End of Day before today (0: none yet). Shifts that began before it are of a day already closed.
std::int64_t PosService::lastClose() const
{
    return s_->pastDays.empty() ? 0 : s_->pastDays.front().day.closedAt;
}

std::vector<const TimePunch *> PosService::leftOnClock() const
{
    std::vector<const TimePunch *> out;
    for (const TimePunch &p : s_->punches)
        if (p.open() && p.clockIn < lastClose())
            out.push_back(&p);
    return out;
}

QVariantMap PosService::clockAsk() const
{
    if (!s_->settings.timeClockAsks)
        return {};
    QVariantMap out;
    if (mustClockIn()) {
        const Employee *e = user();
        QVariantList jobs;
        for (const Job &job : e->jobs())
            jobs.append(QVariantMap{{u"role"_s, qs(job.role)}, {u"name"_s, roleName(qs(job.role))}});
        out.insert(u"in"_s, QVariantMap{{u"name"_s, qs(e->name)}, {u"jobs"_s, jobs}});
    }
    if (terminalHasDrawer()) {
        QVariantList left;
        for (const TimePunch *p : leftOnClock()) {
            const Employee *e = s_->employee(p->employeeId);
            const QDateTime in = QDateTime::fromMSecsSinceEpoch(p->clockIn);
            const bool today = in.date() == QDateTime::fromMSecsSinceEpoch(now()).date();
            left.append(QVariantMap{{u"id"_s, qint64(p->id)}, {u"name"_s, e ? qs(e->name) : qs(p->employeeId)},
                                    {u"since"_s, (today ? QString() : i18n::locale().toString(in.date(), u"ddd"_s) + u' ') + i18n::timeText(in.time())},
                                    {u"can"_s, closedByManager_ || p->employeeId == closedBy_}});
        }
        if (!left.isEmpty()) {
            out.insert(u"left"_s, left);
            out.insert(u"closing"_s, !closedBy_.empty());   // just closed here: the box; later: the reminder
        }
    }
    return out;
}

bool PosService::clockInHere(const QString &role)
{
    const Employee *e = user();
    if (!e)
        return fail(tr("Log in first."));
    if (openPunch(e->id))
        return fail(tr("%1 is already clocked in.").arg(qs(e->name)));
    const std::vector<Job> jobs = e->jobs();
    const auto job = std::ranges::find(jobs, ss(role), &Job::role);
    return punchIn(*e, job == jobs.end() ? jobs.front() : *job);
}

bool PosService::clockOutAfterClose(qint64 punchId)
{
    for (const TimePunch *p : leftOnClock()) {
        if (p->id != punchId)
            continue;
        if (!closedByManager_ && p->employeeId != closedBy_)
            return fail(tr("They clock out themselves, on the Time Clock."));
        const Employee *e = s_->employee(p->employeeId);
        if (!e)
            return fail(tr("No such employee."));
        const TimePunch before = *p;
        const bool ok = clockOutFor(*e);
        if (ok && before.employeeId != closedBy_)
            for (const TimePunch &now : s_->punches)
                if (now.id == before.id)
                    logPunchChange(now, tr("clocked out at %1").arg(i18n::timeText(QDateTime::fromMSecsSinceEpoch(now.clockOut).time())), tr("End of Day: still clocked in"));
        if (leftOnClock().empty())
            closedBy_.clear();
        emit sessionChanged();
        return ok;
    }
    return fail(tr("They're not clocked in anymore."));
}

bool PosService::stillWorking()
{
    closedBy_.clear();
    closedByManager_ = false;
    emit sessionChanged();
    return true;
}

void PosService::refreshSavedPunches(std::int64_t clockedIn)
{
    // The closed day it belongs to: from the End of Day before it to its own. (Newest first.)
    if (clockedIn >= lastClose())
        return;   // today's: its report is made when it's looked at
    for (std::size_t i = 0; i < s_->pastDays.size(); ++i) {
        PastDay &d = s_->pastDays[i];
        const std::int64_t from = i + 1 < s_->pastDays.size() ? s_->pastDays[i + 1].day.closedAt : d.day.openedAt - kDay;
        if (clockedIn >= d.day.closedAt || clockedIn < from)
            continue;
        // Every punch of that day must be at hand (a week's are; further back, once Time Punches read the month).
        if (from < now() - 7 * kDay && s_->olderPunches.empty())
            return;
        Report sales = reportFromJson(d.reports.value(u"sales").toObject());
        if (sales.rows.empty())
            return;
        std::vector<TimePunch> punches;
        std::set<std::int64_t> ids;
        bool open = false;
        for (const std::vector<TimePunch> *list : {&s_->punches, &s_->earlierPunches, &s_->olderPunches})
            for (const TimePunch &p : *list)
                if (p.clockIn >= from && p.clockIn < d.day.closedAt && ids.insert(p.id).second) {
                    punches.push_back(p);
                    open = open || p.open();
                }
        const auto old = std::ranges::find_if(sales.rows, [](const ReportRow &r) {
            return r.kind == ReportRow::Kind::Section && !r.cells.empty() && r.cells[0] == "Time punches";
        });
        sales.rows.erase(old, sales.rows.end());   // (it's the last section)
        addTimePunches(sales, punches, s_->employees, reportContext({}), true);
        d.reports.insert(u"sales"_s, toJson(sales));
        if (s_->sink)
            s_->sink->saveDay(d.day, d.reports);
        // Everyone's out: the final PDF, beside the one from closing (which stays as it is).
        if (!open && s_->finishPdf) {
            const auto finish = std::exchange(s_->finishPdf, {});
            if (finish(d.day.id, sales, now()))
                emit notice(tr("The closed day's final End of Day PDF, with the hours, is in the archive."));
        }
        return;
    }
}

} // namespace vt::app
