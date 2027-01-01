#include "print/tickets.hh"
#include "core/receipt_ref.hh"
#include "core/system_discount.hh"

#include <QString>

#include <algorithm>
#include <cstdlib>
#include <sstream>

using namespace vt::core;

namespace vt::print {

namespace {
static std::string fmtCustomerFirstLast(const std::string &name) {
    if (name.empty() || name.find(',') != std::string::npos) return name;
    auto pos = name.find(' ');
    if (pos == std::string::npos) return name;
    return name.substr(0, pos) + ", " + name.substr(pos + 1);
}


std::vector<std::string> splitLines(const std::string &s)
{
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string line; std::getline(in, line);)
        out.push_back(line);
    return out;
}

std::string join(const std::vector<std::string> &v, const std::string &sep)
{
    std::string out;
    for (const std::string &x : v)
        out += (out.empty() ? "" : sep) + x;
    return out;
}

// Accented letters too ("niño" -> "NIÑO").
std::string upper(const std::string &s)
{
    return QString::fromStdString(s).toUpper().toStdString();
}

std::string taxName(TaxClass c, const TicketContext &ctx)
{
    switch (c) {
    case TaxClass::Food: return ctx.tr("Food tax");
    case TaxClass::Alcohol: return ctx.tr("Alcohol tax");
    case TaxClass::Merchandise: return ctx.tr("Merchandise tax");
    case TaxClass::Room: return ctx.tr("Room tax");
    case TaxClass::None: break;
    }
    return ctx.tr("Tax");
}

// Prices include tax: the class's name with the rate it was backed out at ("Alcohol tax 7.35%").
std::string taxLabel(TaxClass c, const Check &check, const Totals &t, const TicketContext &ctx)
{
    std::string name = taxName(c, ctx);
    if (!t.taxIncluded)
        return name;
    const std::int64_t ppm = check.ratesFor(ctx.settings.tax).ratePpm(c);
    const std::string rate = std::to_string(ppm / 10000);
    std::string frac = std::to_string(10000 + ppm % 10000).substr(1);   // 73500 -> "3500" -> "35"
    while (!frac.empty() && frac.back() == '0')
        frac.pop_back();
    return name + " " + rate + (frac.empty() ? "" : "." + frac) + "%";
}

std::string typeName(CheckType t, const TicketContext &ctx)
{
    switch (t) {
    case CheckType::Takeout: return ctx.tr("Takeout");
    case CheckType::Quick: return ctx.tr("Quick");
    case CheckType::Delivery: return ctx.tr("Delivery");
    case CheckType::Tab: return ctx.tr("Tab");
    case CheckType::DineIn: break;
    }
    return ctx.tr("For here");
}

} // namespace

std::string TicketContext::tr(const std::string &english, std::initializer_list<std::string> args) const
{
    std::string out = words ? words(english) : english;
    if (out.empty())
        out = english;
    int n = 0;
    for (const std::string &a : args) {
        const std::string mark = "%" + std::to_string(++n);
        if (const std::size_t at = out.find(mark); at != std::string::npos)
            out.replace(at, mark.size(), a);
    }
    return out;
}

std::string TicketContext::money(Money m) const
{
    const std::string s = m.toString();
    return s.front() == '-' ? "-" + settings.currencySymbol + s.substr(1) : settings.currencySymbol + s;
}

static std::string serverFirstLastInitial(const std::string &full)
{
    auto start = full.find_first_not_of(" \t");
    if (start == std::string::npos) return full;
    auto sp = full.find(' ', start);
    if (sp == std::string::npos) return full.substr(start);
    std::string first = full.substr(start, sp - start);
    auto lastStart = full.find_last_of(' ');
    if (lastStart != std::string::npos && lastStart + 1 < full.size())
        return first + " " + static_cast<char>(std::toupper(static_cast<unsigned char>(full[lastStart + 1])));
    return first;
}

// System discounts (core/system_discount.hh) print under their item, as buydowns do: what each line's took off.
static Money systemDiscountOn(const Check &check, const Totals &t, std::int64_t lineId, std::vector<std::pair<std::string, Money>> *out = nullptr)
{
    Money all;
    for (const Payment &p : check.payments) {
        if (p.kind != TenderKind::Discount || !p.reference.starts_with(sysdisc::kRef) || (lineId != 0 && p.lineId != lineId))
            continue;
        const auto off = t.discountBy.find(p.id);
        if (off == t.discountBy.end())
            continue;
        all += off->second;
        if (out)
            out->emplace_back(p.tenderName, off->second);
    }
    return all;
}

void receiptHeader(Document &d, const TicketContext &ctx)
{
    if (ctx.logo)
        d.image(ctx.logo);
    d.center(ctx.settings.storeName, true, true);
    for (const std::string &l : splitLines(ctx.settings.receiptHeader))
        d.center(l);
    d.blank();
}

Document legacyReceipt(const std::vector<std::pair<std::string, std::string>> &rows, const TicketContext &ctx)
{
    Document d;
    receiptHeader(d, ctx);
    for (const auto &[left, right] : rows) {
        if (left == "-" && right == "-")
            d.rule();
        else if (right.empty() && (left.starts_with("ILSA receipt") || left.starts_with("From ")))
            d.center(left);
        else if (right.empty())
            d.text(left);
        else
            d.columns(left, right, left == "TOTAL");
    }
    return d;
}

Document receipt(const Check &check, const TicketContext &ctx)
{
    const Totals t = check.totals(ctx.settings.tax);
    Document d;
    receiptHeader(d, ctx);
    d.columns(ctx.tr("Check #%1", {transactionNumber(ctx.settings.checkPrefix, check.id)}), check.label, true);
    d.columns(ctx.tr("Server: %1", {serverFirstLastInitial(check.serverName)}), ctx.tr("Guests: %1", {std::to_string(check.guests)}));
    {
        const std::string op = check.openedAt ? ctx.dateTime(check.openedAt) : ctx.dateTime(ctx.now);
        // Closed the same day: its time alone, so the line fits (owner 2026-12-01: it wrapped on the screen).
        const auto dayOf = [&ctx](std::int64_t at) {   // dateTime less its time: the day
            const std::string all = ctx.dateTime(at), t = ctx.time ? ctx.time(at) : std::string();
            return !t.empty() && all.ends_with(t) ? all.substr(0, all.size() - t.size()) : all;
        };
        const std::string closed = !check.closedAt ? std::string()
            : ctx.time && dayOf(check.closedAt) == dayOf(check.openedAt ? check.openedAt : ctx.now) ? ctx.time(check.closedAt)
                                                                                                    : ctx.dateTime(check.closedAt);
        const std::string cl = check.closedAt ? " - " + ctx.tr("closed %1", {closed}) : "";
        d.text(ctx.tr("Opened %1", {op}) + cl);
    }
    // The customer: none by default (Store Settings > Receipts > Customer on receipts); a delivery
    // always shows its address.
    if (!check.customer.empty()) {
        const std::string &show = ctx.settings.receiptCustomer;
        if (show == "full" && !check.customer.name.empty())
            d.columns(check.customer.name, check.customer.phone);
        else if (show == "first" && !check.customer.name.empty())
            d.text(check.customer.name.substr(0, check.customer.name.find(' ')));
        if (!check.customer.address.empty() && (show == "full" || check.type == CheckType::Delivery))
            d.text(check.customer.address);
    }
    d.rule();

    for (const OrderLine &l : check.lines) {
        if (l.voided) {
            // Store Settings > Receipts: shown marked, price in brackets, not counted; else left off.
            if (ctx.settings.receiptShowVoids && !l.isComment()) {
                const std::string qty = l.quantity > 1 ? std::to_string(l.quantity) + " x " : "";
                d.columns(std::string(l.corrected ? "ERR CORR " : "VOID ") + qty + l.displayName(),
                          "(" + ctx.money(qualifiedPrice(l.unitPrice, l.qualifier) * l.quantity) + ")");
            }
            continue;
        }
        if (l.isComment())
            continue;   // kitchen notes are not for the guest
        if (l.isShare()) {   // its part of the whole, the choices under it unpriced
            d.columns(l.displayName(), ctx.money(l.total()));
            {
            std::string modLine;
            for (const Modifier &m : l.modifiers) modLine += (modLine.empty() ? "  " : ", ") + m.displayName();
            if (!modLine.empty()) d.text(modLine);
        }
            continue;
        }
        if (!l.upc.empty())
            d.text("  " + l.upc);   // small print above the description: the code it was rung in with
        // More than one: "2 @ $28.49" above the name, as ILSA prints it (owner 2026-12-01).
        if (const int n = std::abs(l.quantity); n > 1)
            d.text("  " + std::to_string(n) + " @ " + ctx.money(Money::fromCents(l.total().cents() / l.quantity)));
        d.columns(l.displayName(), ctx.money(l.total()));
        if (l.isReturn() && !l.returnReason.empty())   // an item return: why
            d.text("  " + ctx.tr("Returned: %1", {l.returnReason}));
        // A fee says what it is (fee laws: it mustn't look like a tip).
        if (l.itemId == "fee:delivery")
            d.text("  " + (ctx.settings.deliveryFeeToDriver ? ctx.tr("Goes to the driver.")
                                                             : ctx.tr("Store's fee, not the driver's tip.")));
        {
            std::string modLine;
            for (const Modifier &m : l.modifiers) modLine += (modLine.empty() ? "  " : ", ") + m.displayName();
            if (!modLine.empty()) d.text(modLine);
        }
        // A manufacturer buydown / promotion: its own line under the item, the item at its regular price.
        if (l.hasBuydown())
            d.columns("  " + l.buydownText, ctx.money(-l.buydownTotal()));
        if (l.kitPrint && !l.voided)   // a sampler kit's contents (core/kit.hh)
            for (const std::string &part : l.kitContents)
                d.text("    " + part);
        // A system discount: its own line under the item too ("DIRTY DOZEN SAVINGS!  -$25.00").
        std::vector<std::pair<std::string, Money>> sys;
        systemDiscountOn(check, t, l.id, &sys);
        for (const auto &[text, off] : sys)
            d.columns("  " + text, ctx.money(-off));
    }
    // Store coupons (the BH coupon, owner 2026-12-03): shown with the items, as ILSA's negative item was;
    // they come off what's paid below, after the tax (sales and tax stay full).
    Money coupons;
    for (const Payment &p : check.payments)
        if (p.kind == TenderKind::Coupon) {
            coupons += p.amount;
            d.columns(upper(p.tenderName), ctx.money(-p.amount));
        }
    d.rule();
    // Prices include tax: the items as rung, the discounts, then the subtotal without tax, the tax
    // in it and the total (what the guest pays: the prices less the discounts).
    // (Buydowns and system discounts are on the lines above: the items less them.)
    d.columns(ctx.tr(t.taxIncluded ? "Items" : "Subtotal"), ctx.money(t.items - t.buydowns - systemDiscountOn(check, t, 0)));
    for (const Payment &p : check.payments) {
        if (p.kind == TenderKind::Discount && !p.reference.starts_with(sysdisc::kRef)) {
            const auto off = t.discountBy.find(p.id);
            if (off != t.discountBy.end())   // what it actually took off (not items marked No discounts)
                d.columns(p.tenderName, ctx.money(-off->second));
        }
    }
    if (t.taxIncluded)
        d.columns(ctx.tr("Subtotal"), ctx.money(t.subtotal));
    for (const auto &[cls, amount] : t.taxByClass)
        d.columns(taxLabel(cls, check, t, ctx), ctx.money(amount));
    if (t.taxIncluded)
        d.text("  " + ctx.tr("Prices include tax."));
    if (t.gratuity.cents() != 0) {
        d.columns(ctx.tr("Gratuity %1%", {std::to_string(check.gratuityBp / 100)}), ctx.money(t.gratuity));
        // What it is and who gets it (service charge laws).
        d.text("  " + (check.autoGratuity
                           ? ctx.tr("For %1+ guests; goes to the server.",
                                    {std::to_string(ctx.settings.gratuityMinGuests)})
                           : ctx.tr("Goes to the server.")));
    }
    d.columns(upper(ctx.tr("Total")), ctx.money(t.total), true, true);
    if (coupons.cents() != 0) {
        d.columns(ctx.tr("Less coupons"), ctx.money(-coupons));
        d.columns(ctx.tr("To pay"), ctx.money(t.total - coupons), true);
    }
    bool paid = false;
    for (const Payment &p : check.payments) {
        if (p.kind == TenderKind::Discount || p.kind == TenderKind::Coupon)
            continue;
        if (!paid) {
            d.blank();
            paid = true;
        }
        // A cash refund (an item return made the sale less than nothing): money given back.
        d.columns(p.amount.cents() < 0 ? ctx.tr("%1 refund", {p.tenderName}) : p.tenderName, ctx.money(p.amount));
        // A card from a reader: which one, and its payment id for disputes.
        if (!p.last4.empty()) {
            std::string brand = p.cardBrand;
            for (char &ch : brand)
                ch = char(std::toupper(static_cast<unsigned char>(ch)));
            d.text("  " + (brand.empty() ? std::string() : brand + " ") + "**** " + p.last4);
        }
        // Taken while the internet was down: the bank hasn't answered yet.
        if (p.offline == "waiting")
            d.text("  " + ctx.tr("Approval pending (taken offline)"));
        else if (p.offline == "declined" || p.offline == "seen")
            d.text("  " + ctx.tr("Declined once sent: not paid"));
        if ((p.processor == "stripe" || p.processor == "pax") && !p.reference.empty() && p.offline.empty())
            d.text("  " + p.reference);
        if (p.tip.cents() != 0)
            d.columns("  " + ctx.tr("Tip"), ctx.money(p.tip));
    }
    if (t.rounding.cents() != 0)
        d.columns(ctx.tr("Cash rounding"), ctx.money(t.rounding));
    if (t.tips.cents() != 0)
        d.columns(ctx.tr("Total with tip"), ctx.money(t.total + t.tips), true);
    if (t.change.cents() > 0)
        d.columns(ctx.tr("Change"), ctx.money(t.change), true);
    else if (t.balance.cents() > 0)
        d.columns(ctx.tr("Balance due"), ctx.money(t.balance), true);
    // Refunds given back on it since (owner 2026-12-03: a reprint showed the sale as if fully paid).
    if (!check.refunds.empty()) {
        d.blank();
        d.text(upper(ctx.tr("Refunds")));
        Money back;
        for (const Refund &x : check.refunds) {
            back += x.amount;
            d.columns(x.tenderName + " " + (x.at ? ctx.dateTime(x.at) : std::string()), ctx.money(-x.amount));
            if (!x.reason.empty())
                d.text("  " + x.reason);
        }
        d.columns(ctx.tr("Total refunded"), ctx.money(-back), true);
        d.columns(ctx.tr("Net after refunds"), ctx.money(t.total - back), true);
    }
    // Tax exempt (owner 2026-11-30): the reason and the customer; cigarettes are still taxed.
    if (!check.taxExempt.empty()) {
        const std::string why = check.taxExempt == "resale" ? ctx.tr("Resale")
                                : check.taxExempt == "nonprofit" ? ctx.tr("Nonprofit")
                                : check.taxExempt == "outOfState" ? ctx.tr("Out of state") : check.taxExempt;
        d.blank();
        d.center(ctx.tr("TAX EXEMPT: %1", {why}), true);
        if (!check.customer.name.empty())
            d.center(check.customer.name);
        if (std::ranges::any_of(check.lines, [](const OrderLine &l) {
                return !l.voided && !l.exemptFrom && l.taxClass != TaxClass::None && !l.isComment();
            }))
            d.center(ctx.tr("(cigarettes taxed)"));
    }
    // Their rewards points, when there are any (owner 2027-01-01): as they stood once this sale was paid.
    if (check.pointsBalance > 0) {
        d.blank();
        if (check.pointsEarned > 0)
            d.columns(ctx.tr("Points earned today"), std::to_string(check.pointsEarned));
        d.columns(ctx.tr("Rewards points balance"), std::to_string(check.pointsBalance), true);
    }
    d.blank();
    const std::vector<std::string> footer = splitLines(ctx.settings.receiptFooter);
    if (footer.empty())
        d.center(ctx.tr("Thank you!"));
    for (const std::string &l : footer)
        d.center(l);
    // How many items (owner 2026-11-30); a carton is an item (2026-12-01: no Cartons line, it read 0 on a carton).
    d.blank();
    d.text(ctx.tr("Items: %1", {std::to_string(check.itemCount())}));
    // The ID check: the customer's copy says only that it was checked; the date of birth only on a
    // reprint asked for with it (the store's copy).
    if (check.ageVerified > 0) {
        d.blank();
        d.center(ctx.tr("ID checked %1+", {std::to_string(check.ageVerified)}));
        if (check.ageIdExpired)
            d.center(ctx.tr("ID expired"));
        if (check.printDob && check.ageDob.size() == 10)   // YYYY-MM-DD -> MM/DD/YYYY
            d.center(ctx.tr("Date of birth: %1", {check.ageDob.substr(5, 2) + "/" + check.ageDob.substr(8, 2) + "/"
                                                  + check.ageDob.substr(0, 4)}));
    }
    if (receiptNeedsPrivacy(check, ctx.settings)) {
        d.blank();
        for (const std::string &l : splitLines(privacyText(ctx.settings, false)))
            d.small(l, Document::Align::Center);   // centered, in the printer's smallest font, word-wrapped
    }
    receiptBarcode(d, check, ctx);
    return d;
}

void receiptBarcode(Document &d, const Check &check, const TicketContext &ctx)
{
    if (!ctx.settings.receiptBarcode || check.id <= 0)
        return;
    d.blank();
    d.barcode(receiptReference(ctx.settings.checkPrefix, check.id));
}

Document giftReceipt(const Check &check, const TicketContext &ctx)
{
    Document d;
    receiptHeader(d, ctx);
    d.center(upper(ctx.tr("Gift receipt")), true, true);
    d.columns(ctx.tr("Check #%1", {transactionNumber(ctx.settings.checkPrefix, check.id)}), ctx.dateTime(check.closedAt ? check.closedAt : ctx.now));
    d.rule();
    for (const OrderLine &l : check.lines) {
        if (l.voided || l.corrected || l.isComment())
            continue;
        // Laid out like the receipt, the price hidden: "*****".
        d.columns((l.quantity > 1 ? std::to_string(l.quantity) + " x " : std::string()) + l.displayName(), "*****");
        for (const Modifier &m : l.modifiers)
            d.text("  " + m.displayName());
    }
    d.rule();
    d.columns(upper(ctx.tr("Total")), "*****", true);
    d.blank();
    const std::vector<std::string> footer = splitLines(ctx.settings.receiptFooter);
    if (footer.empty())
        d.center(ctx.tr("Thank you!"));
    for (const std::string &l : footer)
        d.center(l);
    receiptBarcode(d, check, ctx);
    return d;
}

bool receiptNeedsPrivacy(const Check &check, const PosSettings &settings)
{
    return settings.privacyOnReceipts && !check.training
        && (!check.customerId.empty() || !check.customer.name.empty() || !check.customer.phone.empty()
            || !check.receiptEmail.empty());
}

Document privacyNoticeTicket(const TicketContext &ctx)
{
    Document d;
    if (ctx.logo)
        d.image(ctx.logo);
    for (const std::string &l : splitLines(privacyText(ctx.settings, true)))
        d.text(l);
    d.blank();
    d.center(ctx.dateTime(ctx.now));
    return d;
}

Document drawingTicket(const DrawingTicket &t, const TicketContext &ctx)
{
    Document d;
    if (ctx.logo)
        d.image(ctx.logo);
    d.center(ctx.settings.storeName, true);
    d.center(t.drawing, true, true);
    if (!t.prize.empty())
        d.center(ctx.tr("Win %1", {t.prize}), true);
    d.rule();
    d.center(t.sign ? ctx.tr("WINNING NUMBER") : t.numbers.size() == 1 ? ctx.tr("YOUR NUMBER") : ctx.tr("YOUR NUMBERS"), true);
    d.blank();
    // Two to a line once there are more than three.
    const std::size_t across = t.numbers.size() > 3 ? 2 : 1;
    for (std::size_t i = 0; i < t.numbers.size(); i += across)
        d.center(t.numbers[i] + (across == 2 && i + 1 < t.numbers.size() ? "  " + t.numbers[i + 1] : ""), true, true);
    d.blank();
    d.rule();
    if (t.sign) {
        d.center(ctx.tr("Is it yours? Bring us your ticket."), true);
    } else {
        if (!t.name.empty())
            d.center(t.name);
        if (!t.drawDay.empty())
            d.center(ctx.tr("Drawing after %1", {t.drawDay}), true);
        d.center(ctx.tr("KEEP THIS TICKET"), true);
        d.center(ctx.tr("Come back to see if your number won."));
    }
    if (!t.claimDay.empty())
        d.center(ctx.tr("Claim the prize by %1", {t.claimDay}), true);
    if (!t.sign && !t.code.empty()) {
        d.blank();
        d.barcode(t.code);
    }
    if (!t.rules.empty()) {
        d.blank();
        d.small(t.rules);
    }
    d.blank();
    d.center(ctx.dateTime(ctx.now) + (t.checkId > 0 ? "  #" + std::to_string(t.checkId) : ""));
    return d;
}

Document orderSlip(const Check &check, bool sent, const TicketContext &ctx)
{
    const Totals t = check.totals(ctx.settings.tax);
    Document d;
    if (ctx.logo)
        d.image(ctx.logo);
    d.center(ctx.settings.storeName, true);
    d.blank();
    d.center(upper(ctx.tr("Your order number")), true);
    d.center(std::to_string(check.id), true, true);
    if (!check.customer.name.empty())
        d.center(fmtCustomerFirstLast(check.customer.name), true, true);
    d.center(check.type == CheckType::DineIn ? ctx.tr("For here") : ctx.tr("To go"));
    d.center(ctx.dateTime(ctx.now));
    d.rule();
    for (const OrderLine &l : check.lines) {
        if (l.voided || l.isComment())
            continue;
        if (l.isShare()) {   // its part of the whole, the choices under it unpriced
            d.columns(l.displayName(), ctx.money(l.total()));
            for (const Modifier &m : l.modifiers)
                if (true)
                    d.text("  " + m.displayName());
            continue;
        }
        const std::string qty = l.quantity > 1 ? std::to_string(l.quantity) + " x " : "";
        d.columns(qty + l.displayName(), ctx.money(qualifiedPrice(l.unitPrice, l.qualifier) * l.quantity));
        if (l.isGiftCard()) {
            d.text("  Card #: " + l.giftCardNumber());
        }
        for (const Modifier &m : l.modifiers) {
            // Always print all choices on guest receipt
            d.columns("  " + m.displayName(), m.price().cents() ? ctx.money(m.price() * l.quantity) : "");
        }
        if (l.hasBuydown())
            d.columns("  " + l.buydownText, ctx.money(-l.buydownTotal()));
        if (l.kitPrint && !l.voided)
            for (const std::string &part : l.kitContents)
                d.text("    " + part);
        std::vector<std::pair<std::string, Money>> sys;
        systemDiscountOn(check, t, l.id, &sys);
        for (const auto &[text, off] : sys)
            d.columns("  " + text, ctx.money(-off));
    }
    d.rule();
    const Money sysOff = systemDiscountOn(check, t, 0);
    d.columns(ctx.tr(t.taxIncluded ? "Items" : "Subtotal"), ctx.money(t.items - t.buydowns - sysOff));
    if (t.taxIncluded) {
        if ((t.discounts - sysOff).cents() > 0)
            d.columns(ctx.tr("Discounts & promotions"), ctx.money(-(t.discounts - sysOff)));
        d.columns(ctx.tr("Subtotal"), ctx.money(t.subtotal));
    }
    for (const auto &[cls, amount] : t.taxByClass)
        d.columns(taxLabel(cls, check, t, ctx), ctx.money(amount));
    d.columns(upper(ctx.tr("Total")), ctx.money(t.total), true, true);
    d.blank();
    if (t.balance.cents() > 0)
        d.center(ctx.tr("Please pay at the counter"), true);
    if (sent)
        d.center(ctx.tr("We're making it now"), true);
    else
        d.center(ctx.tr("We'll make it once it's paid"));
    d.center(ctx.tr("Show this slip at the counter"));
    d.blank();
    return d;
}

Document kitchenTicket(const Check &check, const std::vector<OrderLine> &lines, const std::string &station,
                       bool voids, const TicketContext &ctx)
{
    Document d;
    d.center(upper(station), true);
    if (voids)
        d.center(ctx.tr("*** VOID ***"), true, true);
    if (check.rush)
        d.center("*** " + upper(ctx.tr("Rush")) + " ***", true, true);
    if (check.vip)
        d.center("* VIP *", true, true);
    if (!check.allergies.empty()) {
        d.center("!! " + upper(ctx.tr("Allergy")) + " !!", true, true);
        d.center(upper(join(ctx.allergens(check.allergies), ", ")), true, true);
    }
    if (check.dueAt > 0)
        d.center(upper(ctx.tr("Ready at %1", {ctx.time(check.dueAt)})), true, true);
    d.text(check.label, Document::Align::Left, true, true);
    d.columns("#" + std::to_string(check.id) + "  " + check.serverName, ctx.time(ctx.now));
    if (check.type != CheckType::DineIn)
        d.text(upper(typeName(check.type, ctx)), Document::Align::Left, true);
    if (!check.customer.name.empty())
        d.text(check.customer.name + (check.customer.phone.empty() ? "" : "  " + check.customer.phone));
    if (!check.customer.note.empty())
        d.text(upper(ctx.tr("Note")) + ": " + check.customer.note, Document::Align::Left, true);
    d.rule();
    // A later course says so up front; each line says its seat.
    int course = 0;
    for (const OrderLine &l : lines)
        course = std::max(course, l.course);
    if (course > 1)
        d.center(upper(ctx.tr("Course %1", {std::to_string(course)})), true, true);
    for (const OrderLine &l : lines) {
        const std::string seat = l.seat > 0 ? ctx.tr("S%1", {std::to_string(l.seat)}) + " " : std::string();
        if (l.isComment()) {
            d.text(seat + "** " + l.name + " **", Document::Align::Left, true);
            continue;
        }
        if (!l.forKitchen())
            continue;
        d.text(seat + std::to_string(l.quantity) + " " + l.kitchenText(), Document::Align::Left, true, true);
        std::vector<std::string> hits;
        for (const std::string &a : l.allergens)
            if (std::ranges::find(check.allergies, a) != check.allergies.end())
                hits.push_back(a);
        if (!hits.empty())
            d.text("   !! " + upper(ctx.tr("Contains %1", {join(ctx.allergens(hits), ", ")})), Document::Align::Left, true);
        for (const Modifier &m : l.modifiers) {
            if (!m.kitchenHide)
                d.text("   > " + m.kitchenText(), Document::Align::Left, true);
        }
    }
    d.rule();
    return d;
}

Document reportTicket(const Report &report, const TicketContext &ctx)
{
    Document d;
    d.center(ctx.settings.storeName, true);
    d.center(ctx.tr(report.title), true, true);
    if (!report.subtitle.empty())
        d.center(ctx.tr(report.subtitle));
    d.text(ctx.dateTime(ctx.now), Document::Align::Center);
    d.rule();
    // The slip left in the drawer for the opener: its amounts in large type (owner 2026-12-24).
    const bool large = report.id == "next-shift";
    for (const ReportRow &r : report.rows) {
        if (r.cells.empty())
            continue;
        switch (r.kind) {
        case ReportRow::Kind::Section:
            d.blank();
            d.text(ctx.tr(r.cells.front()), Document::Align::Left, true);
            break;
        case ReportRow::Kind::Note:
            d.text(ctx.tr(r.cells.front()));
            break;
        case ReportRow::Kind::Line:
        case ReportRow::Kind::Total: {
            // Every column after the first is right-aligned in 9 characters.
            std::string right;
            for (std::size_t i = 1; i < r.cells.size(); ++i) {
                const std::string c = ctx.tr(r.cells[i]);
                const std::size_t w = displayWidth(c);
                right += (w < 9 ? std::string(9 - w, ' ') : " ") + c;
            }
            const std::string what = ctx.tr(r.cells.front());
            const bool total = r.kind == ReportRow::Kind::Total;
            if (large && (total || what.starts_with(' '))) {
                if (total)
                    d.blank();
                d.columns(what.substr(what.find_first_not_of(' ')), right.substr(right.find_first_not_of(' ')), total, true);
            } else {
                d.columns(what, right, total);
            }
            break;
        }
        }
    }
    d.rule();
    return d;
}

Document drawerKick()
{
    Document d;
    d.cut = false;
    d.kickDrawer = true;
    return d;
}

Document noSaleTicket(const CashMovement &m, int number, const std::string &drawer, const TicketContext &ctx)
{
    Document d;
    d.center("****" + ctx.tr("No Sale") + "****", true, true);
    if (number > 0)
        d.center(ctx.tr("No Sale #%1", {std::to_string(number)}), true);
    d.rule();
    if (!drawer.empty())
        d.columns(ctx.tr("Drawer"), drawer);
    if (!m.by.empty())
        d.columns(ctx.tr("By"), m.by);
    if (!m.reason.empty())
        d.text(ctx.tr("Why: %1", {m.reason}), Document::Align::Left, true);
    d.text(ctx.dateTime ? ctx.dateTime(m.at ? m.at : ctx.now) : std::string());
    d.blank();
    d.kickDrawer = true;
    return d;
}

} // namespace vt::print
