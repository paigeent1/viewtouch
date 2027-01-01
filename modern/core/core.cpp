// Implementation of the pure-C++ POS domain (tax, menu, employees, checks).

#include "core/settings.hh"
#include "core/check.hh"
#include "core/waitlist.hh"
#include "core/day.hh"
#include "core/employee.hh"
#include "core/menu.hh"
#include "core/tax.hh"

#include <cmath>
#include <algorithm>
#include <cstdlib>

namespace vt::core {

// --- tax ---------------------------------------------------------------------

std::string toString(TaxClass c)
{
    switch (c) {
    case TaxClass::None: return "none";
    case TaxClass::Food: return "food";
    case TaxClass::Alcohol: return "alcohol";
    case TaxClass::Merchandise: return "merchandise";
    case TaxClass::Room: return "room";
    }
    return "food";
}

TaxClass taxClassFromString(const std::string &s)
{
    if (s == "none") return TaxClass::None;
    if (s == "alcohol") return TaxClass::Alcohol;
    if (s == "merchandise") return TaxClass::Merchandise;
    if (s == "room") return TaxClass::Room;
    return TaxClass::Food;
}

// --- menu --------------------------------------------------------------------

std::string toString(Qualifier q)
{
    switch (q) {
    case Qualifier::None: return "";
    case Qualifier::No: return "no";
    case Qualifier::Lite: return "lite";
    case Qualifier::Extra: return "extra";
    case Qualifier::Side: return "side";
    case Qualifier::Only: return "only";
    case Qualifier::Double: return "double";
    case Qualifier::Sub: return "sub";
    }
    return "";
}

Qualifier qualifierFromString(const std::string &s)
{
    if (s == "no") return Qualifier::No;
    if (s == "lite") return Qualifier::Lite;
    if (s == "extra") return Qualifier::Extra;
    if (s == "side") return Qualifier::Side;
    if (s == "only") return Qualifier::Only;
    if (s == "double") return Qualifier::Double;
    if (s == "sub") return Qualifier::Sub;
    return Qualifier::None;
}

std::string qualifierPrefix(Qualifier q)
{
    switch (q) {
    case Qualifier::None: return "";
    case Qualifier::No: return "No ";
    case Qualifier::Lite: return "Lite ";
    case Qualifier::Extra: return "Extra ";
    case Qualifier::Side: return "Side of ";
    case Qualifier::Only: return "Only ";
    case Qualifier::Double: return "Double ";
    case Qualifier::Sub: return "SUB ";
    }
    return "";
}

Money qualifiedPrice(Money unit, Qualifier q)
{
    switch (q) {
    case Qualifier::No:
    case Qualifier::Lite:
        return Money();
    case Qualifier::Double:
        return unit * 2;
    default:
        return unit;
    }
}

// --- employees -----------------------------------------------------------------

std::set<std::string> permissionsForRole(const std::string &role)
{
    if (role == "admin")
        return {perm::Order, perm::Settle, perm::OthersChecks, perm::Discount, perm::Void, perm::Manager, perm::CloseDay, perm::Admin, perm::PriceBook, perm::EditLayout};
    if (role == "manager")
        return {perm::Order, perm::Settle, perm::OthersChecks, perm::Discount, perm::Void, perm::Manager, perm::CloseDay, perm::EditLayout};
    // Discounts, comps and staff meals need a manager (or their PIN on the spot).
    // The counter takes everyone's payments; a server works their own checks.
    if (role == "cashier")
        return {perm::Order, perm::Settle, perm::OthersChecks};
    if (role == "server" || role == "bartender" || role == "driver")
        return {perm::Order, perm::Settle};
    if (role == "host" || role == "kiosk")
        return {perm::Order};   // the waitlist and seating; guests ordering on their own
    // A busser clocks in and out (and gets a share of the tips).
    return {};
}

// --- day ---------------------------------------------------------------------------

std::string toString(CashMovement::Kind k)
{
    switch (k) {
    case CashMovement::Kind::Payout: return "payout";
    case CashMovement::Kind::PaidIn: return "paidIn";
    case CashMovement::Kind::TipPayout: return "tipPayout";
    case CashMovement::Kind::NoSale: return "noSale";
    }
    return "payout";
}

CashMovement::Kind cashMovementKindFromString(const std::string &s)
{
    if (s == "paidIn") return CashMovement::Kind::PaidIn;
    if (s == "tipPayout") return CashMovement::Kind::TipPayout;
    if (s == "noSale") return CashMovement::Kind::NoSale;
    return CashMovement::Kind::Payout;
}

// --- enums -------------------------------------------------------------------------

std::string toString(CheckType t)
{
    switch (t) {
    case CheckType::DineIn: return "dineIn";
    case CheckType::Takeout: return "takeout";
    case CheckType::Quick: return "quick";
    case CheckType::Delivery: return "delivery";
    case CheckType::Tab: return "tab";
    }
    return "dineIn";
}

CheckType checkTypeFromString(const std::string &s)
{
    if (s == "takeout") return CheckType::Takeout;
    if (s == "quick") return CheckType::Quick;
    if (s == "delivery") return CheckType::Delivery;
    if (s == "tab") return CheckType::Tab;
    return CheckType::DineIn;
}

std::string toString(CheckStatus s)
{
    switch (s) {
    case CheckStatus::Open: return "open";
    case CheckStatus::Closed: return "closed";
    case CheckStatus::Discarded: return "discarded";
    case CheckStatus::Merged: return "merged";
    }
    return "open";
}

CheckStatus checkStatusFromString(const std::string &s)
{
    if (s == "closed") return CheckStatus::Closed;
    if (s == "discarded") return CheckStatus::Discarded;
    if (s == "merged") return CheckStatus::Merged;
    return CheckStatus::Open;
}

std::string toString(TenderKind k)
{
    switch (k) {
    case TenderKind::Cash: return "cash";
    case TenderKind::Card: return "card";
    case TenderKind::Discount: return "discount";
    case TenderKind::GiftCard: return "giftcard";
    case TenderKind::HouseAccount: return "house";
    case TenderKind::Coupon: return "coupon";
    }
    return "cash";
}

std::string toString(Party::Status s)
{
    switch (s) {
    case Party::Status::Booked: return "booked";
    case Party::Status::Waiting: return "waiting";
    case Party::Status::Notified: return "notified";
    case Party::Status::Seated: return "seated";
    case Party::Status::Left: return "left";
    case Party::Status::NoShow: return "noShow";
    }
    return "waiting";
}

Party::Status partyStatusFromString(const std::string &s)
{
    if (s == "booked") return Party::Status::Booked;
    if (s == "notified") return Party::Status::Notified;
    if (s == "seated") return Party::Status::Seated;
    if (s == "left") return Party::Status::Left;
    if (s == "noShow") return Party::Status::NoShow;
    return Party::Status::Waiting;
}

TenderKind tenderKindFromString(const std::string &s)
{
    if (s == "card") return TenderKind::Card;
    if (s == "discount") return TenderKind::Discount;
    if (s == "giftcard") return TenderKind::GiftCard;
    if (s == "house") return TenderKind::HouseAccount;
    if (s == "coupon") return TenderKind::Coupon;
    return TenderKind::Cash;
}

// --- check ---------------------------------------------------------------------------

std::string OrderLine::weightText() const
{
    if (weight <= 0)
        return {};
    // Two decimals unless the scale gave three: "1.25 lb", "0.125 kg".
    std::string digits = std::to_string(weight / 1000) + "." + std::to_string(1000 + weight % 1000).substr(1);
    if (digits.back() == '0')
        digits.pop_back();
    return " " + digits + " " + (weightUnit.empty() ? std::string("lb") : weightUnit);
}

Money OrderLine::total() const
{
    const Money whole = wholeTotal();
    if (!isShare())
        return whole;
    // Even parts; the first |leftover| pieces take a cent more (or less).
    const std::int64_t cents = whole.cents();
    const std::int64_t base = cents / shareOf;
    const std::int64_t left = cents - base * shareOf;
    const std::int64_t extra = share <= std::abs(left) ? (left > 0 ? 1 : -1) : 0;
    return Money::fromCents(base + extra);
}

Money OrderLine::wholeTotal() const
{
    if (voided)
        return Money();
    Money each = qualifiedPrice(unitPrice, qualifier);
    if (weight > 0)   // per pound (or kg...): rounded half up to the cent
        each = Money::fromCents((each.cents() * weight + (each.cents() >= 0 ? 500 : -500)) / 1000);
    for (const Modifier &m : modifiers)
        each += m.price();
    return each * quantity;
}

Money OrderLine::buydownTotal() const
{
    if (voided || buydownId.empty())
        return Money();
    const Money whole = buydownEach * quantity;
    if (!isShare())
        return whole;
    const std::int64_t cents = whole.cents();
    const std::int64_t base = cents / shareOf;
    const std::int64_t left = cents - base * shareOf;
    const std::int64_t extra = share <= std::abs(left) ? (left > 0 ? 1 : -1) : 0;
    return Money::fromCents(base + extra);
}

std::optional<Money> OrderLine::costAtSale() const
{
    bool known = costKnown;
    double each = double(unitCost.cents());
    for (const Modifier &m : modifiers) {
        known = known || m.costKnown;
        each += double(m.unitCost.cents());
    }
    if (!known)
        return std::nullopt;
    // As the stock it uses: the counted pieces, by weight the weight (the recipe is per unit).
    const double times = double(counted()) * (weight > 0 ? double(weight) / 1000.0 : 1.0);
    return Money::fromCents(std::llround(each * times));
}

OrderLine *Check::line(std::int64_t lineId)
{
    auto it = std::ranges::find(lines, lineId, &OrderLine::id);
    return it == lines.end() ? nullptr : &*it;
}

const OrderLine *Check::line(std::int64_t lineId) const
{
    auto it = std::ranges::find(lines, lineId, &OrderLine::id);
    return it == lines.end() ? nullptr : &*it;
}

OrderLine *Check::lastItemLine()
{
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        if (!it->isComment() && !it->sent && !it->voided)
            return &*it;
    }
    return nullptr;
}

OrderLine &Check::addItem(const MenuItem &item, Qualifier q)
{
    OrderLine l;
    l.id = nextLineId++;
    l.itemId = item.id;
    l.name = item.name;
    l.unitPrice = item.price;
    l.taxClass = item.taxClass;
    l.qualifier = q;
    l.printer = item.printer;
    l.station = item.station;
    l.kitchenName = item.kitchenName;
    l.kitchenColor = item.kitchenColor;
    l.allergens = item.allergens;
    l.kitchenHide = item.kitchenHide;
    if (!item.barcodes.empty())
        l.upc = item.barcodes.front();
    l.noDiscount = item.noDiscount;
    l.noStaffDiscount = item.noStaffDiscount;
    if (item.byWeight)
        l.weightUnit = item.weightUnit;
    l.stdDrinks = standardDrinksOf(item);   // frozen: a later ABV change never alters this ring
    lines.push_back(l);
    return lines.back();
}

bool Check::addModifier(std::int64_t lineId, const MenuItem &modifier, Qualifier q)
{
    OrderLine *l = line(lineId);
    if (!l || l->sent || l->voided || l->isComment())
        return false;
    l->modifiers.push_back({modifier.id, modifier.name, modifier.price, q, {}, modifier.kitchenName, modifier.kitchenHide,
                            modifier.station});
    return true;
}

OrderLine &Check::addComment(const std::string &text)
{
    OrderLine l;
    l.id = nextLineId++;
    l.name = text;
    l.taxClass = TaxClass::None;
    lines.push_back(l);
    return lines.back();
}

bool Check::removeLine(std::int64_t lineId)
{
    const OrderLine *l = line(lineId);
    if (!l || l->sent)
        return false;
    std::erase_if(lines, [&](const OrderLine &x) { return x.id == lineId; });
    return true;
}

bool Check::voidLine(std::int64_t lineId)
{
    OrderLine *l = line(lineId);
    if (!l || !l->sent || l->voided)
        return false;
    l->voided = true;
    return true;
}

std::vector<OrderLine> Check::sendable(bool everything) const
{
    std::vector<OrderLine> out;
    for (const OrderLine &l : lines) {
        if (!l.sent && (everything || !held(l)))
            out.push_back(l);
    }
    return out;
}

int Check::heldCount() const
{
    return int(std::ranges::count_if(lines, [this](const OrderLine &l) { return held(l); }));
}

int Check::fireNextCourse()
{
    int next = 0;
    for (const OrderLine &l : lines) {
        if (held(l) && (next == 0 || l.course < next))
            next = l.course;
    }
    if (next > 0)
        firedCourse = next;
    return next;
}

int Check::sendAll(std::int64_t now, bool everything)
{
    if (everything) {
        for (const OrderLine &l : lines)
            firedCourse = std::max(firedCourse, l.course);
    }
    // Each send is one kitchen ticket, told apart by its time: keep them
    // distinct even for two sends within the same millisecond.
    for (const OrderLine &l : lines) {
        if (l.sent && l.sentAt >= now)
            now = l.sentAt + 1;
    }
    int count = 0;
    for (OrderLine &l : lines) {
        if (!l.sent && !held(l)) {
            l.sent = true;
            l.sentAt = now;
            ++count;
        }
    }
    return count;
}

int Check::unsentCount() const
{
    return int(std::ranges::count_if(lines, [](const OrderLine &l) { return !l.sent; }));
}

std::optional<OrderLine> Check::takeLine(std::int64_t lineId)
{
    auto it = std::ranges::find(lines, lineId, &OrderLine::id);
    if (it == lines.end())
        return std::nullopt;
    OrderLine l = std::move(*it);
    lines.erase(it);
    return l;
}

OrderLine &Check::adoptLine(OrderLine line)
{
    line.id = nextLineId++;
    lines.push_back(std::move(line));
    return lines.back();
}

std::optional<OrderLine> Check::takeOne(std::int64_t lineId)
{
    OrderLine *l = line(lineId);
    if (!l)
        return std::nullopt;
    if (l->quantity <= 1 || l->isShare())
        return takeLine(lineId);
    OrderLine one = *l;
    one.quantity = 1;
    --l->quantity;
    return one;
}

std::vector<std::int64_t> Check::shareLine(std::int64_t lineId, int parts, std::int64_t group)
{
    OrderLine *l = line(lineId);
    if (!l || l->isComment() || l->voided || l->isShare() || l->quantity != 1 || parts < 2)
        return {};
    l->share = 1;
    l->shareOf = parts;
    l->shareGroup = group;
    std::vector<std::int64_t> ids{l->id};
    const OrderLine first = *l;
    auto at = std::ranges::find(lines, lineId, &OrderLine::id) + 1;
    for (int i = 2; i <= parts; ++i) {
        OrderLine piece = first;
        piece.id = nextLineId++;
        piece.share = i;
        ids.push_back(piece.id);
        at = lines.insert(at, std::move(piece)) + 1;
    }
    return ids;
}

void Check::absorb(Check &other)
{
    for (OrderLine &l : other.lines)
        adoptLine(std::move(l));
    for (Payment &p : other.payments) {
        p.id = nextPaymentId++;
        payments.push_back(std::move(p));
    }
    other.lines.clear();
    other.payments.clear();
    guests += other.guests;
    rush = rush || other.rush;
    vip = vip || other.vip;
    if (customer.empty())
        customer = other.customer;
}

Payment &Check::addPayment(const Tender &tender, Money amount)
{
    Payment p;
    p.id = nextPaymentId++;
    p.tenderId = tender.id;
    p.tenderName = tender.name;
    p.kind = tender.kind;
    if (tender.kind == TenderKind::Discount) {
        p.percentBp = tender.percentBp;
        p.staffMeal = tender.staffMeal;
    }
    else
        p.amount = amount;
    payments.push_back(p);
    return payments.back();
}

bool Check::removePayment(std::int64_t paymentId)
{
    return std::erase_if(payments, [&](const Payment &p) { return p.id == paymentId; }) > 0;
}

Money Check::changeFrom(const Payment &p, const TaxRates &rates) const
{
    if (p.kind != TenderKind::Cash)
        return {};
    Money change = totals(rates).change;
    for (auto it = payments.rbegin(); it != payments.rend() && change.cents() > 0; ++it) {
        if (it->kind != TenderKind::Cash)
            continue;
        const Money share = it->amount < change ? it->amount : change;
        if (it->id == p.id)
            return share;
        change -= share;
    }
    return {};
}

Money Check::kept(const Payment &p, const TaxRates &rates) const
{
    return p.amount + p.tip - changeFrom(p, rates);
}

Totals Check::totals(const TaxRates &now) const
{
    // A closed check keeps the rates it closed with (closedRates).
    const TaxRates &rates = closedRates ? *closedRates : now;
    Totals t;

    std::map<TaxClass, Money> byClass;
    std::map<TaxClass, Money> discountableByClass;   // None: untaxed lines
    Money discountable, staffDiscountable;   // what percent discounts and staff meals apply to
    // (An item return never: a percent off it would charge the customer.)
    const auto mayDiscount = [](const OrderLine &l) { return !l.voided && !l.isGiftCard() && !l.noDiscount && !l.isReturn(); };
    for (const OrderLine &l : lines) {
        const Money lt = l.total();
        t.items += lt;
        if (mayDiscount(l)) {
            discountable += lt;
            discountableByClass[l.taxClass] += lt;
        }
        if (mayDiscount(l) && !l.noStaffDiscount)
            staffDiscountable += lt;
        if (l.taxClass != TaxClass::None)
            byClass[l.taxClass] += lt;
    }
    t.discountable = discountable;

    // Discounts: only on what may be discounted (items marked No discounts, like
    // cigarettes at the state minimum, and gift cards never), together never more.
    // An item discount comes off its own line; the rest are shared over the check.
    Money shared;
    std::map<TaxClass, Money> onLines;
    std::map<TaxClass, Money> storeOnLines;
    Money storePriceOff;   // (on lines that may not be discounted otherwise: not out of `discountable`)
    Money taxBeforeOff;    // line discounts with tax on the price before them (out of no tax class)
    for (const Payment &p : payments) {
        if (p.kind != TenderKind::Discount)
            continue;
        Money off;
        const OrderLine *line = nullptr;
        const bool storePrice = p.tenderId == kStorePriceTender && p.lineId != 0;
        // A customer's price on a return (owner 2026-12-09: a 35% customer returned cigars and got full price
        // back): the same share comes back off the refund, a negative discount on the return's own line, never
        // more than the line.
        if (p.lineId != 0 && p.reference.starts_with("custprice:")) {
            const auto it = std::ranges::find(lines, p.lineId, &OrderLine::id);
            if (it != lines.end() && it->isReturn()) {
                if (it->voided)
                    continue;
                Money back = p.amount;
                if (back < it->total())
                    back = it->total();
                if (back.cents() >= 0)
                    continue;
                t.discounts += back;
                t.discountBy[p.id] = back;
                onLines[it->taxClass] += back;
                continue;
            }
        }
        if (p.lineId != 0) {
            const auto it = std::ranges::find(lines, p.lineId, &OrderLine::id);
            const bool may = it != lines.end()
                             && (storePrice ? !it->voided && !it->isGiftCard() && !it->isReturn() : mayDiscount(*it));
            if (!may)
                continue;   // its item was voided or can't be discounted: nothing off
            line = &*it;
            const Money base = line->total();
            off = base.percent(p.percentBp) + p.amount;
            if (off > base)
                off = base;
        } else {
            // Percent off what may be discounted, or a fixed amount (rewards, promotions).
            off = (p.staffMeal ? staffDiscountable : discountable).percent(p.percentBp) + p.amount;
        }
        if (storePrice && !mayDiscount(*line)) {
            if (off.cents() <= 0)
                continue;
            t.discounts += off;
            storePriceOff += off;
            t.discountBy[p.id] = off;
            storeOnLines[line->taxClass] += off;
            continue;
        }
        const Money room = discountable - (t.discounts - storePriceOff);
        if (off > room)
            off = room;
        if (off.cents() <= 0)
            continue;
        t.discounts += off;
        t.discountBy[p.id] = off;
        if (p.staffMeal)
            t.staffMeals += off;
        if (line && p.taxBefore)
            taxBeforeOff += off;   // tax stays on the price before it (it still comes off what may be discounted)
        else if (line)
            onLines[line->taxClass] += off;
        else
            shared += off;
    }
    // Buydowns (manufacturer money off a line, core/buydown.hh): off the line's own class; taxed on the
    // reduced price unless the line says tax is on the price before it.
    std::map<TaxClass, Money> buydownOff;
    for (const OrderLine &l : lines) {
        const Money b = l.buydownTotal();
        if (b.cents() == 0)
            continue;
        t.buydowns += b;
        if (!l.buydownTaxBefore)
            buydownOff[l.taxClass] += b;
    }
    t.subtotal = t.items - t.discounts - t.buydowns;

    // The tax classes' share of the discount: an item discount on its own
    // item's class; the check's discounts spread over what may be discounted
    // in proportion (rounding leftovers to the largest), then each class is
    // taxed on its net total.
    Money sharedRoom;
    for (const auto &[cls, amount] : discountableByClass)
        sharedRoom += amount;
    for (const auto &[cls, off] : onLines)
        discountableByClass[cls] -= off;
    sharedRoom = sharedRoom - (t.discounts - shared - storePriceOff - taxBeforeOff);
    Money allocated;
    TaxClass largest = TaxClass::None;
    Money largestAmount;
    bool any = false;
    std::map<TaxClass, Money> discountShare = onLines;
    for (const auto &[cls, off] : storeOnLines)
        discountShare[cls] += off;
    for (const auto &[cls, amount] : discountableByClass) {
        if (!any || amount > largestAmount) {
            largest = cls;
            largestAmount = amount;
            any = true;
        }
        if (sharedRoom.cents() > 0) {
            const Money share = Money::fromCents(shared.cents() * amount.cents() / sharedRoom.cents());
            discountShare[cls] += share;
            allocated += share;
        }
    }
    if (any)
        discountShare[largest] += shared - allocated;
    for (const auto &[cls, off] : buydownOff)
        discountShare[cls] += off;

    // Prices include tax: each class's tax is backed out of its own part of the total (its lines
    // less its share of the discounts), never line by line, so the cents add up to what the guest
    // pays: 2 x $5 at 7.35% is $10.00 = 9.32 + 0.68.
    t.taxIncluded = rates.pricesIncludeTax;
    t.itemsExTax = t.items;
    const bool takeout = type == CheckType::Takeout;
    for (const auto &[cls, amount] : byClass) {
        const std::int64_t ppm = rates.ratePpmFor(cls, takeout);
        if (ppm == 0)
            continue;
        const Money net = amount - discountShare[cls];
        Money tax;
        // Less than nothing in a class (more returned than bought): its tax comes back too
        // (owner 2026-11-19: tax is always refunded with an item return).
        if (rates.pricesIncludeTax) {
            if (net.cents() != 0)
                tax = net - net.withoutTaxPpm(ppm);
            t.itemsExTax -= amount - amount.withoutTaxPpm(ppm);
        } else if (net.cents() != 0) {
            tax = net.ppm(ppm);
        }
        if (tax.cents() != 0)
            t.taxByClass[cls] = tax;
        t.tax += tax;
    }
    if (rates.pricesIncludeTax)
        t.subtotal = t.items - t.discounts - t.buydowns - t.tax;
    // Buydowns without tax: prices including tax, each line's backed out at its class's rate.
    t.buydownsExTax = t.buydowns;
    if (rates.pricesIncludeTax && t.buydowns.cents() != 0) {
        t.buydownsExTax = Money();
        for (const OrderLine &l : lines) {
            const Money b = l.buydownTotal();
            const std::int64_t ppm = l.taxClass == TaxClass::None ? 0 : rates.ratePpmFor(l.taxClass, takeout);
            t.buydownsExTax += ppm == 0 ? b : b.withoutTaxPpm(ppm);
        }
    }
    t.discountsExTax = t.itemsExTax - t.subtotal - t.buydownsExTax;

    // Gratuity: on the (discounted, pre-tax) subtotal, not taxed, added after tax.
    t.gratuity = t.subtotal.cents() > 0 ? t.subtotal.percent(gratuityBp) : Money();   // (none on a refund)
    t.total = t.subtotal + t.tax + t.gratuity;
    for (const Payment &p : payments) {
        t.tips += p.tip;
        if (p.kind != TenderKind::Discount)
            t.paid += p.amount;
        if (p.kind == TenderKind::Cash)
            t.cashPaid += p.amount;
    }
    // Paid in cash where pennies are gone: what was owed when the cash came
    // is rounded to the nearest 5 (10) cents.
    if (rates.cashRoundingCents > 1 && t.cashPaid.cents() > 0) {
        const std::int64_t step = rates.cashRoundingCents;
        const std::int64_t due = (t.total - (t.paid - t.cashPaid)).cents();
        if (due > 0)
            t.rounding = Money::fromCents((due + step / 2) / step * step - due);
    }
    t.balance = t.total + t.rounding - t.paid;
    t.change = t.balance.cents() < 0 ? -t.balance : Money();
    return t;
}

void Check::splitRefund(Refund &r, Money already, const TaxRates &now) const
{
    const Totals t = totals(now);
    const std::int64_t bill = t.total.cents();
    if (bill <= 0 || r.amount.cents() <= 0)
        return;   // (an item return's check: nothing to take back)
    const std::int64_t from = std::clamp<std::int64_t>(already.cents(), 0, bill);
    const std::int64_t to = std::clamp<std::int64_t>(from + r.amount.cents(), 0, bill);
    // The step from what had gone back to what has now: the steps of a whole bill add up to it.
    const auto step = [&](Money whole) { return whole.scaled(to, bill) - whole.scaled(from, bill); };
    r.taxes.clear();
    Money rest = r.amount;
    for (const auto &[cls, tax] : t.taxByClass)
        if (const Money back = step(tax); back.cents() != 0) {
            r.taxes[cls] = back;
            rest -= back;
        }
    r.gratuity = step(t.gratuity);
    r.sales = rest - r.gratuity;
    // Over its lines, by what each sold for: each takes its step of the running total.
    Money all;
    for (const OrderLine &l : lines)
        if (!l.voided && !l.isComment())
            all += lineSales(l, now);
    r.parts.clear();
    r.exempt = Money();
    Money run;
    for (const OrderLine &l : lines) {
        if (l.voided || l.isComment())
            continue;
        const Money own = lineSales(l, now);
        if (own.cents() == 0)
            continue;
        const Money back = all.cents() != 0 ? r.sales.scaled((run + own).cents(), all.cents()) - r.sales.scaled(run.cents(), all.cents())
                                            : Money();
        run += own;
        r.parts.push_back({l.itemId, back, l.isGiftCard(), !l.costAtSale().has_value()});
        if (l.exemptFrom)
            r.exempt += back;
    }
    if (r.parts.empty() || all.cents() == 0)
        r.parts = {{std::string(), r.sales, false, true}};
    r.exemptKind = taxExempt;
    r.soldBy = serverName;
    r.soldOn = closedOn;
    r.split = true;
}

Money Check::lineSales(const OrderLine &line, const TaxRates &now) const
{
    const Money own = line.total();
    const TaxRates &rates = ratesFor(now);
    if (!rates.pricesIncludeTax)
        return own;
    const std::int64_t ppm = rates.ratePpmFor(line.taxClass, type == CheckType::Takeout);
    if (line.taxClass == TaxClass::None || ppm == 0)
        return own;
    // The running total of its class up to it, before and after: each line takes its step of the
    // rounded running total, so the class's lines add up to exactly its sales without tax.
    Money before;
    for (const OrderLine &l : lines) {
        if (&l == &line || l.id == line.id)
            break;
        if (l.taxClass == line.taxClass)
            before += l.total();
    }
    return (before + own).withoutTaxPpm(ppm) - before.withoutTaxPpm(ppm);
}

const std::vector<StateRules> &stateRules()
{
    // code, name, daily OT, daily double, 7th day, meal break by (hours), gift card cash-out under (cents)
    static const std::vector<StateRules> states = {
        {"AL", "Alabama"}, {"AK", "Alaska", 8}, {"AZ", "Arizona"}, {"AR", "Arkansas"},
        {"CA", "California", 8, 12, true, 5, 1000}, {"CO", "Colorado", 12, 0, false, 5, 500},
        {"CT", "Connecticut", 0, 0, false, 7}, {"DE", "Delaware", 0, 0, false, 7}, {"DC", "District of Columbia"},
        {"FL", "Florida"}, {"GA", "Georgia"}, {"HI", "Hawaii"}, {"ID", "Idaho"},
        {"IL", "Illinois", 0, 0, false, 5}, {"IN", "Indiana"}, {"IA", "Iowa"}, {"KS", "Kansas"},
        {"KY", "Kentucky", 0, 0, false, 5}, {"LA", "Louisiana"}, {"ME", "Maine", 0, 0, false, 6, 500},
        {"MD", "Maryland"}, {"MA", "Massachusetts", 0, 0, false, 6, 500}, {"MI", "Michigan"},
        {"MN", "Minnesota", 0, 0, false, 8}, {"MS", "Mississippi"}, {"MO", "Missouri"},
        {"MT", "Montana", 0, 0, false, 0, 500}, {"NE", "Nebraska"}, {"NV", "Nevada", 8, 0, false, 8},
        {"NH", "New Hampshire", 0, 0, false, 5}, {"NJ", "New Jersey", 0, 0, false, 0, 500},
        {"NM", "New Mexico"}, {"NY", "New York", 0, 0, false, 6}, {"NC", "North Carolina"},
        {"ND", "North Dakota", 0, 0, false, 5}, {"OH", "Ohio"}, {"OK", "Oklahoma"},
        {"OR", "Oregon", 0, 0, false, 5, 500}, {"PA", "Pennsylvania"}, {"RI", "Rhode Island", 0, 0, false, 6, 100},
        {"SC", "South Carolina"}, {"SD", "South Dakota"}, {"TN", "Tennessee", 0, 0, false, 6}, {"TX", "Texas"},
        {"UT", "Utah"}, {"VT", "Vermont", 0, 0, false, 0, 100}, {"VA", "Virginia"},
        {"WA", "Washington", 0, 0, false, 5, 500}, {"WV", "West Virginia", 0, 0, false, 6}, {"WI", "Wisconsin"},
        {"WY", "Wyoming"},
    };
    return states;
}

const StateRules *stateRulesFor(const std::string &code)
{
    for (const StateRules &s : stateRules())
        if (code == s.code)
            return &s;
    return nullptr;
}

void applyStateRules(PosSettings &s, const std::string &code)
{
    const StateRules *r = stateRulesFor(code);
    if (!r)
        return;
    s.laborState = r->code;
    s.overtimeWeeklyHours = 40;   // federal, everywhere
    s.overtimeDailyHours = r->dailyOvertime;
    s.doubleTimeDailyHours = r->dailyDouble;
    s.seventhDayRule = r->seventhDay;
    s.mealBreakAfterHours = r->mealBreakAfter;
    s.giftCardCashBelowCents = r->giftCardCashBelowCents;
}

} // namespace vt::core
