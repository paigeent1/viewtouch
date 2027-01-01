// PosService: customers (looked up by phone or name, their visits), gift
// cards (sold on a check, live once it is paid, spent as a payment) and
// house accounts (charged to the store, paid later).

#include "core/card_swipe.hh"
#include "app/pos_json.hh"
#include "app/i18n.hh"
#include "app/pos_service.hh"

#include <QDateTime>
#include <QPointer>
#include <QThreadPool>
#include <QRandomGenerator>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

namespace {

QString whenText(std::int64_t ms)
{
    return ms ? i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(ms), u"MMM d, h:mm AP"_s) : QString();
}

// Card numbers: digits only (a swiped or typed "6012 3456-7890" is one card).
QString cleanNumber(const QString &n)
{
    // A magnetic stripe swipe ("%B6012...^...?", ";6012...=...?"): the card's number only.
    if (const std::string swiped = core::cardFromSwipe(n.toStdString()); !swiped.empty())
        return QString::fromStdString(swiped);
    QString out;
    for (QChar ch : n) {
        if (ch.isDigit())
            out += ch;
    }
    return out;
}

QString lastFour(const std::string &number)
{
    return u"••"_s + qs(number.size() > 4 ? number.substr(number.size() - 4) : number);
}

constexpr std::int64_t kMaxGiftCardCents = 200'000;   // $2,000 on one card

// The store's cards are 12 digits ending in a Luhn check digit (the store's numbering since its
// first cards; new ones start with 6, subscription cards with 9). A new 12-digit number that fails
// it is a typo.
bool luhnOk(const QString &digits)
{
    int total = 0;
    for (qsizetype i = 0; i < digits.size(); ++i) {
        int d = digits.at(digits.size() - 1 - i).digitValue();
        if (d < 0)
            return false;
        if (i % 2 == 1)
            d = d * 2 > 9 ? d * 2 - 9 : d * 2;
        total += d;
    }
    return total % 10 == 0;
}

bool looksMistyped(const QString &digits)
{
    return digits.size() == 12 && !luhnOk(digits);
}

} // namespace

CustomerRecord *PosShared::customer(const std::string &id)
{
    auto it = std::ranges::find_if(customers, [&](const CustomerRecord &c) { return c.id == id; });
    return it == customers.end() ? nullptr : &*it;
}

GiftCard *PosShared::giftCard(const std::string &number)
{
    auto it = std::ranges::find_if(giftCards, [&](const GiftCard &g) { return g.number == number; });
    return it == giftCards.end() ? nullptr : &*it;
}

void PosService::saveCustomerRecord(const CustomerRecord &c)
{
    if (s_->sink)
        s_->sink->saveCustomer(c);
    customerSyncNoteLocal(c);   // TEMPORARY: shared with the other stores (remove with pos_customer_sync.cpp)
    emit s_->customersChanged();
}

// Where this ViewTouch is, for the cards it sells: the location code (Store Settings), else the store name.
static std::string cardLocation(const std::string &code, const std::string &storeName)
{
    return code.empty() ? storeName : code;
}

void PosService::saveGiftCardRecord(const GiftCard &g)
{
    if (s_->sink)
        s_->sink->saveGiftCard(g);
    emit s_->customersChanged();
}

// --- customers ---------------------------------------------------------------------------

QVariantMap PosService::customerSummary(const CustomerRecord &c) const
{
    const QString full = qs(c.name).trimmed();
    const qsizetype sp = full.indexOf(u' ');
    const QString first = sp >= 0 ? full.left(sp).trimmed() : full;
    const QString last = sp >= 0 ? full.mid(sp + 1).trimmed() : QString();
    return {
        {u"id"_s, qs(c.id)}, {u"name"_s, full}, {u"firstName"_s, first}, {u"lastName"_s, last},
        {u"phone"_s, qs(c.phone)}, {u"email"_s, qs(c.email)},
        {u"address"_s, qs(c.address)}, {u"note"_s, qs(c.note)}, {u"visits"_s, c.visits},
        {u"spent"_s, format(c.spent)}, {u"lastVisit"_s, whenText(c.lastVisit)},
        {u"houseAccount"_s, c.houseAccount}, {u"accountLimit"_s, format(c.accountLimit)},
        {u"sourcePrice"_s, c.sourcePrice}, {u"preferentialPercent"_s, c.preferentialPercent}, {u"employee"_s, c.employee},
        {u"taxExempt"_s, qs(c.taxExempt)}, {u"taxExemptCert"_s, qs(c.taxExemptCert)},
        {u"taxExemptExpires"_s, qs(c.taxExemptExpires)},
        {u"sourcePriceLabel"_s, s_->settings.storePricesFrom.empty() ? QString() : tr("%1 price").arg(qs(s_->settings.storePricesFrom))},
        {u"accountLimitCents"_s, qint64(c.accountLimit.cents())},
        {u"balance"_s, format(c.accountBalance)}, {u"balanceCents"_s, qint64(c.accountBalance.cents())},
        {u"points"_s, c.points}, {u"lifetimePoints"_s, c.lifetimePoints},
    };
}

bool PosService::forgetCustomer(const QString &id)
{
    if (!require(perm::Manager, tr("Forgetting a customer")))
        return false;
    auto it = std::ranges::find_if(s_->customers, [&](const CustomerRecord &c) { return qs(c.id) == id; });
    if (it == s_->customers.end())
        return fail(tr("That customer isn't on file."));
    if (it->houseAccount && it->accountBalance.cents() > 0)
        return fail(tr("They owe %1 on their house account: settle it first.").arg(format(it->accountBalance)));
    const std::string cid = it->id;
    const std::string digits = CustomerRecord::digits(it->phone);
    // By value: the earlier days' checks are scrubbed later, after this returns.
    const auto theirs = [cid, digits](const std::string &customerId, const std::string &phone) {
        return (!cid.empty() && customerId == cid) || (digits.size() >= 7 && CustomerRecord::digits(phone) == digits);
    };
    const auto scrub = [theirs](Check &c) {
        if (!theirs(c.customerId, c.customer.phone))
            return false;
        c.customer = {};
        c.customerId.clear();
        c.receiptEmail.clear();
        return true;
    };
    int checks = 0;
    for (auto &[checkId, c] : s_->open)
        if (scrub(c)) {
            saveAnyCheck(c);
            ++checks;
        }
    QSet<std::int64_t> inMemory;
    for (Check &c : s_->closedToday) {
        inMemory.insert(c.id);
        if (scrub(c)) {
            if (s_->sink)
                s_->sink->saveCheck(c);
            ++checks;
        }
    }
    for (const auto &[checkId, c] : s_->open)
        inMemory.insert(checkId);
    const auto scrubParty = [theirs](Party &p) {
        if (!theirs(p.customerId, p.phone))
            return false;
        p.name = ss(tr("Guest"));
        p.phone.clear();
        p.note.clear();
        p.customerId.clear();
        return true;
    };
    QSet<std::int64_t> partiesInMemory;
    for (Party &p : s_->parties) {
        partiesInMemory.insert(p.id);
        if (scrubParty(p))
            saveParty(p);
    }
    s_->customers.erase(it);
    if (s_->sink)
        s_->sink->removeCustomer(cid);
    emit s_->customersChanged();
    emit s_->checksChanged();
    // Earlier days, in the database (and the standby's copy, through the
    // writer): read on a worker (every check ever kept, searched; a Pi with
    // years of them held the screen for seconds), scrubbed back here.
    const auto done = [this](int count) {
        if (s_->sink)
            s_->sink->purge();   // the journal too: nothing of theirs left on disk
        // The change log says a customer was forgotten, not who.
        logChange(tr("Customers"), tr("A customer"), QString(), QString(), tr("Forgotten (removed from %n check(s))", "", count));
        emit notice(tr("Forgotten: their details are off %n check(s), and their record is gone.", "", count));
    };
    if (!s_->customerTrail) {
        done(checks);
        return true;
    }
    QPointer<PosService> self(this);
    QThreadPool::globalInstance()->start([self, trail = s_->customerTrail, cid, digits, checks, inMemory, partiesInMemory,
                                          scrub, scrubParty, done] {
        auto found = trail(cid, digits);
        if (PosService *pos = self.data())
            QMetaObject::invokeMethod(pos, [self, found = std::move(found), checks, inMemory, partiesInMemory, scrub,
                                            scrubParty, done]() mutable {
                if (!self)
                    return;
                int count = checks;
                for (Check &c : found.first)
                    if (!inMemory.contains(c.id) && scrub(c)) {
                        if (self->s_->sink)
                            self->s_->sink->saveCheck(c);
                        ++count;
                    }
                for (Party &p : found.second)
                    if (!partiesInMemory.contains(p.id) && scrubParty(p) && self->s_->sink)
                        self->s_->sink->saveParty(p);
                done(count);
            }, Qt::QueuedConnection);
    });
    return true;
}

QVariantList PosService::customerResults() const
{
    if (!user())
        return {};
    // The same search on several screens: found once a round.
    return s_->memo(u"customers "_s + language() + u' ' + customerQuery_.trimmed(),
                    [this] { return QVariant(customerResultsNow()); }).toList();
}

QVariantList PosService::customerResultsNow() const
{
    if (!user())
        return {};
    const QString query = customerQuery_.trimmed();
    const std::string digits = CustomerRecord::digits(ss(query));
    std::vector<const CustomerRecord *> found;
    for (const CustomerRecord &c : s_->customers) {
        const bool match = query.isEmpty()
            || (digits.size() >= 3 && CustomerRecord::digits(c.phone).find(digits) != std::string::npos)
            || qs(c.name).contains(query, Qt::CaseInsensitive);
        if (match)
            found.push_back(&c);
    }
    // Regulars first: the most recent visit, then the newest.
    std::ranges::sort(found, [](const CustomerRecord *a, const CustomerRecord *b) {
        return std::max(a->lastVisit, a->createdAt) > std::max(b->lastVisit, b->createdAt);
    });
    QVariantList out;
    for (const CustomerRecord *c : found) {
        if (out.size() >= 40)
            break;
        out.append(customerSummary(*c));
    }
    return out;
}

QVariantMap PosService::customerInfo() const
{
    const CustomerRecord *c = user() ? s_->customer(selectedCustomer_) : nullptr;
    if (!c)
        return {};
    QVariantMap m = customerSummary(*c);
    QVariantList account;
    for (auto it = c->account.rbegin(); it != c->account.rend() && account.size() < 20; ++it)
        account.append(QVariantMap{{u"at"_s, whenText(it->at)}, {u"amount"_s, format(it->amount)},
                                   {u"what"_s, qs(it->what)}});
    m.insert(u"account"_s, account);
    const Check *open = currentCheck();
    m.insert(u"onCheck"_s, open && open->customerId == c->id);
    return m;
}

bool PosService::findCustomers(const QString &query)
{
    if (!require(perm::Order, tr("Looking up customers")))
        return false;
    customerQuery_ = query;
    emit checkChanged();
    return true;
}

bool PosService::selectCustomer(const QString &id)
{
    if (!require(perm::Order, tr("Looking up customers")))
        return false;
    if (!id.isEmpty() && !s_->customer(ss(id)))
        return fail(tr("That customer is not on file."));
    selectedCustomer_ = ss(id);
    emit checkChanged();
    return true;
}

bool PosService::useCustomer(const QString &id)
{
    if (!require(perm::Order, tr("Changing customer details")))
        return false;
    Check *c = current();
    if (!c)
        return fail(tr("Open a check first."));
    const CustomerRecord *r = s_->customer(id.isEmpty() ? selectedCustomer_ : ss(id));
    if (!r)
        return fail(tr("Choose a customer first."));
    c->customerId = r->id;
    c->customer = {r->name, r->phone, r->address, r->note};
    selectedCustomer_ = r->id;
    emit notice(tr("%1 is on this check").arg(qs(r->name.empty() ? r->phone : r->name)));
    changed(*c);
    return true;
}

bool PosService::saveCustomer(const QVariantMap &record)
{
    if (!require(perm::Order, tr("Saving customers")))
        return false;
    const auto text = [&](const char16_t *key) { return ss(record.value(QString::fromUtf16(key)).toString().trimmed()); };
    const std::string fName = text(u"firstName"), lName = text(u"lastName");
    std::string name = text(u"name");
    if (!fName.empty() || !lName.empty())
        name = fName + (!fName.empty() && !lName.empty() ? " " : "") + lName;
    const std::string phone = text(u"phone");
    if (name.empty() && phone.empty())
        return fail(tr("A customer needs a first/last name or a phone number."));

    // The same person: by id. Anyone else with this phone, email or (for a new
    // customer) full name is asked about first, never merged silently.
    CustomerRecord *c = s_->customer(text(u"id"));
    const std::string digits = CustomerRecord::digits(phone);
    const std::string email = text(u"email");
    const QString how = record.value(u"onDuplicate"_s).toString();
    if (how.isEmpty()) {
        QVariantList matches;
        for (const CustomerRecord &r : s_->customers) {
            if (c && r.id == c->id)
                continue;
            QStringList why;
            if (digits.size() >= 7 && CustomerRecord::digits(r.phone) == digits)
                why << tr("same phone");
            if (!email.empty() && qs(r.email).compare(qs(email), Qt::CaseInsensitive) == 0)
                why << tr("same email");
            if (!c && !name.empty() && qs(r.name).compare(qs(name), Qt::CaseInsensitive) == 0)
                why << tr("same name");
            if (!why.isEmpty())
                matches.append(QVariantMap{{u"id"_s, qs(r.id)}, {u"name"_s, qs(r.name)}, {u"phone"_s, qs(r.phone)},
                                           {u"email"_s, qs(r.email)}, {u"visits"_s, r.visits}, {u"why"_s, why.join(u", "_s)}});
        }
        if (!matches.isEmpty()) {
            pendingCustomer_ = record;
            customerMatches_ = matches;
            emit checkChanged();
            return false;
        }
    }
    if (!c && how == u"match") {
        // A customer typed on a takeout or delivery: the one with this phone,
        // else the one with this name and no other phone.
        auto it = std::ranges::find_if(s_->customers, [&](const CustomerRecord &r) {
            return digits.size() >= 7 && CustomerRecord::digits(r.phone) == digits;
        });
        if (it == s_->customers.end() && !name.empty())
            it = std::ranges::find_if(s_->customers, [&](const CustomerRecord &r) {
                return qs(r.name).compare(qs(name), Qt::CaseInsensitive) == 0
                    && (r.phone.empty() || digits.empty() || CustomerRecord::digits(r.phone) == digits);
            });
        c = it == s_->customers.end() ? nullptr : &*it;
    }
    pendingCustomer_.clear();
    customerMatches_.clear();
    if (!c) {
        CustomerRecord fresh;
        fresh.id = "c" + std::to_string(now()) + "-" + std::to_string(QRandomGenerator::global()->bounded(1000, 9999));
        fresh.createdAt = now();
        s_->customers.push_back(fresh);
        c = &s_->customers.back();
    }
    c->name = name;
    c->phone = phone;
    // Only the details given: a takeout's name and phone don't wipe an email.
    if (record.contains(u"email"_s))
        c->email = email;
    if (record.contains(u"address"_s))
        c->address = text(u"address");
    if (record.contains(u"note"_s))
        c->note = text(u"note");
    // Their prices are a manager's decision too.
    if (record.contains(u"sourcePrice"_s) || record.contains(u"preferentialPercent"_s)) {
        const bool src = record.value(u"sourcePrice"_s, c->sourcePrice).toBool();
        const double pct = record.value(u"preferentialPercent"_s, c->preferentialPercent).toDouble();
        if (!(pct >= 0 && pct <= 100))
            return fail(tr("The preferential discount is a percent, 0 to 100."));
        if (src != c->sourcePrice || pct != c->preferentialPercent) {
            if (!require(perm::Manager, tr("Customer prices")))
                return false;
            logChange(tr("Customers"), qs(c->name), tr("Prices"),
                      u"%1 / %2%"_s.arg(c->sourcePrice ? u"source price"_s : u"-"_s).arg(c->preferentialPercent),
                      u"%1 / %2%"_s.arg(src ? u"source price"_s : u"-"_s).arg(pct));
            c->sourcePrice = src;
            c->preferentialPercent = pct;
        }
    }
    // One of the staff (owner 2026-12-21): a manager's decision; their purchases are Employee sales.
    if (record.contains(u"employee"_s)) {
        const bool staff = record.value(u"employee"_s).toBool();
        if (staff != c->employee) {
            if (!require(perm::Manager, tr("Marking a customer as staff")))
                return false;
            logChange(tr("Customers"), qs(c->name), tr("Employee"), c->employee ? tr("Yes") : tr("No"), staff ? tr("Yes") : tr("No"));
            c->employee = staff;
        }
    }
    // Tax exempt (owner 2026-11-30): a manager's decision, with the certificate on file.
    if (record.contains(u"taxExempt"_s)) {
        QString kind = record.value(u"taxExempt"_s).toString();
        if (kind != u"resale"_s && kind != u"nonprofit"_s && kind != u"outOfState"_s)
            kind.clear();
        const QString cert = record.value(u"taxExemptCert"_s).toString().trimmed();
        QString expires = record.value(u"taxExemptExpires"_s).toString().trimmed();
        if (!expires.isEmpty()) {
            QDate d = QDate::fromString(expires, u"yyyy-MM-dd"_s);
            if (!d.isValid())
                d = QDate::fromString(expires, u"M/d/yyyy"_s);
            if (!d.isValid())
                return fail(tr("The certificate's expiry date: 2027-12-31 or 12/31/2027."));
            expires = d.toString(u"yyyy-MM-dd"_s);
        }
        if (kind != qs(c->taxExempt) || cert != qs(c->taxExemptCert) || expires != qs(c->taxExemptExpires)) {
            if (!require(perm::Manager, tr("Tax exempt customers")))
                return false;
            logChange(tr("Customers"), qs(c->name), tr("Tax exempt"),
                      u"%1 %2 %3"_s.arg(qs(c->taxExempt), qs(c->taxExemptCert), qs(c->taxExemptExpires)).trimmed(),
                      u"%1 %2 %3"_s.arg(kind, cert, expires).trimmed());
            c->taxExempt = ss(kind);
            c->taxExemptCert = ss(cert);
            c->taxExemptExpires = ss(expires);
        }
    }
    // House accounts are a manager's decision.
    if (record.contains(u"houseAccount"_s) || record.contains(u"accountLimit"_s)) {
        const bool wants = record.value(u"houseAccount"_s, c->houseAccount).toBool();
        const Money limit = record.contains(u"accountLimit"_s)
            ? Money::fromCents(record.value(u"accountLimit"_s).toLongLong()) : c->accountLimit;
        if ((wants != c->houseAccount || limit != c->accountLimit)) {
            if (!require(perm::Manager, tr("House accounts")))
                return false;
            if (!wants && c->accountBalance.cents() != 0)
                return fail(tr("%1 still owes %2 on their account.").arg(qs(c->name), format(c->accountBalance)));
            c->houseAccount = wants;
            c->accountLimit = limit.cents() > 0 ? limit : Money();
        }
    }
    selectedCustomer_ = c->id;
    saveCustomerRecord(*c);
    // On the open check unless it is someone else's.
    if (Check *open = current(); open && (open->customerId.empty() || open->customerId == c->id)) {
        open->customerId = c->id;
        open->customer = {c->name, c->phone, c->address, c->note};
        changed(*open);
    }
    emit notice(tr("Saved %1").arg(qs(name.empty() ? phone : name)));
    emit checkChanged();
    return true;
}

// The customer typed on a takeout / delivery check goes on file too.
void PosService::rememberCustomer(Check &c)
{
    if (c.customer.empty() || (c.customer.name.empty() && c.customer.phone.empty()))
        return;
    if (!c.customerId.empty()) {
        if (CustomerRecord *r = s_->customer(c.customerId)) {
            r->name = c.customer.name;
            r->phone = c.customer.phone;
            r->address = c.customer.address;
            r->note = c.customer.note;
            saveCustomerRecord(*r);
            return;
        }
    }
    const QVariantMap record{{u"name"_s, qs(c.customer.name)}, {u"phone"_s, qs(c.customer.phone)},
                             {u"address"_s, qs(c.customer.address)}, {u"note"_s, qs(c.customer.note)},
                             {u"onDuplicate"_s, u"match"_s}};
    saveCustomer(record);
}

QVariantMap PosService::customerDuplicate() const
{
    if (!user() || customerMatches_.isEmpty())
        return {};
    return {{u"name"_s, pendingCustomer_.value(u"name"_s).toString().trimmed().isEmpty()
                 ? (pendingCustomer_.value(u"firstName"_s).toString() + u" "_s + pendingCustomer_.value(u"lastName"_s).toString()).trimmed()
                 : pendingCustomer_.value(u"name"_s).toString().trimmed()},
            {u"phone"_s, pendingCustomer_.value(u"phone"_s)}, {u"email"_s, pendingCustomer_.value(u"email"_s)},
            {u"editing"_s, !pendingCustomer_.value(u"id"_s).toString().isEmpty()}, {u"matches"_s, customerMatches_}};
}

bool PosService::resolveCustomerDuplicate(const QString &choice, const QString &id)
{
    if (customerMatches_.isEmpty())
        return false;
    const bool listed = std::ranges::any_of(customerMatches_, [&](const QVariant &m) { return m.toMap().value(u"id"_s).toString() == id; });
    QVariantMap record = pendingCustomer_;
    if (choice == u"cancel") {
        pendingCustomer_.clear();
        customerMatches_.clear();
        emit checkChanged();
        return true;
    }
    if ((choice == u"use" || choice == u"update") && !listed)
        return fail(tr("Choose one of the customers on file."));
    if (choice == u"use") {
        pendingCustomer_.clear();
        customerMatches_.clear();
        const Check *open = current();
        const bool ok = open && open->status == CheckStatus::Open && open->customerId.empty() ? useCustomer(id) : selectCustomer(id);
        emit checkChanged();
        return ok;
    }
    if (choice == u"update") {
        record.insert(u"id"_s, id);
        record.insert(u"onDuplicate"_s, u"skip"_s);
        return saveCustomer(record);
    }
    if (choice == u"new") {
        record.insert(u"onDuplicate"_s, u"skip"_s);   // a new one, or the edit as typed
        return saveCustomer(record);
    }
    return fail(tr("Use, update, new or cancel."));
}

// --- gift cards ---------------------------------------------------------------------------

QVariantMap PosService::giftCardInfo() const
{
    if (!user()) return {};
    if (giftCardNumber_.isEmpty())
        return {{u"found"_s, false}, {u"sold"_s, giftCardsSold_}, {u"buyerMatch"_s, giftBuyerMatch_}};
    // A card's PIN is for managers only (owner's decision, 2026-11-04): others
    // see "••••" and can't find a card by its PIN.
    const bool showPin = can(u"manager"_s);
    const auto pinText = [showPin](const GiftCard &c) {
        return c.pin.empty() ? QString() : showPin ? qs(c.pin) : u"••••"_s;
    };
    auto cardMap = [this, &pinText](const GiftCard &c) -> QVariantMap {
        return {{u"number"_s, qs(c.number)}, {u"pin"_s, pinText(c)}, {u"issuedTo"_s, qs(c.issuedTo)},
                {u"purchasedBy"_s, qs(c.purchasedBy)}, {u"balance"_s, format(c.balance)},
                {u"balanceCents"_s, qint64(c.balance.cents())}, {u"issued"_s, whenText(c.issuedAt)},
                {u"location"_s, qs(c.issuedLocation)}, {u"closed"_s, c.closed}, {u"active"_s, c.activated()}};
    };
    const GiftCard *g = s_->giftCard(ss(giftCardNumber_));
    QVariantList matches;
    if (!g) {
        QString qClean = giftCardNumber_.toLower(); qClean.replace(u',' , u' '); const QStringList toks = qClean.simplified().split(u' ', Qt::SkipEmptyParts);
        std::vector<const GiftCard *> hits;
        for (const GiftCard &c : s_->giftCards) {
            const QString hay = (qs(c.number) + u" "_s + (showPin ? qs(c.pin) : QString()) + u" "_s + qs(c.issuedTo) + u" "_s + qs(c.purchasedBy)).toLower();
            bool ok = !toks.isEmpty();
            for (const QString &tk : toks) if (!hay.contains(tk)) { ok = false; break; }
            if (ok) hits.push_back(&c);
        }
        std::sort(hits.begin(), hits.end(), [](const GiftCard *a, const GiftCard *b) {
            return (a->balance.cents() > 0) != (b->balance.cents() > 0) ? a->balance.cents() > b->balance.cents() : a->number < b->number;
        });
        for (std::size_t i = 0; i < std::min<std::size_t>(hits.size(), 100); ++i) matches.append(cardMap(*hits[i]));
        if (hits.size() == 1) g = hits[0];
    } else { matches.append(cardMap(*g)); }
    QVariantMap m{{u"number"_s, g ? qs(g->number) : giftCardNumber_}, {u"found"_s, g != nullptr},
                  {u"display"_s, lastFour(g ? g->number : ss(giftCardNumber_))}, {u"matches"_s, matches},
                  {u"active"_s, g && g->activated()}, {u"ask"_s, giftCardAsk_}, {u"valid"_s, g || !looksMistyped(giftCardNumber_)},
                  {u"sold"_s, giftCardsSold_}, {u"buyerMatch"_s, giftBuyerMatch_}};
    if (!g) return m;
    m.insert(u"pin"_s, pinText(*g)); m.insert(u"issuedTo"_s, qs(g->issuedTo)); m.insert(u"purchasedBy"_s, qs(g->purchasedBy));
    m.insert(u"balance"_s, format(g->balance)); m.insert(u"balanceCents"_s, qint64(g->balance.cents())); m.insert(u"issued"_s, whenText(g->issuedAt));
    m.insert(u"location"_s, qs(g->issuedLocation)); m.insert(u"closed"_s, g->closed);
    m.insert(u"replacedBy"_s, g->replacedBy.empty() ? QString() : lastFour(g->replacedBy));
    QVariantList history;
    for (auto it = g->history.rbegin(); it != g->history.rend() && history.size() < 12; ++it)
        history.append(QVariantMap{{u"at"_s, whenText(it->at)}, {u"amount"_s, format(it->amount)}, {u"what"_s, qs(it->what)}});
    m.insert(u"history"_s, history);
    const std::int64_t below = s_->settings.giftCardCashBelowCents;
    m.insert(u"cashOut"_s, below > 0 && g->balance.cents() > 0 && g->balance.cents() < below);
    m.insert(u"cashOutBelow"_s, below > 0 ? format(Money::fromCents(below)) : QString());
    return m;
}

bool PosService::cashOutGiftCard()
{
    if (!require(perm::Settle, tr("Cashing out a gift card")))
        return false;
    GiftCard *g = giftCardNumber_.isEmpty() ? nullptr : s_->giftCard(ss(giftCardNumber_));
    if (!g)
        return fail(tr("Look up the card first."));
    const std::int64_t below = s_->settings.giftCardCashBelowCents;
    if (below <= 0)
        return fail(tr("This store doesn't cash out gift cards (Store Settings -> Staff hours)."));
    if (g->balance.cents() <= 0)
        return fail(tr("The card is empty."));
    if (g->balance.cents() >= below)
        return fail(tr("Only balances under %1 are cashed out.").arg(format(Money::fromCents(below))));
    DrawerSession *d = serverBank() ? ensureMyBank() : myDrawer();
    if (!d)
        return fail(noDrawerMessage());
    const Money amount = g->balance;
    CashMovement m;
    m.id = d->nextMovementId++;
    m.kind = CashMovement::Kind::Payout;
    m.amount = amount;
    m.reason = ss(tr("Gift card %1 cashed out").arg(lastFour(g->number)));
    m.category = ss(tr("Gift card cash back"));
    m.by = user()->name;
    m.at = now();
    d->movements.push_back(m);
    g->post(now(), Money::fromCents(-amount.cents()), ss(tr("Cashed out")), 0, "cashout");
    saveGiftCardRecord(*g);
    if (s_->sink)
        s_->sink->saveDrawer(*d);
    if (s_->printer && !serverBank() && terminalHasDrawer())
        openCashDrawer();
    emit notice(tr("Give the guest %1 in cash: the card is empty now.").arg(format(amount)));
    emit s_->drawerChanged();
    emit s_->dayChanged();
    emit checkChanged();
    return true;
}

// A manager moves a card's whole balance to another card (a lost card replaced, or two cards combined).
// The old card is closed for good: it can't be spent or reloaded, and money owed back to it (an undone
// payment) goes to the new card. Both cards' history shows the move.
bool PosService::transferGiftCard(const QString &fromNumber, const QString &toNumber)
{
    if (!require(perm::Manager, tr("Moving a gift card's balance")))
        return false;
    const QString fromN = cleanNumber(fromNumber.isEmpty() ? giftCardNumber_ : fromNumber);
    const QString toN = cleanNumber(toNumber);
    GiftCard *from = s_->giftCard(ss(fromN));
    if (!from)
        return fail(tr("Look up the old card first."));
    if (from->closed)
        return fail(tr("Card %1 was already moved to %2.").arg(lastFour(from->number), lastFour(from->replacedBy)));
    if (from->balance.cents() <= 0)
        return fail(tr("Card %1 is empty: nothing to move.").arg(lastFour(from->number)));
    if (toN.size() < 4)
        return fail(tr("Swipe or type the new card's number."));
    if (toN == fromN)
        return fail(tr("That's the same card."));
    for (const auto &[id, c] : s_->open) {
        for (const OrderLine &l : c.lines)
            if (l.isGiftCard() && !l.voided && (l.giftCardNumber() == ss(fromN) || l.giftCardNumber() == ss(toN)))
                return fail(tr("Card %1 is on open check #%2: finish or void that first.").arg(lastFour(l.giftCardNumber())).arg(c.id));
    }
    GiftCard *to = s_->giftCard(ss(toN));
    if (to && to->closed)
        return fail(tr("Card %1 is closed: use another card.").arg(lastFour(to->number)));
    if (!to && looksMistyped(toN))
        return fail(tr("%1 isn't a valid card number (check the digits).").arg(toN));
    const Money amount = from->balance;
    if ((to ? to->balance : Money()) + amount > Money::fromCents(kMaxGiftCardCents))
        return fail(tr("A gift card can hold up to %1.").arg(format(Money::fromCents(kMaxGiftCardCents))));
    const std::string where = cardLocation(s_->settings.giftCardLocation, s_->settings.storeName);
    const std::string who = user() ? user()->name : std::string();
    if (!to) {
        s_->giftCards.push_back({ss(toN), Money(), now(), {}});
        to = &s_->giftCards.back();
        from = s_->giftCard(ss(fromN));   // the vector may have moved
        to->issuedLocation = where;
        to->pin = from->pin;
        to->typeCode = from->typeCode;
    }
    if (to->purchasedBy.empty()) to->purchasedBy = from->purchasedBy;
    if (to->issuedTo.empty()) to->issuedTo = from->issuedTo;
    from->post(now(), Money::fromCents(-amount.cents()),
               ss(tr("Moved to card %1 at %2 by %3").arg(lastFour(to->number), qs(where), qs(who))), 0, "transfer");
    from->closed = true;
    from->replacedBy = to->number;
    to->post(now(), amount, ss(tr("Moved from card %1 at %2 by %3").arg(lastFour(from->number), qs(where), qs(who))), 0, "transfer");
    saveGiftCardRecord(*from);
    saveGiftCardRecord(*to);
    giftCardNumber_ = qs(to->number);
    emit notice(tr("%1 moved from card %2 to card %3; card %2 is closed").arg(format(amount), lastFour(from->number), lastFour(to->number)));
    emit checkChanged();
    return true;
}

bool PosService::lookupGiftCard(const QString &number, bool ask)
{
    if (!require(perm::Order, tr("Gift cards"))) return false;
    const std::string swiped = core::cardFromSwipe(number.toStdString());   // a swipe typed in the box
    const QString q = swiped.empty() ? number.trimmed() : QString::fromStdString(swiped);
    giftCardAsk_ = false;
    giftBuyerMatch_.clear();
    if (q.isEmpty()) { giftCardNumber_.clear(); emit checkChanged(); return false; }
    const QString digits = cleanNumber(q);
    giftCardNumber_ = (digits.size() == q.size() && digits.size() >= 4) ? digits : q;
    // A whole card number that was never sold: not on file, or a blank from the stock (owner 2027-01-01).
    if (ask && giftCardNumber_ == digits) {
        const GiftCard *g = s_->giftCard(ss(digits));
        const Check *c = currentCheck();
        const bool onCheck = c && std::ranges::any_of(c->lines, [&](const OrderLine &l) {
            return l.isGiftCard() && !l.voided && l.giftCardNumber() == ss(digits); });
        giftCardAsk_ = !onCheck && (g ? !g->activated() : digits.size() >= 8);
    }
    // A subscription card shown during a sale: the check is its subscriber's, so subscription-only
    // promotions come off it.
    if (Check *c = current(); c && c->status == CheckStatus::Open && digits.startsWith(u'9')) {
        const GiftCard *g = s_->giftCard(ss(digits));
        if (g && !g->closed && c->subscriptionCard != g->number) {
            c->subscriptionCard = g->number;
            if (c->customerId.empty() && !g->customerId.empty())   // its customer goes on the check too
                if (const CustomerRecord *r = s_->customer(g->customerId)) {
                    c->customerId = r->id;
                    c->customer = {r->name, r->phone, r->address, r->note};
                }
            noteEvent(*c, tr("Subscription card %1").arg(lastFour(g->number)), "subscription");
            emit notice(tr("Subscription %1 on check #%2: subscription discounts apply").arg(lastFour(g->number)).arg(c->id));
            changed(*c);
            return true;
        }
    }
    emit checkChanged();
    return true;
}

// Why `amount` can't go on card `n` (digits; "": a number will be made up); "" when it can.
QString PosService::giftSaleProblem(const QString &n, Money amount) const
{
    const GiftCard *g = n.isEmpty() ? nullptr : s_->giftCard(ss(n));
    if (!n.isEmpty() && n.size() < 4)
        return tr("The card number is too short.");
    if (g && g->closed)
        return tr("Card %1 was replaced by %2: it can't be reloaded.").arg(lastFour(g->number), lastFour(g->replacedBy));
    if (!g && looksMistyped(n))
        return tr("%1 isn't a valid card number (check the digits).").arg(n);
    if (amount.cents() <= 0)
        return tr("Enter the amount to put on the card.");
    if ((g ? g->balance : Money()) + amount > Money::fromCents(kMaxGiftCardCents))
        return tr("A gift card can hold up to %1.").arg(format(Money::fromCents(kMaxGiftCardCents)));
    if (const Check *c = currentCheck(); c && !n.isEmpty())
        for (const OrderLine &l : c->lines)
            if (l.isGiftCard() && !l.voided && l.giftCardNumber() == ss(n))
                return tr("Card %1 is already on this check.").arg(lastFour(ss(n)));
    return {};
}

bool PosService::activateGiftCard(const QVariantMap &sale)
{
    if (!require(perm::Order, tr("Selling gift cards")))
        return false;
    const auto text = [&](const QString &key) { return sale.value(key).toString().simplified(); };
    const QString number = cleanNumber(text(u"number"_s));
    const qint64 cents = sale.value(u"amountCents"_s).toLongLong();
    giftBuyerMatch_.clear();
    // Everything is checked before a customer or a check is made.
    if (const QString why = giftSaleProblem(number, Money::fromCents(cents)); !why.isEmpty())
        return fail(why);
    const QString forFirst = text(u"forFirst"_s), forLast = text(u"forLast"_s);
    if (forFirst.isEmpty() || forLast.isEmpty())
        return fail(tr("Enter the first and last name of who the card is for."));

    const Check *open = currentCheck();
    const bool hasBuyer = open && (!open->customerId.empty() || !open->customer.name.empty());
    if (!hasBuyer) {
        const QString first = text(u"buyerFirst"_s), last = text(u"buyerLast"_s), phone = text(u"buyerPhone"_s);
        if (first.isEmpty() || last.isEmpty())
            return fail(tr("Enter the purchaser's first and last name."));
        const std::string name = ss(first + u' ' + last), digits = CustomerRecord::digits(ss(phone));
        if (!phone.isEmpty() && digits.size() < 7)
            return fail(tr("The purchaser's phone number is too short."));
        std::string buyerId;
        if (!digits.empty()) {
            const std::string chosen = ss(text(u"buyerId"_s));
            const CustomerRecord *same = nullptr, *other = nullptr;
            for (const CustomerRecord &r : s_->customers) {
                if (CustomerRecord::digits(r.phone) != digits)
                    continue;
                if (r.id == chosen || qs(r.name).compare(qs(name), Qt::CaseInsensitive) == 0) {
                    same = &r;
                    break;
                }
                if (!other)
                    other = &r;
            }
            if (!same && other) {   // never merged silently: the cashier asks
                giftBuyerMatch_ = {{u"id"_s, qs(other->id)}, {u"name"_s, qs(other->name.empty() ? other->phone : other->name)}, {u"phone"_s, qs(other->phone)}};
                emit checkChanged();
                return false;
            }
            if (same)
                buyerId = same->id;
        }
        if (!current() && !startCheck(CheckType::Quick))
            return false;
        if (buyerId.empty()) {
            CustomerRecord fresh;
            fresh.id = "c" + std::to_string(now()) + "-" + std::to_string(QRandomGenerator::global()->bounded(1000, 9999));
            fresh.createdAt = now();
            fresh.name = name;
            fresh.phone = ss(phone);
            buyerId = fresh.id;
            s_->customers.push_back(fresh);
            saveCustomerRecord(fresh);
        }
        if (!useCustomer(qs(buyerId)))
            return false;
    }
    return sellGiftCard(number, cents, {}, forFirst + u' ' + forLast);
}

bool PosService::sellGiftCard(const QString &number, qint64 amountCents, const QString &purchasedBy, const QString &issuedTo)
{
    if (!require(perm::Order, tr("Selling gift cards")))
        return false;
    QString n = cleanNumber(number);
    if (n.isEmpty()) {   // no card in hand: make up a number (printed on the receipt): 6, 10 random digits, a check digit
        do {
            n = u"6"_s;
            for (int i = 0; i < 10; ++i)
                n += QChar(u'0' + QRandomGenerator::global()->bounded(10));
            for (int d = 0; d < 10; ++d)
                if (luhnOk(n + QChar(u'0' + d))) {
                    n += QChar(u'0' + d);
                    break;
                }
        } while (s_->giftCard(ss(n)));
    }
    const Money amount = Money::fromCents(amountCents > 0 ? amountCents : entry_.toLongLong());
    if (const QString why = giftSaleProblem(n, amount); !why.isEmpty())
        return fail(why);
    const GiftCard *existing = s_->giftCard(ss(n));
    const bool newSubscription = n.startsWith(u'9') && !existing;
    if (newSubscription && (!current() || current()->customerId.empty()))
        return fail(tr("A subscription card needs its customer: put the customer on the check first (Customers…)."));
    if (!current() && !startCheck(CheckType::Quick))
        return false;
    Check *c = current();
    MenuItem card;
    card.id = "giftcard:" + ss(n);
    card.name = ss((existing && existing->activated() ? tr("Gift Card reload %1") : tr("Gift Card %1")).arg(lastFour(ss(n))));
    card.price = amount;
    card.taxClass = TaxClass::None;
    card.family = "giftcards";
    OrderLine &l = c->addItem(card);
    stampNewLine(l);   // who sold the card (no cost)
    if (GiftCard *g = s_->giftCard(ss(n)); g && g->activated()) {   // a blank one: when the check is paid
        if (!purchasedBy.trimmed().isEmpty()) g->purchasedBy = ss(purchasedBy.trimmed());
        if (!issuedTo.trimmed().isEmpty()) g->issuedTo = ss(issuedTo.trimmed());
        saveGiftCardRecord(*g);
    }
    if (!issuedTo.trimmed().isEmpty())   // Purchased For, kept until the card goes live
        c->giftCardFor[ss(n)] = ss(issuedTo.trimmed());
    selectedLine_ = l.id;
    giftCardNumber_ = n;
    giftCardAsk_ = false;
    giftBuyerMatch_.clear();
    ++giftCardsSold_;
    entry_.clear();
    emit entryChanged();
    emit notice(tr("%1 on %2; it works once this check is paid").arg(format(amount), lastFour(ss(n))));
    changed(*c);
    return true;
}

const Tender &PosService::tenderOfKind(TenderKind kind, const char *id, const QString &name) const
{
    for (const Tender &t : s_->settings.tenders) {
        if (t.kind == kind)
            return t;
    }
    static std::map<TenderKind, Tender> fallback;
    Tender &t = fallback[kind];
    t = {id, ss(name), kind, 0};
    return t;
}

bool PosService::payWithGiftCard(const QString &number, qint64 amountCents)
{
    if (!require(perm::Settle, tr("Taking payments")))
        return false;
    Check *c = current();
    if (!c)
        return fail(tr("No check is open."));
    if (c->training)
        return fail(tr("Practice checks can't use a real gift card."));
    const QString n = cleanNumber(number.isEmpty() ? giftCardNumber_ : number);
    GiftCard *g = s_->giftCard(ss(n));
    if (!g)
        return fail(tr("Gift card %1 isn't active. Cards work once the check that sold them is paid.")
                        .arg(lastFour(ss(n))));
    if (g->closed)
        return fail(tr("Card %1 was replaced by %2: use the new card.").arg(lastFour(g->number), lastFour(g->replacedBy)));
    if (g->balance.cents() <= 0)
        return fail(tr("Gift card %1 is empty.").arg(lastFour(ss(n))));
    const Money due = c->totals(s_->settings.tax).balance;
    if (due.cents() <= 0)
        return fail(tr("Nothing is owed on this check."));
    Money amount = amountCents > 0 ? Money::fromCents(amountCents)
                 : !entry_.isEmpty() ? Money::fromCents(entry_.toLongLong()) : due;
    amount = std::min({amount, due, g->balance});
    if (amount.cents() <= 0)
        return fail(tr("Enter an amount."));
    Payment &p = c->addPayment(tenderOfKind(TenderKind::GiftCard, "gift", tr("Gift Card")), amount);
    stampPayment(p);
    p.reference = g->number;
    g->post(now(), -amount, ss(tr("Paid check #%1").arg(c->id)), c->id, "spend");
    saveGiftCardRecord(*g);
    giftCardNumber_ = n;
    entry_.clear();
    emit entryChanged();
    emit notice(tr("%1 from gift card %2; %3 left on it").arg(format(amount), lastFour(g->number), format(g->balance)));
    changed(*c);
    return true;
}

// --- house accounts -------------------------------------------------------------------------

bool PosService::chargeHouseAccount(Check &c, const Tender &t, Money amount)
{
    if (c.training)
        return fail(tr("Practice checks can't charge a real account."));
    CustomerRecord *r = s_->customer(c.customerId);
    if (!r)
        return fail(tr("Put the customer on the check first (Customers)."));
    if (!r->houseAccount)
        return fail(tr("%1 has no house account.").arg(qs(r->name)));
    if (amount > r->accountRoom())
        return fail(tr("That's over %1's limit: %2 left on the account.").arg(qs(r->name), format(r->accountRoom())));
    Payment &p = c.addPayment(t, amount);
    stampPayment(p);
    p.reference = r->id;
    r->post(now(), amount, ss(tr("Check #%1").arg(c.id)), c.id, "charge");
    saveCustomerRecord(*r);
    emit notice(tr("%1 charged to %2's account (owes %3)").arg(format(amount), qs(r->name), format(r->accountBalance)));
    changed(c);
    return true;
}

bool PosService::payOnAccount(const QString &method, qint64 amountCents)
{
    if (!require(perm::Settle, tr("Account payments")))
        return false;
    CustomerRecord *r = s_->customer(selectedCustomer_);
    if (!r || !r->houseAccount)
        return fail(tr("Choose a customer with a house account."));
    if (r->accountBalance.cents() <= 0)
        return fail(tr("%1 owes nothing.").arg(qs(r->name)));
    Money amount = amountCents > 0 ? Money::fromCents(amountCents)
                 : entry_.isEmpty() ? r->accountBalance : Money::fromCents(entry_.toLongLong());
    amount = std::min(amount, r->accountBalance);
    if (amount.cents() <= 0)
        return fail(tr("Enter an amount."));
    const bool cash = method == u"cash";
    if (cash) {   // the cash goes in the drawer (or the bank) like a paid in
        DrawerSession *d = serverBank() ? ensureMyBank() : myDrawer();
        if (!d)
            return fail(noDrawerMessage());
        CashMovement m;
        m.id = d->nextMovementId++;
        m.kind = CashMovement::Kind::PaidIn;
        m.amount = amount;
        m.reason = ss(tr("Account payment: %1").arg(qs(r->name)));
        m.by = user()->name;
        m.at = now();
        d->movements.push_back(m);
        if (s_->sink)
            s_->sink->saveDrawer(*d);
        if (s_->printer && !serverBank() && terminalHasDrawer())
            openCashDrawer();
        emit s_->drawerChanged();
    }
    r->post(now(), -amount, ss(cash ? tr("Payment (cash), %1").arg(qs(user()->name))
                                   : tr("Payment (card), %1").arg(qs(user()->name))), 0, "payment");
    saveCustomerRecord(*r);
    entry_.clear();
    emit entryChanged();
    emit notice(tr("%1 paid on %2's account; %3 still owed").arg(format(amount), qs(r->name), format(r->accountBalance)));
    emit s_->dayChanged();
    return true;
}

// --- when checks close, reopen, or lose a payment -------------------------------------------

void PosService::returnPayment(const Check &c, const Payment &p)
{
    if (p.kind == TenderKind::GiftCard) {
        GiftCard *g = s_->giftCard(p.reference);
        if (g && g->closed && !g->replacedBy.empty())   // its balance moved: the money goes to the new card
            if (GiftCard *to = s_->giftCard(g->replacedBy))
                g = to;
        if (g) {
            g->post(now(), p.amount, ss(tr("Back from check #%1").arg(c.id)), c.id, "refund");
            saveGiftCardRecord(*g);
        }
    } else if (p.reference.starts_with("reward:")) {   // the points go back
        if (CustomerRecord *r = s_->customer(c.customerId)) {
            r->points += std::stoi(p.reference.substr(7));
            saveCustomerRecord(*r);
        }
    } else if (p.kind == TenderKind::HouseAccount) {
        if (CustomerRecord *r = s_->customer(p.reference)) {
            r->post(now(), -p.amount, ss(tr("Charge removed, check #%1").arg(c.id)), c.id, "uncharge");
            saveCustomerRecord(*r);
        }
    }
}

void PosService::applyCloseEffects(Check &c)
{
    for (const OrderLine &l : c.lines) {
        if (!l.isGiftCard() || l.voided)
            continue;
        GiftCard *g = s_->giftCard(l.giftCardNumber());
        const bool fresh = !g || !g->activated();   // new, or a blank one from the stock
        if (!g) {
            s_->giftCards.push_back({l.giftCardNumber(), Money(), now(), {}});
            g = &s_->giftCards.back();
        } else if (fresh) {
            g->issuedAt = now();
        }
        const std::string where = cardLocation(s_->settings.giftCardLocation, s_->settings.storeName);
        if (g->issuedLocation.empty())
            g->issuedLocation = where;
        // Purchased By: the customer on the check; Purchased For: as typed when it was sold.
        if (const auto it = c.giftCardFor.find(l.giftCardNumber()); it != c.giftCardFor.end() && !it->second.empty())
            g->issuedTo = it->second;
        if (g->purchasedBy.empty() || fresh) {
            const CustomerRecord *who = s_->customer(c.customerId);
            const std::string name = who && !who->name.empty() ? who->name : c.customer.name;
            if (!name.empty())
                g->purchasedBy = name;
        }
        if (g->number.starts_with('9') && !c.customerId.empty() && g->customerId.empty())
            g->customerId = c.customerId;   // a subscription card: its customer
        g->post(now(), l.total(), ss((fresh ? tr("Sold on check #%1 at %2") : tr("Reloaded on check #%1 at %2")).arg(c.id).arg(qs(where))), c.id, "sale");
        saveGiftCardRecord(*g);
    }
    earnPoints(c);
    countCouponUses(c, 1);
    countBuydownUses(c, 1);
    letHoldGo(c, tr("Paid another way: held card let go"));
    if (CustomerRecord *r = s_->customer(c.customerId)) {
        ++r->visits;
        r->spent += c.totals(s_->settings.tax).total;
        r->lastVisit = c.closedAt;
        rememberOrder(*r, c);
        saveCustomerRecord(*r);
    }
}

QString PosService::reopenBlocked(const Check &c) const
{
    // A refund already took its share off the day's sales: voiding here as well would take it off twice.
    if (std::ranges::any_of(c.refunds, &Refund::split) || std::ranges::any_of(s_->refundsToday, [&](const Refund &r) {
            return r.split && r.checkId == c.id;
        }))
        return tr("Money was already refunded on this check, and it came off sales. Refund the rest instead of reopening it.");
    for (const OrderLine &l : c.lines) {
        if (!l.isGiftCard() || l.voided)
            continue;
        const GiftCard *g = s_->giftCard(l.giftCardNumber());
        if (g && g->balance < l.total())
            return tr("Gift card %1 from this check has been spent; it can't be taken back.")
                .arg(lastFour(l.giftCardNumber()));
    }
    return {};
}

void PosService::undoCloseEffects(Check &c)
{
    for (const OrderLine &l : c.lines) {
        if (!l.isGiftCard() || l.voided)
            continue;
        if (GiftCard *g = s_->giftCard(l.giftCardNumber())) {
            g->post(now(), -l.total(), ss(tr("Check #%1 reopened").arg(c.id)), c.id, "reopen");
            saveGiftCardRecord(*g);
        }
    }
    takeBackPoints(c);
    countCouponUses(c, -1);
    countBuydownUses(c, -1);
    if (CustomerRecord *r = s_->customer(c.customerId)) {
        r->visits = std::max(0, r->visits - 1);
        r->spent -= c.totals(s_->settings.tax).total;
        saveCustomerRecord(*r);
    }
}

} // namespace vt::app
