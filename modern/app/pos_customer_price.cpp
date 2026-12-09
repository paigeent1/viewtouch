// PosService: a customer's own prices (owner 2026-11-26). A customer record can say "<source> price" (the retail
// lines at the price source's base price: this store's price zone markup taken off) and a preferential percent
// (off items in categories marked Preferential pricing; never No discounts items: cigarettes). While that customer
// is on the check, their discount lines are kept right by themselves, as promotions are: one line per item,
// "<store> price" and "<customer>'s price", worked out again whenever the check changes and gone when the
// customer is taken off. Both on one line: the base price first, then the percent off what is left.

#include "app/pos_json.hh"
#include "app/pos_service.hh"

#include <QDateTime>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

namespace {
constexpr const char *kStoreRef = "custprice:store:";
constexpr const char *kPrefRef = "custprice:pref:";
constexpr const char *kPrefTender = "customer-price";
} // namespace

void PosService::applyCustomerPricing(Check &c)
{
    if (c.status != CheckStatus::Open)
        return;
    const CustomerRecord *who = nullptr;
    if (!c.customerId.empty())
        for (const CustomerRecord &r : s_->customers)
            if (r.id == c.customerId)
                who = &r;
    const bool store = who && who->sourcePrice && !s_->settings.storePricesFrom.empty();
    const bool pref = who && who->preferentialPercent > 0;
    struct Want { std::string ref, tender, name; std::int64_t lineId; Money amount; };
    std::vector<Want> want;
    if (store || pref) {
        std::set<std::string> preferential;
        if (pref)
            for (const MenuCategory &cat : s_->categories())
                if (cat.preferential && !cat.noDiscount)
                    preferential.insert(cat.id);
        const std::string storeName = ss(tr("%1 price").arg(qs(s_->settings.storePricesFrom)));
        const std::string prefName = ss(tr("%1's price").arg(qs(who->name)));
        for (const OrderLine &l : c.lines) {
            // Returns too (owner 2026-12-09): the customer gets back what they paid, so their price comes off
            // the refund the same way (a negative amount; core totals take it off the return's line).
            if (l.voided || l.isComment() || l.isGiftCard() || l.counted() == 0)
                continue;
            const MenuItem *m = findItem(qs(l.itemId));
            if (!m)
                continue;
            Money off;
            // (A store price given by hand, OTHER STORE'S PRICE, counts as this one.)
            const bool byHand = std::ranges::any_of(c.payments, [&](const Payment &p) {
                return p.tenderId == kStorePriceTender && p.lineId == l.id && !p.reference.starts_with(kStoreRef);
            });
            if (store && !byHand && itemIsRetail(*m))
                if (const auto base = basePriceOf(*m); base && *base < l.unitPrice.cents()) {
                    off = Money::fromCents((l.unitPrice.cents() - *base) * l.counted());
                    want.push_back({kStoreRef + std::to_string(l.id), kStorePriceTender, storeName, l.id, off});
                }
            // A return line is always marked no-discount (pos_returns.cpp: a percent off a return would charge them),
            // so for a return it's the menu item's own No discounts that counts.
            if (pref && (l.isReturn() || !l.noDiscount) && !m->noDiscount && preferential.contains(m->family)) {
                const Money left = l.total() - off;
                const Money p = Money::fromCents(std::llround(double(left.cents()) * who->preferentialPercent / 100.0));
                if (p.cents() != 0)
                    want.push_back({kPrefRef + std::to_string(l.id), kPrefTender, prefName, l.id, p});
            }
        }
    }
    // Already as wanted: the payments (and their ids) left alone.
    std::vector<std::pair<std::string, std::int64_t>> have, now;
    for (const Payment &p : c.payments)
        if (p.reference.starts_with("custprice:"))
            have.emplace_back(p.reference, p.amount.cents());
    for (const Want &w : want)
        now.emplace_back(w.ref, w.amount.cents());
    if (have == now)
        return;
    std::erase_if(c.payments, [](const Payment &p) { return p.reference.starts_with("custprice:"); });
    Money total;
    for (const Want &w : want) {
        Payment p;
        p.id = c.nextPaymentId++;
        p.tenderId = w.tender;
        p.tenderName = w.name;
        p.kind = TenderKind::Discount;
        p.amount = w.amount;
        p.lineId = w.lineId;
        p.reference = w.ref;
        stampPayment(p);
        c.payments.push_back(p);
        total += w.amount;
    }
    // Logged with the customer (the audit trail and the Exceptions report: discounts).
    if (who && !want.empty())
        noteEvent(c, tr("Customer prices for %1: %2").arg(qs(who->name), format(total)), "discount", total, ss(qs(who->name)));
}

// A tax-exempt customer (resale, nonprofit, out of state; owner 2026-11-30) on the check: their lines sold without
// tax while their certificate is good, but never cigarettes (the sales tax on them is prepaid when they come in): a
// cigarette category, or a carton. Each exempt line keeps its class in exemptFrom (taxClass None meanwhile), put
// back when the customer is taken off. The tax not charged is one event on the check ("taxExempt"): the EOD
// exception report and its slips; the sales report totals the exempt sales by kind.
void PosService::applyTaxExempt(Check &c)
{
    if (c.status != CheckStatus::Open)
        return;
    const CustomerRecord *who = nullptr;
    if (!c.customerId.empty())
        for (const CustomerRecord &r : s_->customers)
            if (r.id == c.customerId)
                who = &r;
    const std::string today = ss(QDateTime::fromMSecsSinceEpoch(now()).date().toString(u"yyyy-MM-dd"_s));
    const bool exempt = who && !who->taxExempt.empty() && (who->taxExemptExpires.empty() || who->taxExemptExpires >= today);
    std::set<std::string> cigarettes;
    if (exempt)
        for (const MenuCategory &cat : s_->categories())
            if (qs(cat.name).contains(u"cigarette"_s, Qt::CaseInsensitive))
                cigarettes.insert(cat.id);
    bool changedAny = false;
    for (OrderLine &l : c.lines) {
        bool wants = false;
        if (exempt && !l.isComment() && !l.isGiftCard() && !l.carton) {
            const MenuItem *m = l.itemId.empty() ? nullptr : findItem(qs(l.itemId));
            wants = !(m && cigarettes.contains(m->family));
        }
        if (wants && !l.exemptFrom) {
            l.exemptFrom = l.taxClass;
            l.taxClass = TaxClass::None;
            changedAny = true;
        } else if (!wants && l.exemptFrom) {
            l.taxClass = *l.exemptFrom;
            l.exemptFrom.reset();
            changedAny = true;
        }
    }
    const std::string kind = exempt ? who->taxExempt : std::string();
    const std::string cert = exempt ? who->taxExemptCert : std::string();
    // The tax not charged: the check as it would be without the exemption.
    Money notCharged;
    if (exempt) {
        Check full = c;
        for (OrderLine &l : full.lines)
            if (l.exemptFrom) {
                l.taxClass = *l.exemptFrom;
                l.exemptFrom.reset();
            }
        notCharged = full.totals(s_->settings.tax).tax - c.totals(s_->settings.tax).tax;
    }
    const auto ev = std::ranges::find(c.events, std::string("taxExempt"), &CheckEvent::kind);
    if (!changedAny && kind == c.taxExempt && cert == c.taxExemptCert
        && (ev == c.events.end() ? notCharged.cents() == 0 : ev->amount == notCharged))
        return;
    c.taxExempt = kind;
    c.taxExemptCert = cert;
    static const std::map<std::string, QString> kindName = {
        {"resale", tr("resale")}, {"nonprofit", tr("nonprofit")}, {"outOfState", tr("out of state")}};
    const QString what = exempt ? tr("Tax exempt (%1) for %2: %3 tax not charged")
                                      .arg(kindName.contains(kind) ? kindName.at(kind) : qs(kind), qs(who->name), format(notCharged))
                                : QString();
    if (ev != c.events.end()) {
        if (exempt) {   // kept up to date as items are rung (one event a check)
            ev->what = ss(what);
            ev->amount = notCharged;
        } else {
            c.events.erase(ev);
        }
    } else if (exempt && notCharged.cents() != 0) {
        noteEvent(c, what, "taxExempt", notCharged, who->name);
    }
}

} // namespace vt::app
