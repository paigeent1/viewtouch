// PosService: contests on the guest screen (owner 2026-12-24) - guess how many cigar bands are in the jar, or a
// drawing. Someone buying one of the contest's categories or brands is asked to enter on the guest screen (Store
// Settings > Contests says which; the categories that never count, cigarettes, don't bring it up by themselves);
// the cashier can bring it up without a sale too (contestOffer). The guest types it all in: their guess, name,
// and phone or email, and says whether they want offers. They're kept as a customer, and their entry in
// contest_entries. The right answer never goes to the guest screen.
//
// A drawing with tickets (kind "tickets", owner 2026-12-29): someone who buys what counts gets numbered tickets from
// the drawing's own printer when the sale closes. Registered customers only: one on the sale already gets them without
// being asked; anyone else is asked on the guest screen (the whole screen, with a chime). A manager draws a number;
// the guest comes back and the ticket's barcode, scanned at the register, says whether it won.

#include "app/pos_admin_shared.hh"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <set>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

using namespace admin;

namespace {

constexpr std::int64_t kOfferFor = 10 * 60 * 1000;   // offered without a sale: this long to enter
constexpr std::int64_t kAfterSale = 90 * 1000;       // a sale just closed: still asked
constexpr int kMostNumbers = 100;                    // numbers for one sale

std::vector<std::string> names(const QVariant &v)
{
    std::vector<std::string> out;
    for (const QString &x : v.toString().split(u',', Qt::SkipEmptyParts))
        if (const std::string t = ss(x.trimmed()); !t.empty())
            out.push_back(t);
    return out;
}

QString joined(const std::vector<std::string> &v)
{
    QStringList out;
    for (const std::string &x : v)
        out << qs(x);
    return out.join(u", "_s);
}

bool same(const std::string &a, const std::string &b)
{
    return !a.empty() && qs(a).compare(qs(b), Qt::CaseInsensitive) == 0;
}

bool listed(const std::vector<std::string> &list, const std::string &name)
{
    return std::ranges::any_of(list, [&](const std::string &x) { return same(x, name); });
}

// A phone number to compare: its digits, a leading US 1 dropped.
std::string phoneDigits(const std::string &phone)
{
    std::string d = CustomerRecord::digits(phone);
    if (d.size() == 11 && d.front() == '1')
        d.erase(0, 1);
    return d;
}

// The customer with this phone, else this email; end(): not on file.
std::vector<CustomerRecord>::iterator onFile(std::vector<CustomerRecord> &all, const std::string &digits, const std::string &email)
{
    auto who = all.end();
    if (digits.size() >= 7)
        who = std::ranges::find_if(all, [&](const CustomerRecord &r) { return phoneDigits(r.phone) == digits; });
    if (who == all.end() && !email.empty())
        who = std::ranges::find_if(all, [&](const CustomerRecord &r) { return same(r.email, email); });
    return who;
}

// This phone or email has had all the entries the contest gives one person.
bool usedUp(const PosSettings::Contest &c, const std::vector<ContestEntry> &all, const std::string &digits, const std::string &email)
{
    return c.kind != "tickets" && c.perPerson > 0 && std::ranges::count_if(all, [&](const ContestEntry &x) {
               return x.contestId == c.id && ((digits.size() >= 7 && phoneDigits(x.phone) == digits) || same(x.email, email));
           }) >= c.perPerson;
}

QString whoText(const ContestEntry &e)
{
    QStringList parts{qs(e.name)};
    if (!e.phone.empty())
        parts << qs(e.phone);
    if (!e.email.empty())
        parts << qs(e.email);
    if (!e.guess.empty())
        parts << QCoreApplication::translate("PosService", "guessed %1").arg(qs(e.guess));
    if (!e.numbers.empty()) {
        QStringList n;
        for (const std::string &x : e.numbers)
            n << qs(x);
        parts << n.join(u' ');
    }
    if (e.cancelled)
        parts << QCoreApplication::translate("PosService", "doesn't count");
    return parts.join(u" · "_s);
}

} // namespace

bool PosService::contestRunning(const PosSettings::Contest &c) const
{
    if (!c.active || !c.winner.empty())
        return false;
    const std::string today = ss(QDateTime::fromMSecsSinceEpoch(now()).date().toString(Qt::ISODate));
    return (c.fromDay.empty() || c.fromDay <= today) && (c.untilDay.empty() || today <= c.untilDay);
}

const PosSettings::Contest *PosService::runningContest() const
{
    for (const PosSettings::Contest &c : s_->settings.contests)
        if (contestRunning(c))
            return &c;
    return nullptr;
}

// What's on the sale that counts: of the contest's categories or brands (neither given: anything), and never one of
// the categories left out, nor cigarettes, smokeless or roll-your-own tobacco by their scan data type: nothing is
// ever given for buying those (owner 2026-12-29). Other items on the same sale don't matter.
std::pair<int, Money> PosService::contestCounts(const PosSettings::Contest &c, const Check &check) const
{
    Money sum;
    int items = 0;
    if (check.training)
        return {0, sum};
    for (const OrderLine &l : check.lines) {
        if (l.voided || l.isComment() || l.isReturn() || l.isGiftCard() || l.isFee())
            continue;
        const MenuItem *m = findItem(qs(l.itemId));
        if (!m || m->scanCategory == "cig" || m->scanCategory == "mst" || m->scanCategory == "ryo" || listed(c.never, m->family))
            continue;
        if ((!c.families.empty() || !c.brands.empty()) && !listed(c.families, m->family) && !listed(c.brands, m->manufacturer)
            && !listed(c.brands, m->productGroup) && !listed(c.brands, m->subGroup))
            continue;
        items += l.weight > 0 ? 1 : std::max(1, l.quantity);
        sum += l.total();
    }
    return {items, sum};
}

bool PosService::contestQualifies(const PosSettings::Contest &c, const Check &check) const
{
    const auto [items, sum] = contestCounts(c, check);
    return items > 0 && sum.cents() >= c.minimum.cents() && (c.kind != "tickets" || ticketsDue(c, check) > 0);
}

// --- a drawing with tickets ---

// The numbers a sale earns.
int PosService::ticketsDue(const PosSettings::Contest &c, const Check &check) const
{
    const auto [items, sum] = contestCounts(c, check);
    if (items <= 0 || sum.cents() < c.minimum.cents())
        return 0;
    const std::int64_t n = c.ticketsBy == "item" ? items
                           : c.ticketsBy == "dollars" ? (c.ticketsEach.cents() > 0 ? sum.cents() / c.ticketsEach.cents() : 0)
                                                      : 1;
    return int(std::clamp<std::int64_t>(n, 0, kMostNumbers));
}

int PosService::ticketsLeftFor(const PosSettings::Contest &c, const std::string &customerId) const
{
    if (c.maxNumbers <= 0)
        return kMostNumbers;
    int had = 0;
    for (const ContestEntry &e : s_->contestEntries)
        if (e.contestId == c.id && e.customerId == customerId && !e.cancelled)
            had += int(e.numbers.size());
    return std::max(0, c.maxNumbers - had);
}

QString PosService::drawingDay(const std::string &iso) const
{
    const QDate d = QDate::fromString(qs(iso), Qt::ISODate);
    return d.isValid() ? i18n::locale().toString(d, u"MMM d, yyyy"_s) : QString();
}

void PosService::giveTickets(const PosSettings::Contest &c, ContestEntry entry, int count)
{
    if (count <= 0)
        return;
    // Six digits that say nothing about how many there are, never used before in any drawing.
    std::set<std::string> used;
    for (const ContestEntry &e : s_->contestEntries)
        used.insert(e.numbers.begin(), e.numbers.end());
    std::vector<std::string> fresh;
    while (int(fresh.size()) < count) {
        const std::string n = std::to_string(QRandomGenerator::system()->bounded(100'000, 1'000'000));
        if (used.insert(n).second)
            fresh.push_back(n);
    }
    entry.numbers.insert(entry.numbers.end(), fresh.begin(), fresh.end());
    if (entry.id == 0) {
        entry.id = ++s_->lastContestEntryId;
        s_->contestEntries.push_back(entry);
    } else if (const auto it = std::ranges::find(s_->contestEntries, entry.id, &ContestEntry::id); it != s_->contestEntries.end()) {
        *it = entry;
    }
    if (s_->sink)
        s_->sink->saveContestEntry(entry);
    if (s_->printer) {
        DrawingTicket t;
        t.drawing = c.name;
        t.prize = c.prize;
        t.name = ss(qs(entry.name).simplified().section(u' ', 0, 0));
        t.numbers = fresh;
        t.checkId = entry.checkId;
        t.drawDay = ss(drawingDay(c.untilDay));
        t.claimDay = ss(drawingDay(c.claimDay));
        t.rules = c.rules;
        t.code = "DT" + fresh.front();
        s_->printer->printDrawingTicket(s_->settings, t, c.printer.empty() ? receiptPrinter() : c.printer);
    }
    ++s_->adminRevision;
    emit s_->adminChanged();
}

// Closed (again): each running drawing's tickets for a registered customer. Closed again after a reopen: the numbers
// it had count again; what was added earns more, what was taken off loses the last ones.
void PosService::ticketsForSale(const Check &closed)
{
    if (closed.training)
        return;
    for (const PosSettings::Contest &c : s_->settings.contests) {
        if (c.kind != "tickets")
            continue;
        const auto had = std::ranges::find_if(s_->contestEntries, [&](const ContestEntry &e) { return e.contestId == c.id && e.checkId == closed.id; });
        if (had == s_->contestEntries.end()) {
            const CustomerRecord *who = contestRunning(c) ? s_->customer(closed.customerId) : nullptr;
            if (!who)
                continue;
            ContestEntry e;
            e.contestId = c.id;
            e.checkId = closed.id;
            e.at = now();
            e.customerId = who->id;
            e.name = who->name;
            e.phone = who->phone;
            e.email = who->email;
            e.by = user() ? user()->id : std::string();
            giveTickets(c, e, std::min(ticketsDue(c, closed), ticketsLeftFor(c, who->id)));
            continue;
        }
        const int due = ticketsDue(c, closed);
        ContestEntry e = *had;
        if (int(e.numbers.size()) > due)
            e.numbers.resize(due);
        e.cancelled = e.numbers.empty();
        const int more = contestRunning(c) ? std::min(due - int(e.numbers.size()), ticketsLeftFor(c, e.customerId)) : 0;
        if (e != *had) {
            *had = e;
            if (s_->sink)
                s_->sink->saveContestEntry(e);
        }
        if (due > 0 && more > 0) {
            e.cancelled = false;
            giveTickets(c, e, more);
        }
    }
}

void PosService::holdTickets(std::int64_t checkId)
{
    for (ContestEntry &e : s_->contestEntries)
        if (e.checkId == checkId && !e.numbers.empty() && !e.cancelled) {
            e.cancelled = true;
            if (s_->sink)
                s_->sink->saveContestEntry(e);
        }
}

bool PosService::contestCheckTicket(const QString &code)
{
    if (!require(perm::Order, tr("Contest")))
        return false;
    const std::string number = ss(code.trimmed().mid(2));
    const auto e = std::ranges::find_if(s_->contestEntries, [&](const ContestEntry &x) { return std::ranges::count(x.numbers, number) > 0; });
    if (e == s_->contestEntries.end())
        return fail(tr("Ticket %1 isn't one of ours, or its drawing was removed.").arg(qs(number)));
    const auto c = std::ranges::find(s_->settings.contests, e->contestId, &PosSettings::Contest::id);
    if (c == s_->settings.contests.end())
        return fail(tr("Ticket %1 isn't one of ours, or its drawing was removed.").arg(qs(number)));
    if (e->cancelled)
        return fail(tr("Ticket %1 doesn't count: its sale was reopened or refunded.").arg(qs(number)));
    if (c->winnerNumber.empty())
        emit notice(tr("Ticket %1, %2: the drawing hasn't been held yet.").arg(qs(number), qs(c->name)));
    else if (std::ranges::count(e->numbers, c->winnerNumber) == 0)
        emit notice(tr("Ticket %1, %2: not a winner. The winning number is %3.").arg(qs(number), qs(c->name), qs(c->winnerNumber)));
    else if (c->claimed)
        emit notice(tr("Number %1 won, and its prize was already claimed.").arg(qs(c->winnerNumber)));
    else if (!c->claimDay.empty() && c->claimDay < ss(QDateTime::fromMSecsSinceEpoch(now()).date().toString(Qt::ISODate)))
        emit notice(tr("Number %1 won, but the prize had to be claimed by %2. Ask a manager.").arg(qs(c->winnerNumber), drawingDay(c->claimDay)));
    else
        emit notice(tr("WINNER! Number %1, %2, wins %3. A manager marks it claimed in Store Settings, Contests.")
                        .arg(qs(c->winnerNumber), qs(e->name), c->prize.empty() ? qs(c->name) : qs(c->prize)));
    return true;
}

bool PosService::contestClaimed(const QString &contestId)
{
    if (!require(perm::Manager, tr("Picking a contest's winner")))
        return false;
    const auto it = std::ranges::find(s_->settings.contests, ss(contestId), &PosSettings::Contest::id);
    if (it == s_->settings.contests.end() || it->winnerNumber.empty())
        return fail(tr("No number has been drawn yet."));
    it->claimed = true;
    settingsChanged();
    ++s_->adminRevision;
    emit s_->adminChanged();
    emit notice(tr("Claimed: %1").arg(qs(it->winner)));
    return true;
}

// What the guest screen asks (customerPrompt().contest); empty: nothing.
QVariantMap PosService::contestPrompt() const
{
    if (s_->settings.contests.empty())
        return {};
    const auto map = [&](const PosSettings::Contest &c, const QString &key, std::int64_t checkId) {
        // The entries each may have, after the store's own small print: always as it's set.
        QStringList rules;
        if (!c.rules.empty())
            rules << qs(c.rules);
        if (c.kind == "tickets") {
            if (c.maxNumbers > 0)
                rules << tr("Up to %1 numbers per person.").arg(c.maxNumbers);
        } else if (c.perPerson > 0)
            rules << (c.perPerson == 1 ? tr("One entry per person.") : tr("Up to %1 entries per person.").arg(c.perPerson));
        return QVariantMap{{u"id"_s, qs(c.id)}, {u"key"_s, key}, {u"checkId"_s, qint64(checkId)}, {u"name"_s, qs(c.name)},
                           {u"kind"_s, qs(c.kind)},
                           {u"question"_s, c.kind == "tickets" && c.question.empty() ? tr("Would you like to enter our raffle?") : qs(c.question)},
                           {u"prize"_s, qs(c.prize)},
                           {u"image"_s, qs(c.image)}, {u"rules"_s, rules.join(u' ')}, {u"contact"_s, qs(c.contact)}};
    };
    if (!contestOfferId_.empty() && now() - contestOfferAt_ < kOfferFor)
        for (const PosSettings::Contest &c : s_->settings.contests)
            if (c.id == contestOfferId_ && contestRunning(c))
                return map(c, u"offer-"_s + QString::number(contestOfferAt_), 0);
    const Check *check = currentCheck();
    if (!check && lastClosedId_ > 0)
        for (const Check &c : s_->closedToday)
            if (c.id == lastClosedId_ && now() - c.closedAt < kAfterSale)
                check = &c;
    if (!check)
        return {};
    for (const PosSettings::Contest &c : s_->settings.contests) {
        if (!contestRunning(c) || !contestQualifies(c, *check))
            continue;
        if (std::ranges::any_of(s_->contestEntries, [&](const ContestEntry &e) { return e.contestId == c.id && e.checkId == check->id; }))
            continue;   // entered with this sale
        if (c.kind == "tickets" && s_->customer(check->customerId))
            continue;   // registered: their tickets print by themselves
        return map(c, u"check-"_s + QString::number(check->id), check->id);
    }
    return {};
}

bool PosService::contestOffer()
{
    if (!require(perm::Order, tr("Contest")))
        return false;
    const PosSettings::Contest *c = runningContest();
    if (!c)
        return fail(tr("No contest is running (Store Settings, Contests)."));
    contestOfferId_ = c->id;
    // (Offered twice in the same instant: still a new one, so a No thanks doesn't hide it.)
    contestOfferAt_ = std::max<std::int64_t>(now(), contestOfferAt_ + 1);
    emit notice(tr("The guest screen is asking: %1").arg(qs(c->name)));
    emit checkChanged();
    return true;
}

// May this contest be entered now with this sale (0: the cashier's offer)? Else why not, for the guest.
QString PosService::contestClosed(const std::string &contestId, qint64 checkId) const
{
    const auto it = std::ranges::find(s_->settings.contests, contestId, &PosSettings::Contest::id);
    if (it == s_->settings.contests.end() || !contestRunning(*it))
        return tr("This contest has ended.");
    if (checkId <= 0)
        return contestOfferId_ != it->id || now() - contestOfferAt_ >= kOfferFor ? tr("Please ask us to enter.") : QString();
    const Check *check = currentCheck();
    if (!check || check->id != checkId) {
        check = nullptr;
        for (const Check &x : s_->closedToday)
            if (x.id == checkId)
                check = &x;
    }
    return !check || !contestQualifies(*it, *check) ? tr("Please ask us to enter.") : QString();
}

QString PosService::contestUsedText(const PosSettings::Contest &c) const
{
    return c.perPerson == 1 ? tr("You're already entered. Good luck!") : tr("You've had all your entries. Good luck!");
}

// The phone (or email) just typed on the guest screen: on file, their first name comes back and the name isn't
// asked (owner 2026-12-24); in the contest already, it says so. Never more of them than that.
bool PosService::contestLookup(const QString &contestId, qint64 checkId, const QString &phone, const QString &email)
{
    const std::string digits = phoneDigits(ss(phone)), mail = ss(email.trimmed());
    QString text = contestClosed(ss(contestId), checkId);
    if (text.isEmpty()) {
        const PosSettings::Contest &c = *std::ranges::find(s_->settings.contests, ss(contestId), &PosSettings::Contest::id);
        if (usedUp(c, s_->contestEntries, digits, mail))
            text = contestUsedText(c);
    }
    QString first;
    bool hasEmail = false;
    if (text.isEmpty())
        if (const auto who = onFile(s_->customers, digits, mail); who != s_->customers.end()) {
            first = qs(who->name).simplified().section(u' ', 0, 0);
            hasEmail = !who->email.empty();
            if (const auto c = std::ranges::find(s_->settings.contests, ss(contestId), &PosSettings::Contest::id);
                c->kind == "tickets" && ticketsLeftFor(*c, who->id) <= 0)
                text = tr("You have all your numbers. Good luck!");
        }
    contestResult_ = {{u"at"_s, qint64(now())}, {u"lookup"_s, ++contestLookups_}, {u"ok"_s, text.isEmpty()}, {u"text"_s, text},
                      {u"first"_s, first}, {u"hasEmail"_s, hasEmail}};
    emit checkChanged();
    return text.isEmpty();
}

bool PosService::contestEnter(const QString &contestId, qint64 checkId, const QVariantMap &entry)
{
    // Said on the guest screen; the cashier isn't interrupted.
    const auto answer = [&](bool ok, const QString &text) {
        contestResult_ = {{u"at"_s, qint64(now())}, {u"key"_s, entry.value(u"key"_s)}, {u"ok"_s, ok}, {u"text"_s, text}};
        emit checkChanged();
        return ok;
    };
    if (const QString why = contestClosed(ss(contestId), checkId); !why.isEmpty())
        return answer(false, why);
    const PosSettings::Contest &c = *std::ranges::find(s_->settings.contests, ss(contestId), &PosSettings::Contest::id);

    ContestEntry e;
    e.contestId = c.id;
    e.checkId = checkId;
    e.at = now();
    e.name = ss(entry.value(u"name"_s).toString().simplified().left(60));
    e.phone = ss(entry.value(u"phone"_s).toString().trimmed().left(20));
    e.email = ss(entry.value(u"email"_s).toString().trimmed().left(120));
    e.offers = entry.value(u"offers"_s).toBool();
    e.by = user() ? user()->id : std::string();
    if (c.kind == "number") {
        e.guess = ss(entry.value(u"guess"_s).toString().trimmed());
        if (!contestNumber(e.guess))
            return answer(false, tr("Enter your guess as a number."));
    }
    // On file already: the name (and email) they weren't asked for.
    const std::string digits = phoneDigits(e.phone);
    auto who = onFile(s_->customers, digits, e.email);
    if (who != s_->customers.end()) {
        if (e.name.empty())
            e.name = who->name;
        if (e.email.empty() && c.contact == "both")
            e.email = who->email;
    }
    if (e.name.empty())
        return answer(false, tr("Enter your name."));
    if ((c.contact != "email" || !e.phone.empty()) && digits.size() < 7)
        return answer(false, tr("Enter a phone number."));
    static const QRegularExpression valid(u"^[^@\\s]+@[^@\\s]+\\.[^@\\s]+$"_s);
    if ((c.contact != "phone" || !e.email.empty()) && !valid.match(qs(e.email)).hasMatch())
        return answer(false, tr("That email address doesn't look right."));
    if (checkId > 0 && std::ranges::any_of(s_->contestEntries, [&](const ContestEntry &x) { return x.contestId == c.id && x.checkId == checkId; }))
        return answer(false, tr("You're already entered. Good luck!"));   // one a sale
    if (c.kind == "tickets" && who != s_->customers.end()) {
        if (ticketsLeftFor(c, who->id) <= 0)
            return answer(false, tr("You have all your numbers. Good luck!"));
        // A free ticket: one a person a day.
        const QDate today = QDateTime::fromMSecsSinceEpoch(now()).date();
        if (checkId <= 0 && std::ranges::any_of(s_->contestEntries, [&](const ContestEntry &x) {
                return x.contestId == c.id && x.checkId == 0 && x.customerId == who->id && QDateTime::fromMSecsSinceEpoch(x.at).date() == today; }))
            return answer(false, tr("You've had today's free ticket. Good luck!"));
    }
    if (usedUp(c, s_->contestEntries, digits, e.email))
        return answer(false, contestUsedText(c));

    // Kept as a customer: the one with this phone, else this email, else a new one. What's on file already stays.
    if (who == s_->customers.end()) {
        CustomerRecord fresh;
        fresh.id = "c" + std::to_string(now()) + "-" + std::to_string(QRandomGenerator::global()->bounded(1000, 9999));
        fresh.createdAt = now();
        s_->customers.push_back(fresh);
        who = std::prev(s_->customers.end());
    }
    if (who->name.empty())
        who->name = e.name;
    if (who->phone.empty())
        who->phone = e.phone;
    if (who->email.empty())
        who->email = e.email;
    if (e.offers)
        who->offersAt = now();
    if (entry.value(u"privacy"_s).toBool())
        who->privacyAcceptedAt = now();
    e.customerId = who->id;
    saveCustomerRecord(*who);

    if (c.kind == "tickets") {
        if (Check *open = checkId > 0 ? current() : nullptr; open && open->id == checkId) {
            // Registered now, and on the sale: its tickets print when it's paid (ticketsForSale).
            const CustomerRecord r = *who;
            open->customerId = r.id;
            open->customer = {r.name, r.phone, r.address, r.note};
            selectedCustomer_ = r.id;
            changed(*open);
            return answer(true, tr("You're in! Your ticket prints when you've paid."));
        }
        int count = 1;   // no sale: a free one
        if (checkId > 0)
            for (const Check &x : s_->closedToday)
                if (x.id == checkId)
                    count = ticketsDue(c, x);
        giveTickets(c, e, std::min(count, ticketsLeftFor(c, e.customerId)));
        if (checkId == 0)
            contestOfferId_.clear();
        return answer(true, tr("You're in! Take your ticket, and good luck!"));
    }

    e.id = ++s_->lastContestEntryId;
    s_->contestEntries.push_back(e);
    if (s_->sink)
        s_->sink->saveContestEntry(e);
    if (checkId == 0)
        contestOfferId_.clear();
    ++s_->adminRevision;
    emit s_->adminChanged();
    return answer(true, tr("You're in! Good luck!"));
}

bool PosService::contestPickWinner(const QString &contestId, bool again)
{
    if (!require(perm::Manager, tr("Picking a contest's winner")))
        return false;
    const auto it = std::ranges::find(s_->settings.contests, ss(contestId), &PosSettings::Contest::id);
    if (it == s_->settings.contests.end())
        return fail(tr("Save the contest first."));
    if (again && (it->kind != "tickets" || it->winnerNumber.empty()))
        return fail(tr("No number has been drawn yet."));
    if (again && it->claimed)
        return fail(tr("The prize was already claimed: %1").arg(qs(it->winner)));
    if (!again && !it->winner.empty())
        return fail(tr("The winner is already picked: %1").arg(qs(it->winner)));
    if (it->kind == "tickets") {
        // Every number that counts has the same chance; the ones drawn before and not claimed are out.
        std::vector<std::pair<std::string, const ContestEntry *>> hat;
        for (const ContestEntry &e : s_->contestEntries)
            if (e.contestId == it->id && !e.cancelled)
                for (const std::string &n : e.numbers)
                    if (std::ranges::count(it->passed, n) == 0 && n != it->winnerNumber)
                        hat.emplace_back(n, &e);
        if (hat.empty())
            return fail(again ? tr("There are no other numbers to draw.") : tr("No one has entered yet."));
        if (again)
            it->passed.push_back(it->winnerNumber);
        const auto &[number, e] = hat[QRandomGenerator::system()->bounded(quint32(hat.size()))];
        it->winnerNumber = number;
        it->winner = number + " · " + e->name + (e->phone.empty() ? "" : " · " + e->phone);
        it->active = false;
        if (s_->printer) {   // for the counter: the number, never whose it is
            DrawingTicket t;
            t.sign = true;
            t.drawing = it->name;
            t.prize = it->prize;
            t.numbers = {number};
            t.claimDay = ss(drawingDay(it->claimDay));
            s_->printer->printDrawingTicket(s_->settings, t, it->printer.empty() ? receiptPrinter() : it->printer);
        }
        settingsChanged();
        ++s_->adminRevision;
        emit s_->adminChanged();
        emit notice(tr("The winner: %1").arg(qs(it->winner)));
        return true;
    }
    std::vector<ContestEntry> in;
    for (const ContestEntry &e : s_->contestEntries)
        if (e.contestId == it->id)
            in.push_back(e);
    if (in.empty())
        return fail(tr("No one has entered yet."));
    int place = -1;
    if (it->kind == "number") {
        const auto right = contestNumber(it->answer);
        if (!right)
            return fail(tr("Fill in the right answer first."));
        place = contestClosest(in, *right, it->noOver);
        if (place < 0)
            return fail(tr("Every guess is over the right answer."));
    } else {
        place = int(QRandomGenerator::system()->bounded(quint32(in.size())));
    }
    it->winner = ss(whoText(in[place]));
    it->active = false;
    settingsChanged();
    ++s_->adminRevision;
    emit s_->adminChanged();
    emit notice(tr("The winner: %1").arg(qs(it->winner)));
    return true;
}

void PosService::removeContestEntries(const std::string &contestId)
{
    if (s_->sink)
        for (const ContestEntry &e : s_->contestEntries)
            if (e.contestId == contestId)
                s_->sink->deleteContestEntry(e.id);
    std::erase_if(s_->contestEntries, [&](const ContestEntry &e) { return e.contestId == contestId; });
}

// --- Store Settings > Contests ---

QVariantList PosService::contestFields() const
{
    QStringList families;
    for (const MenuItem &m : s_->menu)
        if (!m.family.empty() && !families.contains(qs(m.family)))
            families << qs(m.family);
    families.sort(Qt::CaseInsensitive);
    return {
        field(u"name"_s, tr("Name"), u"string"_s, tr("e.g. Cigar bands in the jar")),
        field(u"active"_s, tr("On"), u"bool"_s, tr("On: the guest screen asks. Turn it on when everything below is right.")),
        with(field(u"kind"_s, tr("How it's won"), u"enum"_s), u"options"_s,
             options({{"number", "Closest guess (a number)"}, {"drawing", "A name is drawn"}, {"tickets", "Tickets print, a number is drawn"}})),
        field(u"question"_s, tr("Question"), u"string"_s, tr("What the guest screen asks, e.g. How many cigar bands are in the jar?")),
        field(u"prize"_s, tr("Prize"), u"string"_s, tr("Shown to guests, e.g. a travel humidor")),
        field(u"image"_s, tr("Picture"), u"image"_s, tr("A photo of the jar, on the guest screen.")),
        field(u"answer"_s, tr("The right answer"), u"string"_s, tr("The number. Only managers see it, here.")),
        field(u"noOver"_s, tr("Closest without going over"), u"bool"_s),
        field(u"families"_s, tr("Categories that bring it up"), u"string"_s, tr("Comma separated: %1").arg(families.join(u", "_s))),
        field(u"brands"_s, tr("Brands that bring it up"), u"string"_s,
              tr("Comma separated: a maker or product group from the price book. No categories and no brands: any item does.")),
        field(u"never"_s, tr("Categories that never do"), u"string"_s,
              tr("Comma separated. These don't count by themselves; anything else on the sale still can.")),
        field(u"minimum"_s, tr("Those items come to at least"), u"money"_s, tr("0 = any amount.")),
        with(field(u"contact"_s, tr("Ask for"), u"enum"_s), u"options"_s,
             options({{"phone", "Phone number"}, {"email", "Email address"}, {"both", "Phone and email"}})),
        with(field(u"perPerson"_s, tr("Entries per person"), u"int"_s,
                   tr("For one phone or email, one with each sale. 1 = once; 0 = no limit. The guest screen says which.")), u"min"_s, 0),
        with(field(u"ticketsBy"_s, tr("Tickets: numbers for each sale"), u"enum"_s,
                   tr("Only for a drawing with tickets. A registered customer's print when the sale closes; anyone else is asked "
                      "on the guest screen first.")), u"options"_s,
             options({{"sale", "One for the sale"}, {"item", "One for each item that counts"}, {"dollars", "One for each amount spent"}})),
        field(u"ticketsEach"_s, tr("Tickets: the amount for each number"), u"money"_s, tr("With one for each amount spent, e.g. 25.00.")),
        with(field(u"maxNumbers"_s, tr("Tickets: most numbers for one person"), u"int"_s, tr("In the whole drawing. 0 = no limit.")), u"min"_s, 0),
        with(field(u"printer"_s, tr("Tickets print on"), u"enum"_s, tr("The printer with the colored paper (add it in Manager, Printers).")),
             u"options"_s, [this] {
                 QVariantList o{QVariantMap{{u"value"_s, QString()}, {u"text"_s, tr("This register's receipt printer")}}};
                 for (const PrinterConfig &p : s_->settings.printers)
                     if (const std::string f = p.effectiveFormat(); f == "escpos" || f == "text")
                         o.append(QVariantMap{{u"value"_s, qs(p.id)}, {u"text"_s, qs(p.name)}});
                 return o;
             }()),
        field(u"claimDay"_s, tr("Tickets: claim the prize by"), u"date"_s, tr("Printed on the ticket. Clear: no end.")),
        field(u"fromDay"_s, tr("First day"), u"date"_s, tr("Clear: from now.")),
        field(u"untilDay"_s, tr("Last day"), u"date"_s, tr("Clear: no end.")),
        field(u"rules"_s, tr("Rules"), u"text"_s, tr("Small print under the question.")),
        field(u"winner"_s, tr("Winner"), u"info"_s),
        field(u"entries"_s, tr("Entries"), u"info"_s),
    };
}

QVariantMap PosService::contestRecord(const PosSettings::Contest &c) const
{
    // Its entries: the closest guesses first once the right answer is in, else the newest first.
    std::vector<ContestEntry> in;
    if (!c.id.empty())
        for (const ContestEntry &e : s_->contestEntries)
            if (e.contestId == c.id)
                in.push_back(e);
    std::vector<ContestEntry> sorted;
    if (const auto right = contestNumber(c.answer); c.kind == "number" && right) {
        for (int i = contestClosest(in, *right, c.noOver); i >= 0; i = contestClosest(in, *right, c.noOver)) {
            sorted.push_back(in[i]);
            in.erase(in.begin() + i);
            if (sorted.size() >= 200)
                break;
        }
    }
    sorted.insert(sorted.end(), in.rbegin(), in.rend());
    QStringList lines;
    for (const ContestEntry &e : sorted) {
        if (lines.size() >= 200) {
            lines << tr("...and %1 more").arg(sorted.size() - 200);
            break;
        }
        lines << whoText(e) + u" · "_s + i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(e.at).date(), u"MMM d"_s)
                     + (e.offers ? u" · "_s + tr("wants offers") : QString());
    }
    return {{u"id"_s, qs(c.id)}, {u"name"_s, qs(c.name)}, {u"active"_s, c.active}, {u"kind"_s, qs(c.kind)}, {u"question"_s, qs(c.question)},
            {u"prize"_s, qs(c.prize)}, {u"image"_s, qs(c.image)}, {u"answer"_s, qs(c.answer)}, {u"noOver"_s, c.noOver},
            {u"families"_s, joined(c.families)}, {u"brands"_s, joined(c.brands)}, {u"never"_s, joined(c.never)},
            {u"minimum"_s, double(c.minimum.cents()) / 100.0}, {u"contact"_s, qs(c.contact)}, {u"perPerson"_s, c.perPerson}, {u"fromDay"_s, qs(c.fromDay)},
            {u"untilDay"_s, qs(c.untilDay)}, {u"rules"_s, qs(c.rules)}, {u"winner"_s, c.winner.empty() ? tr("Not picked yet") : qs(c.winner)},
            {u"entries"_s, lines.isEmpty() ? tr("None yet") : lines.join(u'\n')},
            {u"ticketsBy"_s, qs(c.ticketsBy)}, {u"ticketsEach"_s, double(c.ticketsEach.cents()) / 100.0}, {u"maxNumbers"_s, c.maxNumbers},
            {u"printer"_s, qs(c.printer)}, {u"claimDay"_s, qs(c.claimDay)}, {u"winnerNumber"_s, qs(c.winnerNumber)}, {u"claimed"_s, c.claimed}};
}

bool PosService::saveContestRecord(int index, const QVariantMap &r)
{
    auto &list = s_->settings.contests;
    if (index >= int(list.size()))
        return false;
    PosSettings::Contest c;
    if (index >= 0)
        c = list[index];   // its winner stays
    const auto text = [&](const QString &key) { return ss(r.value(key).toString().trimmed()); };
    c.name = text(u"name"_s);
    if (c.name.empty())
        return fail(tr("The contest needs a name."));
    c.active = r.value(u"active"_s).toBool();
    const std::string kind = text(u"kind"_s);
    c.kind = kind == "drawing" || kind == "tickets" ? kind : "number";
    c.question = text(u"question"_s);
    c.prize = text(u"prize"_s);
    c.image = text(u"image"_s);
    c.answer = text(u"answer"_s);
    std::erase(c.answer, ',');
    if (c.kind == "number" && !c.answer.empty() && !contestNumber(c.answer))
        return fail(tr("The right answer is a number."));
    if (c.active && c.question.empty() && c.kind == "number")
        return fail(tr("Write the question guests are asked."));
    c.noOver = r.value(u"noOver"_s).toBool();
    c.families = names(r.value(u"families"_s));
    c.brands = names(r.value(u"brands"_s));
    c.never = names(r.value(u"never"_s));
    // A name typed wrong would never bring it up: said now.
    for (const std::string &f : c.families)
        if (std::ranges::none_of(s_->menu, [&](const MenuItem &m) { return same(f, m.family); }))
            return fail(tr("There is no category '%1'.").arg(qs(f)));
    for (const std::string &b : c.brands)
        if (std::ranges::none_of(s_->menu, [&](const MenuItem &m) { return same(b, m.manufacturer) || same(b, m.productGroup) || same(b, m.subGroup); }))
            return fail(tr("There is no brand '%1' in the price book.").arg(qs(b)));
    c.minimum = Money::fromCents(std::max<std::int64_t>(0, std::llround(r.value(u"minimum"_s).toDouble() * 100.0)));
    const std::string contact = text(u"contact"_s);
    c.contact = contact == "email" || contact == "both" ? contact : "phone";
    c.perPerson = std::max(0, r.value(u"perPerson"_s, 1).toInt());
    for (const auto &[key, day] : {std::pair{u"fromDay"_s, &c.fromDay}, std::pair{u"untilDay"_s, &c.untilDay}, std::pair{u"claimDay"_s, &c.claimDay}}) {
        const std::string typed = text(key);
        const QDate d = QDate::fromString(qs(typed), Qt::ISODate);
        if (!typed.empty() && !d.isValid())
            return fail(tr("Write days like 2026-12-31."));
        *day = typed.empty() ? std::string() : ss(d.toString(Qt::ISODate));
    }
    if (!c.fromDay.empty() && !c.untilDay.empty() && c.untilDay < c.fromDay)
        return fail(tr("The last day is before the first."));
    c.rules = text(u"rules"_s);
    const std::string by = text(u"ticketsBy"_s);
    c.ticketsBy = by == "item" || by == "dollars" ? by : "sale";
    c.ticketsEach = Money::fromCents(std::max<std::int64_t>(0, std::llround(r.value(u"ticketsEach"_s).toDouble() * 100.0)));
    c.maxNumbers = std::max(0, r.value(u"maxNumbers"_s).toInt());
    c.printer = text(u"printer"_s);
    if (c.kind == "tickets") {
        if (c.ticketsBy == "dollars" && c.ticketsEach.cents() <= 0)
            return fail(tr("Fill in the amount for each number."));
        if (c.contact == "email")
            c.contact = "phone";   // registered by their phone number
    }
    if (index >= 0) {
        list[index] = c;
    } else {
        // Never an id used before: a removed contest's late entries aren't this one's.
        c.id = ss(uniqueId(qs(c.name), list, [](const PosSettings::Contest &x) { return x.id; }, -1)) + "-" + std::to_string(now());
        list.push_back(c);
    }
    settingsChanged();
    return true;
}

} // namespace vt::app
