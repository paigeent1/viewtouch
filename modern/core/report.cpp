#include <ctime>
#include "core/report.hh"

#include <algorithm>
#include <cctype>
#include <tuple>
#include <cmath>
#include <map>
#include <optional>
#include <cstdio>
#include <set>

namespace vt::core {

namespace {

std::string count(std::int64_t n) { return std::to_string(n); }

std::string hours(std::int64_t ms)
{
    const std::int64_t hundredths = (ms * 100 + 1'800'000) / 3'600'000;   // rounded
    std::string frac = std::to_string(hundredths % 100);
    if (frac.size() < 2)
        frac.insert(0, "0");
    return std::to_string(hundredths / 100) + "." + frac;
}

std::string capitalized(std::string s)
{
    if (!s.empty())
        s[0] = char(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

} // namespace

std::vector<std::string> Report::find(const std::string &label) const
{
    for (const ReportRow &r : rows) {
        if (!r.cells.empty() && r.cells.front() == label && r.kind != ReportRow::Kind::Section)
            return r.cells;
    }
    return {};
}

std::string ReportContext::money(Money m) const
{
    const std::string s = m.toString();
    return s.front() == '-' ? "-" + settings.currencySymbol + s.substr(1) : settings.currencySymbol + s;
}

Money cashIntoDrawer(const Check &check, const TaxRates &rates)
{
    return check.totals(rates).cashNet();
}

Money expectedCash(const DrawerSession &drawer, const std::vector<Check> &closed, const TaxRates &rates)
{
    Money cash = drawer.startingCash + drawer.movementsTotal();
    for (const Check &c : closed) {
        if (c.drawerSession == drawer.id)
            cash += cashIntoDrawer(c, rates) + c.cashTip;   // a cash tip handed over for the server is here too
    }
    return cash;
}

Money tipsOwed(const std::string &employeeId, const std::vector<Check> &closed,
               const std::vector<DrawerSession> &drawers, const TaxRates &rates)
{
    Money owed;
    for (const Check &c : closed) {
        if (c.serverId == employeeId) {
            const Totals t = c.totals(rates);
            owed += t.tips + t.gratuity + c.cashTip;
        }
    }
    for (const DrawerSession &d : drawers) {
        for (const CashMovement &m : d.movements) {
            if (m.kind == CashMovement::Kind::TipPayout && m.employeeId == employeeId)
                owed -= m.amount;
        }
    }
    return owed;
}

// Each refund in the period that takes something off sales.
static void eachRefund(const ReportContext &ctx, const std::function<void(const Refund &)> &each)
{
    if (ctx.refunds)
        for (const Refund &x : *ctx.refunds)
            if (x.split)
                each(x);
}

static void refundNote(Report &r, const ReportContext &ctx)
{
    Money back;
    eachRefund(ctx, [&](const Refund &x) { back += x.sales; });
    if (back.cents() != 0)
        r.note("Refunds are taken off: " + ctx.money(-back) + " (the day the money went back).");
}

Report salesSummary(const std::vector<Check> &closed, const ReportContext &ctx, const std::vector<Refund> *given)
{
    const TaxRates &rates = ctx.settings.tax;
    Report r;
    r.id = "sales";
    r.title = "Sales Summary";
    r.subtitle = ctx.period;
    r.columns = {"", "Amount"};

    Money items, discounts, net, tax, total, change, rounding, gratuity, tips, staffMeals, buydowns;
    std::int64_t staffMealChecks = 0;
    std::map<TaxClass, Money> taxByClass;
    std::map<std::string, Money> exemptSales;        // tax exempt sales by kind (resale, nonprofit, outOfState)
    std::map<std::string, std::int64_t> exemptChecks;
    std::map<std::string, Money> byTender;           // tender name -> amount
    std::map<std::string, std::int64_t> couponCount; // store coupons (BH, MFR...): how many, by name
    std::vector<std::string> tenderOrder;
    // Discounts tallied (owner 2026-12-01): how many, item discounts (and the items) apart from subtotal ones.
    std::int64_t discountCount = 0, itemDiscountItems = 0, subtotalDiscountSales = 0;
    Money itemDiscounts, subtotalDiscounts;
    int guests = 0, voidCount = 0;
    Money voidValue;

    for (const Check &c : closed) {
        const Totals t = c.totals(rates);
        items += t.itemsExTax;   // sales never include tax (prices including tax: taken out)
        discounts += t.discountsExTax;
        buydowns += t.buydownsExTax;
        net += t.subtotal;
        tax += t.tax;
        total += t.total;
        change += t.change;
        rounding += t.rounding;
        staffMeals += t.staffMeals;
        if (t.staffMeals.cents() > 0)
            ++staffMealChecks;
        gratuity += t.gratuity;
        tips += t.tips;
        guests += c.guests;
        for (const auto &[cls, amount] : t.taxByClass)
            taxByClass[cls] += amount;
        if (!c.taxExempt.empty()) {
            Money ex;
            for (const OrderLine &l : c.lines)
                if (l.exemptFrom && !l.voided)
                    ex += c.lineSales(l, rates);
            exemptSales[c.taxExempt] += ex;
            ++exemptChecks[c.taxExempt];
        }
        bool subtotalOnThis = false;
        for (const Payment &p : c.payments) {
            if (p.kind == TenderKind::Discount) {
                const auto by = t.discountBy.find(p.id);
                const Money off = by == t.discountBy.end() ? Money() : by->second;
                if (off.cents() == 0)
                    continue;
                ++discountCount;
                if (p.staffMeal)
                    continue;   // its own line below
                if (p.lineId != 0) {
                    itemDiscounts += off;
                    const OrderLine *l = c.line(p.lineId);
                    itemDiscountItems += l ? std::max(1, l->quantity) : 1;
                } else {
                    subtotalDiscounts += off;
                    subtotalOnThis = true;
                }
                continue;
            }
            if (!byTender.contains(p.tenderName))
                tenderOrder.push_back(p.tenderName);
            byTender[p.tenderName] += p.amount;
            if (p.kind == TenderKind::Coupon)
                couponCount[p.tenderName] += p.amount.cents() < 0 ? -1 : 1;
        }
        if (subtotalOnThis)
            ++subtotalDiscountSales;
        for (const OrderLine &l : c.lines) {
            if (l.voided) {
                OrderLine live = l;
                live.voided = false;
                voidValue += c.lineSales(live, rates);
                ++voidCount;
            }
        }
    }

    // Money given back: on the day it went back (or, over a range, on these checks).
    std::vector<Refund> onChecks;
    if (!given)
        given = ctx.refunds;
    if (!given)
        for (const Check &c : closed)
            onChecks.insert(onChecks.end(), c.refunds.begin(), c.refunds.end());
    const std::vector<Refund> &refunds = given ? *given : onChecks;
    Money refundedSales;
    std::int64_t refundedCount = 0;
    for (const Refund &x : refunds) {
        if (!x.split)
            continue;   // from before refunds came off sales
        ++refundedCount;
        refundedSales += x.sales;
        net -= x.sales;
        gratuity -= x.gratuity;
        total -= x.amount;
        for (const auto &[cls, amount] : x.taxes)
            taxByClass[cls] -= amount;
        if (!x.exemptKind.empty())
            exemptSales[x.exemptKind] -= x.exempt;
    }

    r.section("Sales");
    r.line({"Checks", count(std::int64_t(closed.size()))});
    r.line({"Guests", count(guests)});
    r.line({"Item sales", ctx.money(items)});
    // How many in the column left of the amount (owner 2026-12-01).
    r.line({"Discounts & comps", count(discountCount), ctx.money(-discounts)});
    if (itemDiscounts.cents() != 0)
        r.line({"  Item discounts (items)", count(itemDiscountItems), ctx.money(-itemDiscounts)});
    if (subtotalDiscounts.cents() != 0)
        r.line({"  Subtotal discounts (sales)", count(subtotalDiscountSales), ctx.money(-subtotalDiscounts)});
    if (staffMeals.cents() > 0)
        r.line({"  of which staff meals (" + count(staffMealChecks) + ")", ctx.money(-staffMeals)});
    if (buydowns.cents() != 0)   // manufacturer buydowns and promotions on the lines (core/buydown.hh)
        r.line({"Buydowns", ctx.money(-buydowns)});
    if (refundedCount > 0)
        r.line({"Refunded sales", count(refundedCount), ctx.money(-refundedSales)});
    r.total({"Net sales", ctx.money(net)});
    for (const auto &[cls, amount] : taxByClass)
        r.line({capitalized(toString(cls)) + " tax", ctx.money(amount)});
    // Tax exempt sales (in Net sales, no tax on them), for the sales tax return.
    static const std::map<std::string, std::string> exemptName = {
        {"resale", "resale"}, {"nonprofit", "nonprofit"}, {"outOfState", "out of state"}};
    for (const auto &[kind, amount] : exemptSales) {
        const auto n = exemptName.find(kind);
        r.line({"Tax exempt sales, " + (n == exemptName.end() ? kind : n->second) + " (" + count(exemptChecks[kind]) + ")",
                ctx.money(amount)});
    }
    if (gratuity.cents() != 0)
        r.line({"Gratuity", ctx.money(gratuity)});
    r.total({"Total with tax", ctx.money(total)});

    r.section("Payments");
    // Each payment type on its own line; store coupons (BH coupon, manufacturer coupon) with how many were
    // taken (owner 2026-12-13: BH and MFG coupons on separate lines on the X and Z reports).
    for (const std::string &name : tenderOrder)
        if (!couponCount.contains(name))
            r.line({name, ctx.money(byTender[name])});
    for (const std::string &name : tenderOrder)
        if (couponCount.contains(name))
            r.line({name + " (" + count(couponCount[name]) + ")", ctx.money(byTender[name])});
    if (change.cents() > 0)
        r.line({"Change given", ctx.money(-change)});
    if (rounding.cents() != 0)
        r.line({"Cash rounding", ctx.money(rounding)});
    Money collected = -change;
    for (const auto &[name, amount] : byTender)
        collected += amount;
    r.total({"Collected", ctx.money(collected)});
    if (tips.cents() != 0)
        r.line({"Card tips (owed to staff)", ctx.money(tips)});

    if (!refunds.empty()) {
        r.section("Refunds");
        Money back;
        for (const Refund &x : refunds) {
            r.line({"#" + std::to_string(x.checkId) + " " + x.checkLabel + " · " + x.tenderName + " · " + x.reason
                        + (x.by.empty() ? std::string() : " (" + x.by + ")"),
                    ctx.money(-x.amount)});
            back += x.amount;
        }
        r.total({"Refunds", ctx.money(-back)});
        r.total({"Collected after refunds", ctx.money(collected + tips - back)});
    }

    r.section("Averages");
    const auto avg = [](Money m, std::int64_t n) { return n > 0 ? Money::fromCents(m.cents()).scaled(1, n) : Money(); };
    r.line({"Per check", ctx.money(avg(net, std::int64_t(closed.size())))});
    r.line({"Per guest", ctx.money(avg(net, guests))});
    if (voidCount > 0) {
        r.section("Voids");
        r.line({"Voided items (" + count(voidCount) + ")", ctx.money(voidValue)});
    }
    return r;
}

void addTimePunches(Report &r, const std::vector<TimePunch> &punches, const std::vector<Employee> &employees,
                    const ReportContext &ctx, bool each)
{
    if (punches.empty())
        return;
    std::map<std::string, std::string> names;
    for (const Employee &e : employees)
        names[e.id] = e.name;
    std::vector<TimePunch> sorted = punches;
    std::ranges::sort(sorted, {}, &TimePunch::clockIn);
    // To the nearest minute a shift, as the Time Clock report: the two agree.
    const std::int64_t minute = 60'000;
    std::int64_t total = 0;
    struct Person { std::int64_t shifts = 0, ms = 0; };
    std::map<std::string, Person> people;
    r.section("Time punches");
    for (const TimePunch &p : sorted) {
        const auto it = names.find(p.employeeId);
        const std::string name = it == names.end() ? p.employeeId : it->second;
        // Still on: the hours so far; on for 16 hours, it's a clock out somebody forgot, not hours.
        const bool forgot = p.open() && p.spanMs(ctx.now) > 16 * 3'600'000;
        const std::int64_t ms = forgot ? 0 : (p.workedMs(ctx.now, ctx.settings.paidBreaks) + minute / 2) / minute * minute;
        total += ms;
        ++people[name].shifts;
        people[name].ms += ms;
        if (each)
            r.line({name + "  " + ctx.clock(p.clockIn) + " - "
                        + (!p.open() ? ctx.clock(p.clockOut) : p.onBreak() ? std::string("on break") : std::string("on clock")),
                    forgot ? std::string("--") : hours(ms)});
    }
    if (!each)
        for (const auto &[name, p] : people)
            r.line({name + " (" + count(p.shifts) + (p.shifts == 1 ? " shift)" : " shifts)"), hours(p.ms)});
    r.total({"Total hours", hours(total)});
}

Report itemSales(const std::vector<Check> &closed, const std::vector<MenuItem> &menu, const ReportContext &ctx)
{
    Report r;
    r.id = "items";
    r.title = "Item Sales";
    r.subtitle = ctx.period;
    r.columns = {"Item", "Qty", "Sales"};

    std::map<std::string, std::string> familyOf;
    for (const MenuItem &m : menu)
        familyOf[m.id] = m.family.empty() ? "other" : m.family;

    struct Tally { std::int64_t qty = 0; Money sales; };
    std::map<std::string, std::map<std::string, Tally>> families;   // family -> item name -> tally
    for (const Check &c : closed) {
        for (const OrderLine &l : c.lines) {
            if (l.voided || l.isComment())
                continue;
            const auto it = familyOf.find(l.itemId);
            Tally &t = families[it == familyOf.end() ? "other" : it->second][l.name];
            t.qty += l.counted();
            t.sales += c.lineSales(l, ctx.settings.tax);
        }
    }

    Money grand;
    std::int64_t grandQty = 0;
    for (const auto &[family, items] : families) {
        r.section(capitalized(family));
        Money sum;
        std::int64_t qty = 0;
        for (const auto &[name, t] : items) {
            r.line({name, count(t.qty), ctx.money(t.sales)});
            sum += t.sales;
            qty += t.qty;
        }
        r.total({capitalized(family) + " total", count(qty), ctx.money(sum)});
        grand += sum;
        grandQty += qty;
    }
    if (families.empty())
        r.note("No sales yet.");
    else
        r.total({"All items", count(grandQty), ctx.money(grand)});

    // Menu items chosen with another (a combo's side and drink): how many
    // went out, and what they added (already in the items above).
    std::map<std::string, Tally> chosen;
    for (const Check &c : closed) {
        for (const OrderLine &l : c.lines) {
            if (l.voided || l.isComment())
                continue;
            for (const Modifier &m : l.modifiers) {
                if (m.itemId.empty() || m.group.empty() || m.qualifier == Qualifier::No)
                    continue;
                Tally &t = chosen[m.name];
                t.qty += l.counted();
                t.sales += m.price() * l.counted();
            }
        }
    }
    if (!chosen.empty()) {
        r.section("Chosen with other items");
        for (const auto &[name, t] : chosen)
            r.line({name, count(t.qty), ctx.money(t.sales)});
    }
    return r;
}

namespace {
std::string hourLabel(int h)
{
    const int twelve = h % 12 == 0 ? 12 : h % 12;
    return std::to_string(twelve) + (h < 12 ? " AM" : " PM");
}

std::string percent(Money part, Money whole)
{
    if (whole.cents() == 0)
        return "0%";
    const std::int64_t tenths = (part.cents() * 1000 + whole.cents() / 2) / whole.cents();
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "%";
}
} // namespace

Report hourlySales(const std::vector<Check> &closed, const ReportContext &ctx,
                   const std::function<Money(const Check &)> &profit)
{
    Report r;
    r.id = "hourly";
    r.title = "Sales by Hour";
    r.subtitle = ctx.period;
    // "% of day" on the right (owner 2026-12-18): each hour's share of the day's net sales.
    // "GP $" beside the sales (owner 2026-12-22).
    r.columns = {"Hour", "Checks", "Guests", "Net sales", "GP $", "% of day"};
    if (!profit)
        std::erase(r.columns, "GP $");
    struct Tally { std::int64_t checks = 0; std::int64_t guests = 0; Money net; Money gp; };
    const auto line = [&](const std::string &label, const Tally &t, const std::string &share) {
        std::vector<std::string> cells = {label, count(t.checks), count(t.guests), ctx.money(t.net)};
        if (profit)
            cells.push_back(ctx.money(t.gp));
        cells.push_back(share);
        return cells;
    };
    std::map<int, Tally> hours;
    Tally all;
    for (const Check &c : closed) {
        const int h = ctx.hourOf ? ctx.hourOf(c.closedAt) : int((c.closedAt / 3'600'000) % 24);
        Tally &t = hours[h];
        const Money net = c.totals(ctx.settings.tax).subtotal;
        t.checks += 1;
        t.guests += c.guests;
        t.net += net;
        all.checks += 1;
        all.guests += c.guests;
        all.net += net;
        if (profit) {
            const Money gp = profit(c);
            t.gp += gp;
            all.gp += gp;
        }
    }
    eachRefund(ctx, [&](const Refund &x) {
        Tally &t = hours[ctx.hourOf ? ctx.hourOf(x.at) : int((x.at / 3'600'000) % 24)];
        t.net -= x.sales;
        all.net -= x.sales;
        for (const Refund::Part &p : x.parts)
            if (!p.giftCard && !p.noCost) {
                t.gp -= p.amount;
                all.gp -= p.amount;
            }
    });
    for (const auto &[h, t] : hours)
        r.line(line(hourLabel(h) + " - " + hourLabel((h + 1) % 24), t, percent(t.net, all.net)));
    if (hours.empty())
        r.note("No sales yet.");
    else
        r.total(line("Total", all, all.net.cents() ? "100.0%" : "0%"));
    refundNote(r, ctx);
    return r;
}

Report categorySales(const std::vector<Check> &closed, const std::vector<MenuItem> &menu, const ReportContext &ctx)
{
    Report r;
    r.id = "categories";
    r.title = "Sales by Category";
    r.subtitle = ctx.period;
    r.columns = {"Category", "Qty", "Sales", "Share"};
    std::map<std::string, std::string> familyOf;
    for (const MenuItem &m : menu)
        familyOf[m.id] = m.family.empty() ? "other" : m.family;
    struct Tally { std::int64_t qty = 0; Money sales; };
    std::map<std::string, Tally> families;
    Money total;
    std::int64_t qty = 0;
    for (const Check &c : closed) {
        for (const OrderLine &l : c.lines) {
            if (l.voided || l.isComment())
                continue;
            const auto it = familyOf.find(l.itemId);
            Tally &t = families[it == familyOf.end() ? "other" : it->second];
            t.qty += l.counted();
            const Money sales = c.lineSales(l, ctx.settings.tax);
            t.sales += sales;
            total += sales;
            qty += l.counted();
        }
    }
    eachRefund(ctx, [&](const Refund &x) {
        for (const Refund::Part &p : x.parts) {
            const auto it = familyOf.find(p.itemId);
            families[it == familyOf.end() ? "other" : it->second].sales -= p.amount;
            total -= p.amount;
        }
    });
    std::vector<std::pair<std::string, Tally>> sorted(families.begin(), families.end());
    std::ranges::sort(sorted, [](const auto &a, const auto &b) { return a.second.sales > b.second.sales; });
    for (const auto &[family, t] : sorted)
        r.line({capitalized(family), count(t.qty), ctx.money(t.sales), percent(t.sales, total)});
    if (sorted.empty())
        r.note("No sales yet.");
    else
        r.total({"All categories", count(qty), ctx.money(total), "100.0%"});
    refundNote(r, ctx);
    return r;
}

Report auditReport(const std::vector<const Check *> &checks, const ReportContext &ctx)
{
    Report r;
    r.id = "audit";
    r.title = "Audit Trail";
    r.subtitle = ctx.period;
    r.columns = {"What", "Check", "Who", "Time"};
    struct Row { std::int64_t at; const Check *check; const CheckEvent *event; };
    std::vector<Row> rows;
    std::map<std::string, std::int64_t> counts;
    for (const Check *c : checks) {
        for (const CheckEvent &e : c->events) {
            rows.push_back({e.at, c, &e});
            counts[e.kind.empty() ? "other" : e.kind] += 1;
        }
    }
    std::ranges::sort(rows, {}, &Row::at);
    if (rows.empty()) {
        r.note("No voids, discounts, reopened, moved, transferred or merged checks.");
        return r;
    }
    r.section("Summary");
    const std::pair<const char *, const char *> kinds[] = {
        {"void", "Voids"}, {"errorCorrect", "Error corrects"}, {"itemReturn", "Item returns"}, {"discount", "Discounts"}, {"promo", "Coupons and rewards"}, {"reopen", "Reopened checks"}, {"cancel", "Cancelled sales"},
        {"transfer", "Transfers"}, {"move", "Table moves"}, {"merge", "Merges"}};
    for (const auto &[kind, label] : kinds) {
        if (const auto it = counts.find(kind); it != counts.end())
            r.line({label, "", "", count(it->second)});
    }
    r.section("Everything, in order");
    for (const Row &row : rows)
        r.line({row.event->what, row.check->label + " #" + std::to_string(row.check->id), row.event->who,
                ctx.clock(row.at)});
    return r;
}

Report serverSales(const std::vector<Check> &closed, const ReportContext &ctx)
{
    Report r;
    r.id = "servers";
    r.title = "Server Sales";
    r.subtitle = ctx.period;
    r.columns = {"Server", "Checks", "Guests", "Net sales"};

    struct Tally { std::int64_t checks = 0, guests = 0; Money net; };
    std::map<std::string, Tally> servers;
    for (const Check &c : closed) {
        Tally &t = servers[c.serverName.empty() ? "(unknown)" : c.serverName];
        ++t.checks;
        t.guests += c.guests;
        t.net += c.totals(ctx.settings.tax).subtotal;
    }
    eachRefund(ctx, [&](const Refund &x) { servers[x.soldBy.empty() ? "(unknown)" : x.soldBy].net -= x.sales; });
    Tally all;
    for (const auto &[name, t] : servers) {
        r.line({name, count(t.checks), count(t.guests), ctx.money(t.net)});
        all.checks += t.checks;
        all.guests += t.guests;
        all.net += t.net;
    }
    if (servers.empty())
        r.note("No sales yet.");
    else
        r.total({"All servers", count(all.checks), count(all.guests), ctx.money(all.net)});

    // The same checks by the terminal each was paid out on (Check::closedOn): which station made the sale.
    // Checks from before terminals were kept: "(unknown)".
    std::map<std::string, Tally> terminals;
    for (const Check &c : closed) {
        Tally &t = terminals[c.closedOn.empty() ? "(unknown)" : c.closedOn];
        ++t.checks;
        t.guests += c.guests;
        t.net += c.totals(ctx.settings.tax).subtotal;
    }
    eachRefund(ctx, [&](const Refund &x) { terminals[x.soldOn.empty() ? "(unknown)" : x.soldOn].net -= x.sales; });
    if (!terminals.empty()) {
        r.section("By terminal (where it was paid)");
        for (const auto &[name, t] : terminals)
            r.line({name, count(t.checks), count(t.guests), ctx.money(t.net)});
        r.total({"All terminals", count(all.checks), count(all.guests), ctx.money(all.net)});
    }
    refundNote(r, ctx);
    return r;
}

Report employeeItemSales(const std::vector<Check> &closed, const std::vector<MenuItem> &menu,
                         const std::vector<MenuCategory> &categories, const std::string &filter,
                         const ReportContext &ctx)
{
    Report r;
    r.id = "employee_items";
    r.title = "Sales by Employee and Item";
    r.subtitle = ctx.period;
    r.columns = {"Item", "Qty", "Sales"};

    const auto lower = [](std::string t) {
        for (char &ch : t)
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return t;
    };
    const std::string want = lower(filter);
    std::map<std::string, const MenuItem *> items;
    for (const MenuItem &m : menu)
        items[m.id] = &m;
    std::map<std::string, std::string> categoryName;
    for (const MenuCategory &c : categories)
        categoryName[c.id] = c.name;
    // The filter: any part of the item's name, id, a UPC, or its category's id or name.
    const auto matches = [&](const OrderLine &l) {
        if (want.empty())
            return true;
        const auto has = [&](const std::string &text) { return lower(text).find(want) != std::string::npos; };
        if (has(l.name) || has(l.itemId) || has(l.upc))
            return true;
        const auto it = items.find(l.itemId);
        if (it == items.end())
            return false;
        const MenuItem &m = *it->second;
        if (has(m.name) || has(m.family))
            return true;
        if (const auto c = categoryName.find(m.family); c != categoryName.end() && has(c->second))
            return true;
        return std::ranges::any_of(m.barcodes, has);
    };

    struct Tally { std::int64_t qty = 0; Money sales; };
    struct Person { std::string name; std::map<std::string, Tally> items; Money sales; std::int64_t qty = 0; };
    std::map<std::string, Person> people;   // key: employee id (or "server:<id>", "kiosk") -> what they rang
    bool anyServer = false;
    // Checks where someone besides the server rang a line or took the closing payment.
    struct Shared { const Check *check; std::string cashier; std::set<std::string> others; };
    std::vector<Shared> shared;
    for (const Check &c : closed) {
        if (c.training)
            continue;
        // Cashed out by: whoever took its last payment that pays (not a discount).
        std::string cashier;
        for (const Payment &p : c.payments)
            if (p.kind != TenderKind::Discount)
                cashier = p.takenByName.empty() && !p.takenById.empty() ? p.takenById : p.takenByName;
        Shared mine{&c, cashier, {}};
        bool counted = false;
        for (const OrderLine &l : c.lines) {
            if (l.voided || l.isComment() || l.isGiftCard() || l.isFee() || !matches(l))
                continue;
            counted = true;
            if ((!l.addedById.empty() && l.addedById != c.serverId) || (l.addedById.empty() && !l.addedByName.empty()))
                mine.others.insert(l.addedByName.empty() ? l.addedById : l.addedByName);
            std::string key, name;
            if (!l.addedById.empty()) {
                key = l.addedById;
                name = l.addedByName.empty() ? l.addedById : l.addedByName;
            } else if (!l.addedByName.empty()) {   // the self-order kiosk
                key = "~" + l.addedByName;
                name = l.addedByName;
            } else {   // rung before who rang it was kept: the check's server
                key = c.serverId.empty() ? std::string("server:") + c.serverName : c.serverId;
                name = (c.serverName.empty() ? std::string("(unknown)") : c.serverName) + " (server)";
                anyServer = true;
            }
            Person &p = people[key];
            if (p.name.empty() || l.addedById == key)   // their name as they rang it
                p.name = name;
            Tally &t = p.items[l.name];
            const Money sales = c.lineSales(l, ctx.settings.tax);
            t.qty += l.counted();
            t.sales += sales;
            p.qty += l.counted();
            p.sales += sales;
        }
        if (counted && (!mine.others.empty() || (!cashier.empty() && cashier != c.serverName)))
            shared.push_back(std::move(mine));
    }
    if (!want.empty())
        r.note("Only items matching \"" + filter + "\" (name, UPC or category).");
    if (people.empty()) {
        r.note("No sales yet.");
        return r;
    }
    std::vector<const Person *> sorted;
    for (const auto &[key, p] : people)
        sorted.push_back(&p);
    std::ranges::sort(sorted, [](const Person *a, const Person *b) { return a->name < b->name; });
    Money all;
    std::int64_t allQty = 0;
    for (const Person *p : sorted) {
        r.section(p->name);
        std::vector<std::pair<std::string, Tally>> rows(p->items.begin(), p->items.end());
        std::ranges::stable_sort(rows, [](const auto &a, const auto &b) { return a.second.sales > b.second.sales; });
        for (const auto &[item, t] : rows)
            r.line({item, count(t.qty), ctx.money(t.sales)});
        r.total({p->name + " total", count(p->qty), ctx.money(p->sales)});
        all += p->sales;
        allQty += p->qty;
    }
    r.total({"All employees", count(allQty), ctx.money(all)});
    if (!shared.empty()) {
        // Server: who opened it (or it was transferred to). Rung by: the others who added lines.
        r.section("Checks worked by more than one person");
        for (const Shared &s : shared) {
            std::string others;
            for (const std::string &o : s.others)
                others += (others.empty() ? "" : ", ") + o;
            r.line({s.check->label + " #" + std::to_string(s.check->id) + "  server " +
                        (s.check->serverName.empty() ? std::string("(unknown)") : s.check->serverName) +
                        (others.empty() ? std::string() : "  rung by " + others),
                    "", s.cashier.empty() ? std::string("-") : "cashed out by " + s.cashier});
        }
    }
    r.note("Sales: each line's own price with its choices (gross), before check discounts and tax. "
           "Voided lines, gift cards and fees left out. Credit goes to whoever rang the line in.");
    if (anyServer)
        r.note("(server): lines rung before the register kept who rang each line, counted for the check's server.");
    return r;
}

Report driverReport(const std::vector<Check> &closed, const ReportContext &ctx)
{
    Report r;
    r.id = "drivers";
    r.title = "Drivers";
    r.subtitle = ctx.period;
    r.columns = {"Driver", "Deliveries", "Sales", "Fees", "Tips", "Avg out"};
    struct Tally { std::int64_t runs = 0, outMs = 0, timed = 0; Money sales, fees, tips; };
    std::map<std::string, Tally> drivers;
    for (const Check &c : closed) {
        if (c.type != CheckType::Delivery || c.training)
            continue;
        Tally &t = drivers[c.driverName.empty() ? "(not sent out)" : c.driverName];
        ++t.runs;
        const Totals totals = c.totals(ctx.settings.tax);
        t.sales += totals.subtotal;
        t.tips += totals.tips;
        for (const OrderLine &l : c.lines)
            if (l.isFee() && !l.voided)
                t.fees += c.lineSales(l, ctx.settings.tax);
        if (c.outAt && c.deliveredAt > c.outAt) {
            t.outMs += c.deliveredAt - c.outAt;
            ++t.timed;
        }
    }
    const auto minutes = [](const Tally &t) {
        return t.timed ? std::to_string((t.outMs / t.timed + 30'000) / 60'000) + " min" : std::string("-");
    };
    Tally all;
    for (const auto &[name, t] : drivers) {
        r.line({name, count(t.runs), ctx.money(t.sales), ctx.money(t.fees), ctx.money(t.tips), minutes(t)});
        all.runs += t.runs;
        all.sales += t.sales;
        all.fees += t.fees;
        all.tips += t.tips;
        all.outMs += t.outMs;
        all.timed += t.timed;
    }
    if (drivers.empty())
        r.note("No deliveries.");
    else
        r.total({"All drivers", count(all.runs), ctx.money(all.sales), ctx.money(all.fees), ctx.money(all.tips), minutes(all)});
    return r;
}

HoursSplit splitHours(const std::vector<std::int64_t> &daysMs, const OvertimeRules &rules)
{
    const std::int64_t hour = 3'600'000;
    HoursSplit out;
    std::int64_t regularSoFar = 0;
    for (size_t i = 0; i < daysMs.size(); ++i) {
        const std::int64_t ms = std::max<std::int64_t>(0, daysMs[i]);
        std::int64_t regular = ms, ot = 0, dt = 0;
        const bool seventh = rules.seventhDay && i == 6 && ms > 0
                             && std::all_of(daysMs.begin(), daysMs.begin() + 6, [](std::int64_t d) { return d > 0; });
        if (seventh) {
            ot = std::min(ms, 8 * hour);
            dt = ms - ot;
            regular = 0;
        } else {
            if (rules.doubleDailyHours > 0 && regular > rules.doubleDailyHours * hour) {
                dt = regular - rules.doubleDailyHours * hour;
                regular -= dt;
            }
            if (rules.dailyHours > 0 && regular > rules.dailyHours * hour) {
                ot = regular - rules.dailyHours * hour;
                regular -= ot;
            }
        }
        // The week: regular hours past its limit are overtime too.
        if (rules.weeklyHours > 0) {
            const std::int64_t limit = rules.weeklyHours * hour;
            if (regularSoFar + regular > limit) {
                const std::int64_t over = regularSoFar + regular - std::max(limit, regularSoFar);
                ot += over;
                regular -= over;
            }
        }
        regularSoFar += regular;
        out.regular += regular;
        out.overtime += ot;
        out.doubleTime += dt;
    }
    return out;
}

Report laborReport(const std::vector<TimePunch> &punches, const std::vector<Employee> &employees,
                   const ReportContext &ctx, const std::vector<TimePunch> &earlier, Money netSales)
{
    Report r;
    r.id = "labor";
    r.title = "Labor";
    r.subtitle = ctx.period;
    r.columns = {"Employee", "In", "Out", "Breaks", "Hours"};
    const PosSettings &s = ctx.settings;

    std::map<std::string, std::string> names;
    std::set<std::string> severalJobs;   // whose shifts say which job
    for (const Employee &e : employees) {
        names[e.id] = e.name;
        if (e.jobs().size() > 1)
            severalJobs.insert(e.id);
    }
    auto nameOf = [&](const std::string &id) {
        const auto it = names.find(id);
        return it == names.end() ? id : it->second;
    };

    std::int64_t totalMs = 0;
    std::vector<TimePunch> sorted = punches;
    std::ranges::sort(sorted, {}, &TimePunch::clockIn);
    // Punches a manager changed are marked (*), and the changes listed below.
    std::set<std::int64_t> changed;
    for (const PosSettings::PunchChange &c : s.punchChanges)
        changed.insert(c.punchId);
    for (const TimePunch &p : sorted) {
        const std::int64_t ms = p.workedMs(ctx.now, s.paidBreaks);
        totalMs += ms;
        const std::string out = !p.open() ? ctx.clock(p.clockOut) : p.onBreak() ? "on break" : "on clock";
        r.line({nameOf(p.employeeId) + (p.job.empty() || !severalJobs.contains(p.employeeId) ? "" : " (" + p.job + ")")
                    + (changed.contains(p.id) ? " *" : ""),
                ctx.clock(p.clockIn), out,
                p.breaks.empty() ? "" : hours(p.breakMs(ctx.now)), hours(ms)});
    }
    if (sorted.empty()) {
        r.note("Nobody has clocked in.");
        return r;
    }
    r.total({"Total hours", "", "", "", hours(totalMs)});

    // Hours and overtime per person: daily rule per day worked, weekly rule
    // on the pay week so far; whichever gives more overtime counts.
    const std::int64_t hourMs = 3'600'000;
    struct Person {
        std::map<int, std::int64_t> byDay;
        std::int64_t today = 0;
        double payToday = 0;   // cents: today's shifts at their pay
        std::int64_t otTodayMs = 0;
        std::int64_t dtTodayMs = 0;
    };
    std::map<std::string, Person> people;
    auto dayKey = [&](std::int64_t ms) { return ctx.dayOf ? ctx.dayOf(ms) : int(ms / (24 * hourMs)); };
    for (const TimePunch &p : sorted) {
        const std::int64_t ms = p.workedMs(ctx.now, s.paidBreaks);
        people[p.employeeId].today += ms;
        people[p.employeeId].byDay[dayKey(p.clockIn)] += ms;
        people[p.employeeId].payToday += double(ms) / hourMs * double(p.rate.cents());
    }
    for (const TimePunch &p : earlier) {
        if (p.clockIn >= ctx.weekStart && people.contains(p.employeeId))
            people[p.employeeId].byDay[dayKey(p.clockIn)] += p.workedMs(ctx.now, s.paidBreaks);
    }
    // The state's rules (Store Settings -> Staff hours), on the work week a day at a time.
    const OvertimeRules rules{s.overtimeDailyHours, s.doubleTimeDailyHours, s.overtimeWeeklyHours, s.seventhDayRule};
    const bool doubles = s.doubleTimeDailyHours > 0 || s.seventhDayRule;
    r.section("Hours and overtime");
    if (doubles)
        r.line({"", "Today", "This week", "Regular", "Overtime", "Double time"});
    else
        r.line({"", "Today", "This week", "Regular", "Overtime"});
    const int firstDay = dayKey(ctx.weekStart > 0 ? ctx.weekStart : ctx.now);
    const int today = dayKey(ctx.now);
    for (auto &[id, person] : people) {
        std::vector<std::int64_t> week(size_t(std::clamp(today - firstDay + 1, 1, 7)), 0);
        std::int64_t total = 0;
        for (const auto &[day, ms] : person.byDay) {
            week[size_t(std::clamp(day - firstDay, 0, int(week.size()) - 1))] += ms;
            total += ms;
        }
        const HoursSplit all = splitHours(week, rules);
        // What falls on today: the week with today, less the week without it.
        std::vector<std::int64_t> before = week;
        before.back() = 0;
        const HoursSplit onToday = all - splitHours(before, rules);
        std::vector<std::string> cells{nameOf(id), hours(person.today), hours(total), hours(all.regular),
                                       all.overtime > 0 ? hours(all.overtime) : "-"};
        if (doubles)
            cells.push_back(all.doubleTime > 0 ? hours(all.doubleTime) : "-");
        r.line(cells);
        person.otTodayMs = onToday.overtime;
        person.dtTodayMs = onToday.doubleTime;
    }
    if (s.overtimeDailyHours == 0 && s.overtimeWeeklyHours == 0)
        r.note("No overtime rule is set (Manager -> Settings).");

    // Meal breaks the state requires (Store Settings -> Staff hours): late or missed.
    if (s.mealBreakAfterHours > 0) {
        bool header = false;
        for (const TimePunch &p : sorted) {
            if (!p.mealLate(s.mealBreakAfterHours, ctx.now))
                continue;
            if (!header) {
                r.section("Meal breaks late or missed");
                if (s.laborState == "CA")
                    r.note("California: an extra hour's pay is owed for each day a meal break is late or missed "
                           "(unless the employee chose to skip it, in writing).");
                header = true;
            }
            const std::int64_t meal = p.mealStartedAt();
            r.line({nameOf(p.employeeId), ctx.clock(p.clockIn), meal ? "at " + ctx.clock(meal) : "none",
                    "due by " + ctx.clock(p.mealDueAt(s.mealBreakAfterHours)), hours(p.spanMs(ctx.now))});
        }
    }

    // What today's labor costs: each shift at its pay, overtime at time and
    // a half and double time at double (the extra at the average pay of the day).
    // Each row in cents, and the total the rows added up (rounded once at the
    // end, the rows and the total could be a cent or two apart).
    Money pay, premium;
    bool anyPay = false;
    for (const TimePunch &p : sorted)
        anyPay = anyPay || p.rate.cents() > 0;
    r.section("Labor cost today");
    if (!anyPay) {
        r.note("No pay rates are set (Manager -> Employees -> Pay rate).");
        return r;
    }
    r.line({"", "Hours", "Pay", "Overtime", "Cost"});
    for (const auto &[id, person] : people) {
        const double avg = person.today > 0 ? person.payToday / (double(person.today) / hourMs) : 0;
        const double extra = double(person.otTodayMs) / hourMs * avg * 0.5 + double(person.dtTodayMs) / hourMs * avg;
        const Money rowPay = Money::fromCents(std::llround(person.payToday));
        const Money rowExtra = Money::fromCents(std::llround(extra));
        pay += rowPay;
        premium += rowExtra;
        r.line({nameOf(id), hours(person.today), ctx.money(rowPay), rowExtra.cents() > 0 ? ctx.money(rowExtra) : "-",
                ctx.money(rowPay + rowExtra)});
    }
    const Money cost = pay + premium;
    r.total({"Labor cost", hours(totalMs), ctx.money(pay), premium.cents() > 0 ? ctx.money(premium) : "-", ctx.money(cost)});
    r.line({"Net sales", "", "", "", ctx.money(netSales)});
    if (netSales.cents() > 0) {
        char pct[16];
        std::snprintf(pct, sizeof pct, "%.1f%%", 100.0 * double(cost.cents()) / double(netSales.cents()));
        r.line({"Labor % of sales", "", "", "", pct});
    }
    // Changes managers made: to today's punches, or made today.
    std::set<std::int64_t> shown;
    for (const TimePunch &p : sorted)
        shown.insert(p.id);
    bool header = false;
    for (const PosSettings::PunchChange &c : s.punchChanges) {
        if (!shown.contains(c.punchId) && dayKey(c.at) != dayKey(ctx.now))
            continue;
        if (!header) {
            r.section("Changes to time punches (*)");
            r.line({"Employee", "When", "Change", "By", "Why"});
            header = true;
        }
        r.line({c.employee, ctx.clock(c.at), c.what, c.by, c.why});
    }
    return r;
}

// --- Time Clock (the ILSA printout) -------------------------------------------------

namespace {

std::tm localTm(std::int64_t ms)
{
    const std::time_t t = std::time_t(ms >= 0 ? ms / 1000 : (ms - 999) / 1000);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

int hour12(const std::tm &tm) { return tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12; }

// "11/03/2026 08:00:57 am": a punch's date and time (am / pm by hand: the C library's %p is the
// locale's, and may be blank).
std::string punchStamp(std::int64_t ms, bool withDate = true)
{
    const std::tm tm = localTm(ms);
    char buf[48];
    if (withDate)
        std::snprintf(buf, sizeof buf, "%02d/%02d/%04d %02d:%02d:%02d %s", tm.tm_mon + 1, tm.tm_mday, tm.tm_year + 1900,
                      hour12(tm), tm.tm_min, tm.tm_sec, tm.tm_hour < 12 ? "am" : "pm");
    else
        std::snprintf(buf, sizeof buf, "%02d:%02d:%02d %s", hour12(tm), tm.tm_min, tm.tm_sec, tm.tm_hour < 12 ? "am" : "pm");
    return buf;
}

// "11/02/2026 12:00AM" (the heading's days).
std::string rangeStamp(std::int64_t ms)
{
    const std::tm tm = localTm(ms);
    char buf[40];
    std::snprintf(buf, sizeof buf, "%02d/%02d/%04d %02d:%02d%s", tm.tm_mon + 1, tm.tm_mday, tm.tm_year + 1900,
                  hour12(tm), tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
    return buf;
}

// "11/09/2026 4:55:10 PM" (when it was printed).
std::string printedStamp(std::int64_t ms)
{
    const std::tm tm = localTm(ms);
    char buf[40];
    std::snprintf(buf, sizeof buf, "%02d/%02d/%04d %d:%02d:%02d %s", tm.tm_mon + 1, tm.tm_mday, tm.tm_year + 1900,
                  hour12(tm), tm.tm_min, tm.tm_sec, tm.tm_hour < 12 ? "AM" : "PM");
    return buf;
}

bool sameDay(std::int64_t a, std::int64_t b)
{
    const std::tm x = localTm(a), y = localTm(b);
    return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}

// The non-blank lines of `text`, trimmed.
std::vector<std::string> textLines(const std::string &text)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : text + "\n") {
        if (c == '\n' || c == '\r') {
            const auto b = cur.find_first_not_of(" \t"), e = cur.find_last_not_of(" \t");
            if (b != std::string::npos)
                out.push_back(cur.substr(b, e - b + 1));
            cur.clear();
        } else {
            cur += c;
        }
    }
    return out;
}

bool allDigits(const std::string &s)
{
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

} // namespace

std::string clockHours(std::int64_t minutes)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld", static_cast<long long>(minutes / 60),
                  static_cast<long long>(minutes % 60));
    return buf;
}

std::string decimalHours(std::int64_t minutes)
{
    const std::int64_t hundredths = (minutes * 100 + 30) / 60;   // minutes / 60, rounded to 2 places
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld.%02lld", static_cast<long long>(hundredths / 100),
                  static_cast<long long>(hundredths % 100));
    return buf;
}

Report timeClockReport(const std::vector<TimePunch> &punches, const std::vector<Employee> &employees,
                       const ReportContext &ctx, const TimeClockOptions &o)
{
    // A phrase in the screen's language, %1 %2 filled in.
    const auto tr = [&](const std::string &english, std::initializer_list<std::string> args = {}) {
        std::string text = o.words ? o.words(english) : english;
        int n = 1;
        for (const std::string &a : args) {
            const std::string key = "%" + std::to_string(n++);
            if (const auto at = text.find(key); at != std::string::npos)
                text.replace(at, key.size(), a);
        }
        return text;
    };
    const PosSettings &s = ctx.settings;
    Report r;
    r.id = "timeclock";
    r.title = tr("Time Clock Report");
    r.subtitle = tr("%1 thru %2", {rangeStamp(o.from), rangeStamp(o.to)});
    if (o.paper)
        r.columns = {tr("Begin / End"), tr("Hrs:Min"), tr("Hours")};
    else
        r.columns = {tr("Begin Date and Time"), tr("End Date and Time"), tr("Hours & Minutes"), tr("Total Hours")};

    // The heading: the store (on paper its name and the time are printed at the top already).
    std::vector<std::string> address = textLines(s.storeAddress);
    const std::string phone = s.storePhone;
    if (address.empty() && phone.empty())
        address = textLines(s.receiptHeader);
    if (!o.paper)
        r.line({tr("Store: %1", {s.storeName})});
    for (size_t i = 0; i < address.size(); ++i)
        r.line({i == 0 ? tr("Address: %1", {address[i]}) : "          " + address[i]});
    if (!phone.empty())
        r.line({tr("Phone: %1", {phone})});
    if (!o.paper)
        r.line({tr("Report printed: %1", {printedStamp(ctx.now)})});

    std::map<std::string, std::string> names;
    for (const Employee &e : employees)
        names[e.id] = e.name;
    const auto nameOf = [&](const std::string &id) {
        const auto it = names.find(id);
        return it == names.end() ? id : it->second;
    };
    std::set<std::int64_t> edited;
    for (const PosSettings::PunchChange &c : s.punchChanges)
        edited.insert(c.punchId);

    // By employee number (78 before 102; ids that aren't numbers after them), each one's punches in order.
    std::map<std::string, std::vector<const TimePunch *>> people;
    for (const TimePunch &p : punches)
        if (o.employeeId.empty() || p.employeeId == o.employeeId)
            people[p.employeeId].push_back(&p);
    std::vector<std::string> order;
    for (const auto &[id, list] : people)
        order.push_back(id);
    std::ranges::sort(order, [](const std::string &a, const std::string &b) {
        const bool na = allDigits(a), nb = allDigits(b);
        if (na != nb)
            return na;
        if (na && a.size() != b.size())
            return a.size() < b.size();
        return a < b;
    });
    if (order.empty()) {
        r.note(o.employeeId.empty() ? tr("Nobody clocked in on these days.")
                                    : tr("%1 didn't clock in on these days.", {nameOf(o.employeeId)}));
        return r;
    }

    // Minutes: each punch's paid time to the nearest minute (Labor's: breaks left out unless they're
    // paid); the totals add those minutes, then show them as hours. Nearest, not floored, as ILSA did:
    // the owner's printout has 08:06:37 am to 11:13:22 am (3:06:45) as 03:07 and 3.12.
    const auto toMinutes = [](std::int64_t ms) { return (std::max<std::int64_t>(0, ms) + 30'000) / 60'000; };
    std::int64_t grand = 0;
    bool anyEdited = false, anyOpen = false, anyUnpaid = false;
    for (const std::string &id : order) {
        std::vector<const TimePunch *> &list = people[id];
        std::ranges::sort(list, {}, &TimePunch::clockIn);
        r.section(tr("Employee #: %1", {id}) + "    " + tr("Name: %1", {nameOf(id)}));
        if (o.paper)
            r.line({"", tr("Hrs:Min"), tr("Hours")});
        std::int64_t minutes = 0;
        for (const TimePunch *p : list) {
            const std::string mark = edited.contains(p->id) ? " " + tr("*edited") : "";
            anyEdited = anyEdited || !mark.empty();
            const std::string begin = punchStamp(p->clockIn);
            if (p->open()) {
                anyOpen = true;
                if (o.paper) {
                    r.line({tr("In") + "  " + begin + mark});
                    r.line({tr("Out") + " " + tr("(still clocked in)"), "--:--", "--"});
                } else {
                    r.line({begin + mark, tr("(still clocked in)"), "--:--", "--"});
                }
            } else {
                const std::int64_t m = toMinutes(p->workedMs(ctx.now, s.paidBreaks));
                minutes += m;
                if (o.paper) {
                    r.line({tr("In") + "  " + begin + mark});
                    r.line({tr("Out") + " " + punchStamp(p->clockOut, !sameDay(p->clockIn, p->clockOut)),
                            clockHours(m), decimalHours(m)});
                } else {
                    r.line({begin + mark, punchStamp(p->clockOut), clockHours(m), decimalHours(m)});
                }
            }
            // Its breaks, under it: taken off (unpaid) or counted (paid).
            for (const TimePunch::Break &b : p->breaks) {
                const std::int64_t end = b.end ? b.end : (p->open() ? 0 : p->clockOut);
                const std::string when = punchStamp(b.start, false) + " - " + (end ? punchStamp(end, false) : "...");
                const std::int64_t len = toMinutes((end ? end : ctx.now) - b.start);
                if (s.paidBreaks) {
                    r.note("   " + tr("Paid break %1 (%2), counted", {when, clockHours(len)}));
                } else {
                    anyUnpaid = true;
                    r.note("   " + tr("Unpaid break %1 (%2), not counted", {when, clockHours(len)}));
                }
            }
        }
        grand += minutes;
        if (o.paper)
            r.total({tr("Total"), clockHours(minutes), decimalHours(minutes)});
        else
            r.total({tr("Total"), "", clockHours(minutes), decimalHours(minutes)});
    }
    if (o.paper)
        r.total({tr("Grand Total Hours:"), clockHours(grand), decimalHours(grand)});
    else
        r.total({tr("Grand Total Hours:"), "", clockHours(grand), decimalHours(grand)});

    if (anyEdited)
        r.note(tr("*edited: a manager changed this punch (Manager > Time Punches; who and why are on the Labor report)."));
    if (anyOpen)
        r.note(tr("(still clocked in): no clock-out yet, so not in the totals. Clock them out, or fix the punch in Manager > Time Punches."));
    if (anyUnpaid)
        r.note(tr("Unpaid breaks are taken off: the hours are paid time, as on the Labor report."));
    return r;
}

Report expensesReport(const std::vector<DrawerSession> &drawers, const ReportContext &ctx)
{
    Report r;
    r.id = "expenses";
    r.title = "Expenses";
    r.subtitle = ctx.period;
    r.columns = {"", "When", "Who", "Amount"};
    struct Row { const CashMovement *m; const DrawerSession *d; };
    std::vector<Row> rows;
    std::map<std::string, Money> byCategory;
    Money total;
    for (const DrawerSession &d : drawers) {
        for (const CashMovement &m : d.movements) {
            if (m.kind != CashMovement::Kind::Payout)
                continue;
            rows.push_back({&m, &d});
            byCategory[m.category.empty() ? "Not sorted" : m.category] += m.amount;
            total += m.amount;
        }
    }
    if (rows.empty()) {
        r.note("No cash was paid out.");
        return r;
    }
    r.section("By category");
    for (const auto &[category, amount] : byCategory)
        r.line({category, "", "", ctx.money(amount)});
    r.total({"Total paid out", "", "", ctx.money(total)});
    r.section("Each one");
    std::ranges::sort(rows, {}, [](const Row &x) { return x.m->at; });
    for (const Row &x : rows) {
        std::string what = x.m->category.empty() ? "Not sorted" : x.m->category;
        if (!x.m->reason.empty())
            what += ": " + x.m->reason;
        r.line({what, ctx.clock(x.m->at), x.m->by, ctx.money(x.m->amount)});
    }
    return r;
}

Report exceptionsReport(const std::vector<const Check *> &checks, const std::vector<DrawerSession> &drawers,
                        const ReportContext &ctx)
{
    Report r;
    r.id = "exceptions";
    r.title = "Exceptions";
    r.subtitle = ctx.period;
    r.columns = {"Employee", "Times", "Amount"};

    struct Tally { std::int64_t times = 0; Money amount; };
    struct Kind { const char *title; std::vector<std::string> kinds; bool money; };
    const Kind kinds[] = {
        {"Voids (items already sent)", {"void"}, true},
        {"Error corrects (retail, before paying)", {"errorCorrect"}, true},
        {"Item returns (ITEM RETURN, scanned)", {"itemReturn"}, true},
        {"Discounts and comps", {"discount"}, true},
        {"Payments and discounts taken back", {"unpay", "undiscount"}, true},
        {"Reopened checks", {"reopen"}, true},
        {"Cancelled sales", {"cancel"}, true},
        {"Tax exempt sales (tax not charged)", {"taxExempt"}, true},
        // ID checks that weren't a scan (owner 2026-12-21: weren't in the End of Day exceptions).
        {"IDs checked by hand (date of birth typed)", {"ageHand"}, false},
        {"IDs refused", {"ageRefused"}, false},
        {"Moved, transferred or merged", {"move", "transfer", "merge"}, false},
    };
    struct Big { Money amount; std::string what; const Check *check; std::string who; };
    std::vector<Big> biggest;
    bool any = false;

    // First, anyone far above everyone else on shift: 3 times or more, and at
    // least 3 times as often as whoever else did it most. (Who was on shift:
    // whoever had checks, or did any of these.)
    {
        std::set<std::string> onShift;
        for (const Check *c : checks)
            if (!c->serverName.empty())
                onShift.insert(c->serverName);
        struct Watch { const char *title; std::vector<std::string> kinds; };
        const Watch watch[] = {
            {"Unusual: voids", {"void"}},
            {"Unusual: discounts and comps", {"discount"}},
            {"Unusual: payments and discounts taken back", {"unpay", "undiscount"}},
            {"Unusual: reopened checks", {"reopen"}},
            {"Unusual: drawer opened with no sale", {"noSale"}},
        };
        bool noted = false;
        for (const Watch &wch : watch) {
            std::map<std::string, std::int64_t> n;
            if (wch.kinds.front() == "noSale") {
                for (const DrawerSession &d : drawers)
                    for (const CashMovement &m : d.movements)
                        if (m.kind == CashMovement::Kind::NoSale && !m.by.empty())
                            ++n[m.by];
            } else {
                for (const Check *c : checks)
                    for (const CheckEvent &e : c->events)
                        if (!e.who.empty() && std::ranges::find(wch.kinds, e.kind) != wch.kinds.end())
                            ++n[e.who];
            }
            for (const auto &[who, times] : n)
                onShift.insert(who);
            std::vector<std::pair<std::string, std::int64_t>> flagged;
            for (const auto &[who, times] : n) {
                std::int64_t othersMost = 0;
                int others = 0;
                for (const std::string &o : onShift)
                    if (o != who) {
                        ++others;
                        othersMost = std::max(othersMost, n.contains(o) ? n.at(o) : 0);
                    }
                if (others > 0 && times >= 3 && times >= 3 * std::max<std::int64_t>(1, othersMost))
                    flagged.push_back({who, othersMost});
            }
            if (flagged.empty())
                continue;
            if (!noted) {
                r.columns = {"Employee", "Times", "Amount"};
                r.note("Far more than anyone else on shift (the third column: the most anyone else did). Often there's a "
                       "good reason; worth a look.");
                noted = true;
            }
            any = true;
            r.section(wch.title);
            for (const auto &[who, othersMost] : flagged)
                r.line({who, count(n.at(who)), "≤ " + std::to_string(othersMost)});
        }
    }

    for (const Kind &k : kinds) {
        std::map<std::string, Tally> byWho;
        for (const Check *c : checks) {
            for (const CheckEvent &e : c->events) {
                if (std::ranges::find(k.kinds, e.kind) == k.kinds.end())
                    continue;
                Tally &t = byWho[e.who.empty() ? std::string("(nobody logged in)") : e.who];
                ++t.times;
                t.amount += e.amount;
                if (k.money && e.amount.cents() != 0)
                    biggest.push_back({e.amount, e.reason.empty() ? e.what : e.what + " (" + e.reason + ")", c, e.who});
            }
        }
        if (byWho.empty())
            continue;
        any = true;
        r.section(k.title);
        std::vector<std::pair<std::string, Tally>> rows(byWho.begin(), byWho.end());
        std::ranges::stable_sort(rows, [](const auto &a, const auto &b) {
            return a.second.amount.cents() != b.second.amount.cents() ? a.second.amount.cents() > b.second.amount.cents()
                                                                      : a.second.times > b.second.times;
        });
        Tally all;
        for (const auto &[who, t] : rows) {
            r.line({who, count(t.times), k.money ? ctx.money(t.amount) : ""});
            all.times += t.times;
            all.amount += t.amount;
        }
        r.total({"All", count(all.times), k.money ? ctx.money(all.amount) : ""});

        // Voids and comps: why, when the screen asked.
        if (k.kinds.front() != "void" && k.kinds.front() != "discount" && k.kinds.front() != "cancel"
            && k.kinds.front() != "itemReturn")
            continue;
        std::map<std::string, Tally> byReason;
        bool reasons = false;
        for (const Check *c : checks)
            for (const CheckEvent &e : c->events)
                if (std::ranges::find(k.kinds, e.kind) != k.kinds.end()) {
                    reasons = reasons || !e.reason.empty();
                    Tally &t = byReason[e.reason.empty() ? std::string("(no reason given)") : e.reason];
                    ++t.times;
                    t.amount += e.amount;
                }
        if (!reasons)
            continue;
        r.section(k.kinds.front() == "void"         ? "Voids by reason"
                  : k.kinds.front() == "cancel"     ? "Cancelled sales by reason"
                  : k.kinds.front() == "itemReturn" ? "Item returns by reason"
                                                : "Discounts and comps by reason");
        std::vector<std::pair<std::string, Tally>> why(byReason.begin(), byReason.end());
        std::ranges::stable_sort(why, [](const auto &a, const auto &b) { return a.second.amount.cents() > b.second.amount.cents(); });
        for (const auto &[reason, t] : why)
            r.line({reason, count(t.times), ctx.money(t.amount)});
    }

    // Each payment changed to another kind, spelled out: a card changed to cash is money expected in the drawer.
    bool titled = false;
    for (const Check *c : checks)
        for (const PaymentChange &p : paymentChanges(*c)) {
            const CheckEvent &e = c->events[p.event];
            if (!titled)
                r.section("Payments changed to another kind");
            titled = any = true;
            r.line({"#" + std::to_string(c->id) + " · " + p.from + " to " + p.to + (p.reopened ? " · reopened" : ""),
                    (e.who.empty() ? std::string("(nobody logged in)") : e.who) + (ctx.clock ? " · " + ctx.clock(e.at) : ""),
                    ctx.money(e.amount)});
        }

    std::map<std::string, std::int64_t> noSales;
    for (const DrawerSession &d : drawers)
        for (const CashMovement &m : d.movements)
            if (m.kind == CashMovement::Kind::NoSale)
                ++noSales[m.by.empty() ? std::string("(nobody logged in)") : m.by];
    if (!noSales.empty()) {
        any = true;
        r.section("Drawer opened with no sale");
        std::int64_t all = 0;
        for (const auto &[who, n] : noSales) {
            r.line({who, count(n), ""});
            all += n;
        }
        r.total({"All", count(all), ""});
        // Why (the No Sale reason buttons).
        std::map<std::string, std::int64_t> why;
        for (const DrawerSession &d : drawers)
            for (const CashMovement &m : d.movements)
                if (m.kind == CashMovement::Kind::NoSale)
                    ++why[m.reason.empty() ? std::string("(no reason given)") : m.reason];
        if (why.size() > 1 || !why.contains("(no reason given)")) {
            r.section("No sale: why");
            for (const auto &[reason, n] : why)
                r.line({reason, count(n), ""});
        }
    }

    if (!any) {
        r.note("No voids, discounts, payments taken back, reopened or moved checks, or drawers opened with no sale.");
        return r;
    }
    if (!biggest.empty()) {
        std::ranges::stable_sort(biggest, [](const Big &a, const Big &b) { return a.amount.cents() > b.amount.cents(); });
        r.section("The biggest ones");
        for (std::size_t i = 0; i < biggest.size() && i < 10; ++i) {
            const Big &b = biggest[i];
            r.line({b.what + " · " + b.check->label + " #" + std::to_string(b.check->id), b.who, ctx.money(b.amount)});
        }
    }
    return r;
}

std::vector<PaymentChange> paymentChanges(const Check &check)
{
    std::vector<PaymentChange> out;
    bool reopened = false;
    for (std::size_t i = 0; i < check.events.size(); ++i) {
        const CheckEvent &e = check.events[i];
        reopened = reopened || e.kind == "reopen";
        if (e.kind != "unpay" || e.tender.empty())
            continue;
        // How it was paid from then on, as the check stands; the same way again (a wrong amount): not a change.
        std::string to;
        bool other = false;
        std::set<std::string> named;
        for (const Payment &p : check.payments) {
            if (p.kind == TenderKind::Discount || p.at < e.at || !named.insert(p.tenderName).second)
                continue;
            other = other || p.tenderName != e.tender;
            to += (to.empty() ? "" : ", ") + p.tenderName;
        }
        if (other)
            out.push_back({i, e.tender, to, reopened});
    }
    return out;
}

const std::vector<std::string> &exceptionTypes()
{
    static const std::vector<std::string> types = {"void", "errorCorrect", "itemReturn", "discount", "takenBack", "reopen",
                                                   "cancel", "noSale", "refund", "ageHand", "ageRefused", "taxExempt"};
    return types;
}

std::string exceptionReportSection(const std::string &type)
{
    static const std::map<std::string, std::string> sections = {
        {"void", "Voids (items already sent)"},
        {"errorCorrect", "Error corrects (retail, before paying)"},
        {"itemReturn", "Item returns (ITEM RETURN, scanned)"},
        {"discount", "Discounts and comps"},
        {"takenBack", "Payments and discounts taken back"},
        {"reopen", "Reopened checks"},
        {"cancel", "Cancelled sales"},
        {"noSale", "Drawer opened with no sale"},
        {"taxExempt", "Tax exempt sales (tax not charged)"},
        {"ageHand", "IDs checked by hand (date of birth typed)"},
        {"ageRefused", "IDs refused"},
    };
    const auto it = sections.find(type);
    return it == sections.end() ? std::string() : it->second;
}

std::vector<ExceptionEntry> exceptionEntries(const std::vector<const Check *> &checks, const std::vector<DrawerSession> &drawers,
                                             const std::vector<Refund> &refunds)
{
    // The check event kinds, as the Exceptions report groups them.
    static const std::map<std::string, std::string> typeOf = {
        {"void", "void"}, {"errorCorrect", "errorCorrect"}, {"itemReturn", "itemReturn"}, {"discount", "discount"}, {"unpay", "takenBack"},
        {"undiscount", "takenBack"}, {"reopen", "reopen"}, {"cancel", "cancel"}, {"ageHand", "ageHand"},
        {"ageRefused", "ageRefused"}, {"taxExempt", "taxExempt"}};
    const auto nobody = [](const std::string &who) { return who.empty() ? std::string("(nobody logged in)") : who; };
    std::vector<ExceptionEntry> out;
    for (const Check *c : checks) {
        const std::vector<PaymentChange> changes = paymentChanges(*c);
        for (std::size_t i = 0; i < c->events.size(); ++i) {
            const CheckEvent &e = c->events[i];
            const auto t = typeOf.find(e.kind);
            if (t == typeOf.end())
                continue;
            ExceptionEntry x;
            x.at = e.at;
            x.who = t->second == "ageHand" || t->second == "ageRefused" ? e.who : nobody(e.who);
            x.type = t->second;
            x.checkId = c->id;
            x.checkLabel = c->label;
            x.what = e.what;
            x.amount = e.amount;
            x.reason = e.reason;
            for (const PaymentChange &p : changes)
                if (p.event == i)
                    x.what += ", changed to " + p.to;
            // A manager's approval on the spot is noted just before what it allowed (within a minute).
            for (std::size_t j = i; j-- > 0;) {
                const CheckEvent &a = c->events[j];
                if (a.kind != "approval") {
                    if (typeOf.contains(a.kind))
                        break;
                    continue;
                }
                if (e.at - a.at <= 60'000) {
                    if (!a.reason.empty())
                        x.approvedBy = a.reason;
                    else if (const auto k = a.what.rfind("approved by "); k != std::string::npos)
                        x.approvedBy = a.what.substr(k + 12);
                }
                break;
            }
            out.push_back(std::move(x));
        }
    }
    for (const DrawerSession &d : drawers)
        for (const CashMovement &m : d.movements)
            if (m.kind == CashMovement::Kind::NoSale) {
                ExceptionEntry x;
                x.at = m.at;
                x.who = nobody(m.by);
                x.type = "noSale";
                x.what = "No Sale";
                x.reason = m.reason;
                x.drawer = d.name;
                out.push_back(std::move(x));
            }
    for (const Refund &r : refunds) {
        ExceptionEntry x;
        x.at = r.at;
        x.who = nobody(r.by);
        x.type = "refund";
        x.checkId = r.checkId;
        x.checkLabel = r.checkLabel;
        x.what = "Refund: " + r.tenderName;
        x.amount = r.amount;
        x.reason = r.reason;
        out.push_back(std::move(x));
    }
    std::ranges::stable_sort(out, [](const ExceptionEntry &a, const ExceptionEntry &b) { return a.at > b.at; });
    return out;
}

Report changesReport(const std::vector<Change> &changes, const ReportContext &ctx)
{
    Report r;
    r.id = "changes";
    r.title = "Changes";
    r.subtitle = ctx.period;
    r.columns = {"", "Before", "After"};
    if (changes.empty()) {
        r.note("Nothing was changed on the manager screens, the menu or the pages.");
        return r;
    }
    std::string area;
    for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
        const Change &c = *it;
        const std::string what = c.item.empty() ? c.field
                                 : c.field.empty() ? c.item
                                                   : c.item + " · " + c.field;
        r.line({ctx.clock(c.at) + " · " + c.who + " · " + c.area + (what.empty() ? "" : ": " + what), c.before, c.after});
    }
    r.total({"All", count(std::int64_t(changes.size())), ""});
    return r;
}

Report depositReport(const std::vector<DrawerSession> &drawers, const std::vector<Check> &closed,
                     const std::vector<const Check *> &open, const ReportContext &ctx, const std::vector<Refund> &refunds)
{
    const TaxRates &rates = ctx.settings.tax;
    Report r;
    r.id = "deposit";
    r.title = "Deposit and Balance";
    r.subtitle = ctx.period;
    r.columns = {"", "Amount"};

    // Cash: each drawer (or server bank), counted or still expected.
    r.section("Cash to take to the bank");
    Money deposit, overShort;
    bool uncounted = false;
    for (const DrawerSession &d : drawers) {
        Money cash;
        for (const Check &c : closed)
            if (c.drawerSession == d.id)
                cash += cashIntoDrawer(c, rates);
        const Money inDrawer = d.open() ? d.startingCash + cash + d.movementsTotal() : d.counted;
        if (d.open())
            uncounted = true;
        else
            overShort += d.overShort();
        r.line({d.name + (d.open() ? " (not counted yet: expected)" : " (counted)"), ctx.money(inDrawer)});
        r.line({"  keep as starting cash", ctx.money(-d.startingCash)});
        deposit += inDrawer - d.startingCash;
    }
    if (drawers.empty())
        r.line({"No drawer was opened", ctx.money(Money())});
    r.total({"Cash deposit", ctx.money(deposit)});
    if (uncounted)
        r.note("Some drawers aren't counted yet: their cash is what should be there.");

    // What was sold, and how it was paid.
    Money due, cashNet, cards, cardTips, giftCards, house, coupons, other;
    for (const Check &c : closed) {
        const Totals t = c.totals(rates);
        due += t.total + t.rounding;
        cashNet += t.cashNet();
        cardTips += t.tips;
        for (const Payment &p : c.payments) {
            switch (p.kind) {
            case TenderKind::Card: cards += p.amount; break;
            case TenderKind::GiftCard: giftCards += p.amount; break;
            case TenderKind::HouseAccount: house += p.amount; break;
            case TenderKind::Coupon: coupons += p.amount; break;
            case TenderKind::Cash:
            case TenderKind::Discount: break;
            }
        }
    }
    r.section("Cards to settle");
    r.line({"Card payments", ctx.money(cards)});
    r.line({"Card tips", ctx.money(cardTips)});
    // Card refunds today (on any day's checks) come off the batch; cash
    // refunds already came out of the drawers.
    Money cardRefunds;
    for (const Refund &x : refunds)
        if (x.method != "cash")
            cardRefunds += x.amount;
    if (cardRefunds.cents() != 0)
        r.line({"Card refunds", ctx.money(-cardRefunds)});
    r.total({"Card batch", ctx.money(cards + cardTips - cardRefunds)});

    r.section("Book balance");
    r.line({"Sold (with tax)", ctx.money(due)});
    r.line({"Cash", ctx.money(cashNet)});
    r.line({"Cards", ctx.money(cards)});
    if (giftCards.cents() != 0)
        r.line({"Gift cards (already paid for)", ctx.money(giftCards)});
    if (house.cents() != 0)
        r.line({"House accounts (to collect)", ctx.money(house)});
    if (coupons.cents() != 0)
        r.line({"Store coupons (taken as payment)", ctx.money(coupons)});
    const Money collected = cashNet + cards + giftCards + house + coupons;
    r.total({"Collected", ctx.money(collected)});
    const Money diff = collected - due;
    r.total({diff.cents() == 0 ? "Balanced" : diff.cents() > 0 ? "Collected more than sold" : "Collected less than sold",
             ctx.money(diff)});
    if (!drawers.empty() && !uncounted)
        r.line({overShort.cents() < 0 ? "Drawers short" : overShort.cents() > 0 ? "Drawers over" : "Drawers balanced",
                ctx.money(overShort)});
    if (!open.empty()) {
        Money owed;
        for (const Check *c : open)
            owed += c->totals(rates).balance;
        r.line({"Still open: " + count(std::int64_t(open.size())) + " checks", ctx.money(owed)});
    }
    return r;
}

Report openingReport(const DrawerSession &d, const ReportContext &ctx)
{
    Report r;
    r.id = "opening";
    r.title = "Drawer opened";
    r.subtitle = ctx.period;
    r.columns = {"", "Amount"};
    r.section(d.name);
    r.line({"Opened by " + d.openedBy, ctx.clock(d.openedAt)});
    const auto part = [&](const std::string &what, Money counted, std::int64_t shouldCents,
                          const std::vector<std::pair<std::int64_t, int>> &pieces) {
        r.line({what, ""});
        for (const auto &[cents, n] : pieces)
            r.line({"   " + std::to_string(n) + " x " + ctx.money(Money::fromCents(cents)),
                    ctx.money(Money::fromCents(cents * n))});
        r.total({what + " counted", ctx.money(counted)});
        if (shouldCents > 0) {
            const Money diff = counted - Money::fromCents(shouldCents);
            r.line({"Should be", ctx.money(Money::fromCents(shouldCents))});
            if (diff.cents() != 0)
                r.line({diff.cents() < 0 ? "Short" : "Over", ctx.money(diff)});
        }
    };
    // Other in the till (a check taken but not rung as its own payment) goes with its bills and coins.
    std::vector<std::pair<std::int64_t, int>> till = d.tillPieces;
    const auto partWithOther = [&](const std::string &what, Money counted, std::int64_t shouldCents) {
        r.line({what, ""});
        for (const auto &[cents, n] : till)
            r.line({"   " + std::to_string(n) + " x " + ctx.money(Money::fromCents(cents)),
                    ctx.money(Money::fromCents(cents * n))});
        if (d.tillOther.cents() > 0)
            r.line({"   Other (checks, etc.)", ctx.money(d.tillOther)});
        r.total({what + " counted", ctx.money(counted)});
        if (shouldCents > 0) {
            const Money diff = counted - Money::fromCents(shouldCents);
            r.line({"Should be", ctx.money(Money::fromCents(shouldCents))});
            if (diff.cents() != 0)
                r.line({diff.cents() < 0 ? "Short" : "Over", ctx.money(diff)});
        }
    };
    partWithOther("Till (in the drawer)", d.startingCash, ctx.settings.openingTillCents);
    if (d.changeFund.cents() > 0 || !d.changePieces.empty() || ctx.settings.openingChangeCents > 0)
        part("Change fund (under the drawer)", d.changeFund, ctx.settings.openingChangeCents, d.changePieces);
    r.total({"Total bank", ctx.money(d.startingCash + d.changeFund)});
    // Against the last count here: who took it as it was, or what's off (owner 2026-12-24).
    if (!d.openHow.empty()) {
        r.line({"Last count, by " + d.leftBy, ctx.money(d.leftTill + d.leftChange)});
        const Money off = d.startingCash + d.changeFund - d.leftTill - d.leftChange;
        if (off.cents() != 0)
            r.total({off.cents() < 0 ? "Short of the last count" : "Over the last count", ctx.money(off)});
        r.line({(d.openHow == "accepted" ? "Checked and accepted by " : d.openHow == "changed" ? "Last count changed by " : "Counted new by ")
                    + d.openedBy, ""});
    }
    r.line({"", ""});
    r.line({"Signed: ____________________", ""});
    return r;
}

Report drawerReport(const std::vector<DrawerSession> &drawers, const std::vector<Check> &closed,
                    const ReportContext &ctx)
{
    Report r;
    r.id = "drawer";
    r.title = "Drawers";
    r.subtitle = ctx.period;
    r.columns = {"", "Amount"};
    if (drawers.empty()) {
        r.note("No drawer has been opened.");
        return r;
    }
    const TaxRates &rates = ctx.settings.tax;
    for (const DrawerSession &d : drawers) {
        Money cash;
        std::int64_t checks = 0;
        for (const Check &c : closed) {
            if (c.drawerSession == d.id) {
                cash += cashIntoDrawer(c, rates);
                ++checks;
            }
        }
        r.section(d.name);
        r.line({"Opened by " + d.openedBy, ctx.clock(d.openedAt)});
        r.line({"Starting cash", ctx.money(d.startingCash)});
        r.line({"Cash sales (" + count(checks) + ")", ctx.money(cash)});   // (how many checks)
        std::int64_t noSales = 0;
        for (const CashMovement &m : d.movements) {
            if (m.kind == CashMovement::Kind::NoSale) {
                ++noSales;
                continue;
            }
            const std::string what = m.kind == CashMovement::Kind::PaidIn ? "Paid in"
                                     : m.kind == CashMovement::Kind::TipPayout ? "Tips paid out"
                                                                               : "Paid out";
            r.line({what + (m.reason.empty() ? "" : ": " + m.reason), ctx.money(m.effect())});
        }
        if (noSales > 0)
            r.line({"Opened with no sale (" + count(noSales) + ")", ""});
        const Money expected = d.open() ? d.startingCash + cash + d.movementsTotal() : d.expected;
        r.total({"Expected in drawer", ctx.money(expected)});
        if (!d.open() && d.countedDeposit.cents() > 0)
            r.line({"Expected deposit (leaving " + ctx.money(d.startingCash) + ")", ctx.money(expected - d.startingCash)});
        if (!d.open()) {
            if (d.countedDeposit.cents() > 0)
                r.line({"Till left in the drawer", ctx.money(d.counted - d.countedDeposit)});
            for (const auto &[cents, n] : d.countedPieces)
                r.line({"   " + std::to_string(n) + " x " + ctx.money(Money::fromCents(cents)),
                        ctx.money(Money::fromCents(cents * n))});
            if (d.countedOther.cents() > 0)
                r.line({"   Other (checks, etc.)", ctx.money(d.countedOther)});
            if (d.countedDeposit.cents() > 0)
                r.line({"Deposit", ctx.money(d.countedDeposit)});
            r.line({"Counted by " + d.closedBy + (d.blind ? " (blind)" : ""), ctx.money(d.counted)});
            const Money diff = d.overShort();
            r.total({diff.cents() < 0 ? "Short" : diff.cents() > 0 ? "Over" : "Balanced", ctx.money(diff)});
        }
        const auto pieceLines = [&](const std::vector<std::pair<std::int64_t, int>> &pieces) {
            for (const auto &[cents, n] : pieces)
                r.line({"   " + std::to_string(n) + " x " + ctx.money(Money::fromCents(cents)),
                        ctx.money(Money::fromCents(cents * n))});
        };
        if (!d.tillPieces.empty() || d.tillOther.cents() > 0) {
            r.line({"Till when opened", ctx.money(d.startingCash)});
            pieceLines(d.tillPieces);
            if (d.tillOther.cents() > 0)
                r.line({"   Other (checks, etc.)", ctx.money(d.tillOther)});
        }
        // The change fund under the drawer: counted on its own, not part of the drawer's cash.
        if (d.changeFund.cents() > 0) {
            r.line({"Change fund (under the drawer)", ctx.money(d.changeFund)});
            pieceLines(d.changePieces);
            if (!d.open()) {
                r.line({"Change fund counted", ctx.money(d.changeCounted)});
                pieceLines(d.changeCountedPieces);
                const Money cdiff = d.changeCounted - d.changeFund;
                r.total({cdiff.cents() < 0 ? "Change fund short" : cdiff.cents() > 0 ? "Change fund over" : "Change fund balanced",
                         ctx.money(cdiff)});
            }
        }
        // The stand-alone card terminal's total, typed at Close drawer, beside the cards rung here.
        if (d.cardTerminalEntered) {
            r.line({"Card terminal (day so far)", ctx.money(d.cardTerminal)});
            r.line({"Cards rung today (with tips)", ctx.money(d.cardsRung)});
            const Money day = d.cardTerminal - d.cardsRung;
            r.line({day.cents() < 0 ? "Cards short today" : day.cents() > 0 ? "Cards over today" : "Cards balanced today",
                    ctx.money(day)});
            const Money shift = d.cardDiffShift();
            if (d.cardDiffBefore.cents() != 0)
                r.line({"Cards since the last count", ctx.money(shift)});
            // A card rung as cash (or cash as card) shows on both and cancels here.
            const Money net = d.overShort() + shift;
            r.total({net.cents() < 0 ? "Cash + cards short" : net.cents() > 0 ? "Cash + cards over" : "Cash + cards balanced",
                     ctx.money(net)});
        }
    }
    return r;
}

// Left for the next shift (owner 2026-12-07: "a final drawer count slip for the next shift to compare if
// drawer is off"): what a drawer counted at close keeps for tomorrow, bill by bill: the till left in it (the
// deposit taken out) and the change fund under it. The opener counts against it.
Report nextShiftSlip(const DrawerSession &d, const ReportContext &ctx)
{
    Report r;
    r.id = "next-shift";
    r.title = "Left for next shift";
    r.subtitle = ctx.period;
    r.columns = {"", "Amount"};
    r.section(d.name);
    r.line({"Counted by " + d.closedBy, ctx.clock ? ctx.clock(d.closedAt) : std::string()});
    const auto pieceLines = [&](const std::vector<std::pair<std::int64_t, int>> &pieces) {
        for (const auto &[cents, n] : pieces)
            r.line({"   " + std::to_string(n) + " x " + ctx.money(Money::fromCents(cents)), ctx.money(Money::fromCents(cents * n))});
    };
    const Money till = d.counted - d.countedDeposit;
    r.total({"Till left in the drawer", ctx.money(till)});
    pieceLines(d.countedPieces);
    if (d.countedOther.cents() > 0)
        r.line({"   Other (checks, etc.)", ctx.money(d.countedOther)});
    Money left = till;
    if (d.changeFund.cents() > 0) {
        r.total({"Change fund (under the drawer)", ctx.money(d.changeCounted)});
        pieceLines(d.changeCountedPieces);
        left += d.changeCounted;
    }
    r.total({"Total left", ctx.money(left)});
    r.note("The next opening count should match this. Keep it with the drawer.");
    return r;
}

Report tipsReport(const std::map<std::string, TipShare> &shares, const ReportContext &ctx)
{
    Report r;
    r.id = "tips";
    r.title = "Tips";
    r.subtitle = ctx.period;
    const bool outs = !ctx.settings.tipOuts.empty(), pool = !ctx.settings.tipPool.empty();
    const bool cash = std::ranges::any_of(shares, [](const auto &x) { return x.second.cash.cents() != 0; });
    // The columns that mean something here: cash told, tip-outs, the pool.
    const auto row = [&](const std::string &name, const TipShare &x) {
        std::vector<std::string> cells{name, ctx.money(x.tips)};
        if (cash) cells.push_back(ctx.money(x.cash));
        cells.push_back(ctx.money(x.gratuity));
        if (outs) cells.push_back(ctx.money(x.tipOut));
        if (pool) cells.push_back(ctx.money(x.toPool));
        if (outs || pool) cells.push_back(ctx.money(x.fromPool));
        cells.push_back(ctx.money(x.paid));
        cells.push_back(ctx.money(x.owed()));
        return cells;
    };
    r.columns = {outs || pool ? "Staff" : "Server", "Card tips"};
    if (cash) r.columns.push_back("Cash tips");
    r.columns.push_back("Gratuity");
    if (outs) r.columns.push_back("Tipped out");
    if (pool) r.columns.push_back("Into pool");
    if (outs || pool) r.columns.push_back("From pools");
    r.columns.push_back("Paid out");
    r.columns.push_back("Owed");
    TipShare all;
    for (const auto &[id, x] : shares) {
        if (x.earned.cents() == 0 && x.fromPool.cents() == 0 && x.paid.cents() == 0)
            continue;
        r.line(row(x.name, x));
        all.tips += x.tips;
        all.cash += x.cash;
        all.gratuity += x.gratuity;
        all.earned += x.earned;
        all.tipOut += x.tipOut;
        all.toPool += x.toPool;
        all.fromPool += x.fromPool;
        all.paid += x.paid;
    }
    if (all.earned.cents() == 0 && all.paid.cents() == 0) {
        r.note("No tips yet.");
        return r;
    }
    r.total(row("All staff", all));
    if (pool) {
        std::string jobs;
        for (const auto &[role, share] : ctx.settings.tipPool)
            jobs += (jobs.empty() ? "" : ", ") + role + "s " + std::to_string(share) + "%";
        r.note("Tip pool: everyone in it puts in their tips and takes out by hours worked times their share (" + jobs + ").");
    }
    if (cash)
        r.note("Cash tips: told at clock out; already in their pockets, so counted as paid out.");
    for (const PosSettings::TipOut &t : ctx.settings.tipOuts)
        r.note("Tip-out: " + std::to_string(t.percentBp / 100) + (t.percentBp % 100 ? "." + std::to_string(t.percentBp % 100) : "")
               + "% of " + (t.basis == "sales" ? "sales" : "tips") + " to " + t.role + "s, split by hours.");
    return r;
}

std::map<std::string, TipShare> tipShares(const std::vector<Check> &closed, const std::vector<DrawerSession> &drawers,
                                          const PosSettings &settings, const std::vector<Employee> &employees,
                                          const std::map<std::string, double> &hours,
                                          const std::map<std::string, Money> &cashTips)
{
    std::map<std::string, TipShare> out;
    std::map<std::string, Money> sales;
    for (const Check &c : closed) {
        const Totals t = c.totals(settings.tax);
        TipShare &s = out[c.serverId];
        s.name = c.serverName;
        s.tips += t.tips + c.cashTip;   // card tips, and cash ones handed to whoever took the payment
        s.gratuity += t.gratuity;
        s.earned += t.tips + t.gratuity + c.cashTip;
        sales[c.serverId] += t.subtotal;
    }
    std::map<std::string, const Employee *> byId;
    for (const Employee &e : employees) {
        byId[e.id] = &e;
        if (out.contains(e.id))
            out[e.id].name = e.name;
    }
    const auto roleOf = [&](const std::string &id) { return byId.contains(id) ? byId[id]->role : std::string(); };
    // Cash tips told at clock out: theirs, and already in their pocket.
    for (const auto &[id, cash] : cashTips) {
        if (cash.cents() <= 0)
            continue;
        TipShare &s = out[id];
        if (s.name.empty() && byId.contains(id))
            s.name = byId[id]->name;
        s.cash += cash;
        s.earned += cash;
        s.paid += cash;
    }

    for (const PosSettings::TipOut &rule : settings.tipOuts) {
        // Who shares this pool: that role, worked today.
        std::vector<std::pair<std::string, double>> crew;
        double crewHours = 0;
        for (const auto &[id, h] : hours) {
            if (h > 0 && roleOf(id) == rule.role) {
                crew.emplace_back(id, h);
                crewHours += h;
            }
        }
        if (crew.empty())
            continue;   // nobody to tip out to today
        Money pool;
        for (auto &[id, s] : out) {
            if (roleOf(id) == rule.role)
                continue;
            const Money base = rule.basis == "sales" ? sales[id] : s.earned;
            Money share = base.percent(rule.percentBp);
            const Money left = s.earned - s.tipOut;
            if (share > left)
                share = left;   // never more than they took in
            if (share.cents() <= 0)
                continue;
            s.tipOut += share;
            pool += share;
        }
        // Split by hours; the cents left over go to whoever worked longest.
        Money given;
        std::string longest;
        double most = -1;
        for (const auto &[id, h] : crew) {
            const Money part = Money::fromCents(std::int64_t(double(pool.cents()) * h / crewHours));
            TipShare &s = out[id];
            if (s.name.empty() && byId.contains(id))
                s.name = byId[id]->name;
            s.fromPool += part;
            given += part;
            if (h > most) {
                most = h;
                longest = id;
            }
        }
        out[longest].fromPool += pool - given;
    }

    // The tip pool: everyone in it who worked today puts in their tips (after
    // tip-outs) and takes out by hours times their job's share. Someone's
    // own setting wins: "in" (a full share) or "out" (keeps their tips).
    if (!settings.tipPool.empty()) {
        const auto shareOf = [&](const std::string &id) {
            const std::string own = byId.contains(id) ? byId[id]->tipPool : std::string();
            if (own == "out")
                return 0;
            if (own == "in")
                return 100;
            const auto it = settings.tipPool.find(roleOf(id));
            return it == settings.tipPool.end() ? 0 : it->second;
        };
        std::vector<std::pair<std::string, double>> members;   // id, hours x share
        double weight = 0;
        for (const auto &[id, h] : hours) {
            if (h <= 0 || shareOf(id) <= 0)
                continue;
            members.emplace_back(id, h * shareOf(id));
            weight += h * shareOf(id);
        }
        if (!members.empty() && weight > 0) {
            Money pool;
            for (const auto &[id, w] : members) {
                TipShare &s = out[id];
                if (s.name.empty() && byId.contains(id))
                    s.name = byId[id]->name;
                const Money in = s.earned - s.tipOut;
                if (in.cents() > 0) {
                    s.toPool += in;
                    pool += in;
                }
            }
            Money given;
            std::string most;
            double heaviest = -1;
            for (const auto &[id, w] : members) {
                const Money part = Money::fromCents(std::int64_t(double(pool.cents()) * w / weight));
                out[id].fromPool += part;
                given += part;
                if (w > heaviest) {
                    heaviest = w;
                    most = id;
                }
            }
            out[most].fromPool += pool - given;   // the cents left over
        }
    }
    for (const DrawerSession &d : drawers) {
        for (const CashMovement &m : d.movements) {
            if (m.kind == CashMovement::Kind::TipPayout) {
                TipShare &s = out[m.employeeId];
                if (s.name.empty())
                    s.name = byId.contains(m.employeeId) ? byId[m.employeeId]->name : m.employeeId;
                s.paid += m.amount;
            }
        }
    }
    return out;
}

Report accountsReport(const std::vector<GiftCard> &cards, const std::vector<CustomerRecord> &customers,
                      std::int64_t since, const ReportContext &ctx)
{
    Report r;
    r.id = "accounts";
    r.title = "Gift Cards & Accounts";
    r.subtitle = ctx.period;
    r.columns = {"", "Count", "Amount"};

    std::int64_t sold = 0, spent = 0, live = 0;
    Money soldAmount, spentAmount, outstanding;
    for (const GiftCard &g : cards) {
        for (const LedgerEntry &e : g.history) {
            if (e.at < since)
                continue;
            if (e.kind == "sale") {
                ++sold;
                soldAmount += e.amount;
            } else if (e.kind == "reopen") {   // a sale taken back
                --sold;
                soldAmount += e.amount;
            } else if (e.kind == "spend") {
                ++spent;
                spentAmount -= e.amount;
            } else if (e.kind == "refund") {   // a card payment removed
                --spent;
                spentAmount -= e.amount;
            }
        }
        if (g.balance.cents() > 0) {
            ++live;
            outstanding += g.balance;
        }
    }
    r.section("Gift cards");
    r.line({"Sold and reloaded", count(sold), ctx.money(soldAmount)});
    r.line({"Spent", count(spent), ctx.money(spentAmount)});
    r.total({"Still on cards (owed by the store)", count(live), ctx.money(outstanding)});

    r.section("House accounts");
    Money charged, paid, owed;
    std::vector<const CustomerRecord *> owing;
    for (const CustomerRecord &c : customers) {
        for (const LedgerEntry &e : c.account) {
            if (e.at < since)
                continue;
            if (e.kind == "payment")
                paid -= e.amount;
            else
                charged += e.amount;   // charges, less any taken back
        }
        if (c.houseAccount && c.accountBalance.cents() != 0) {
            owing.push_back(&c);
            owed += c.accountBalance;
        }
    }
    r.line({"Charged", "", ctx.money(charged)});
    r.line({"Paid", "", ctx.money(paid)});
    std::ranges::sort(owing, [](const CustomerRecord *a, const CustomerRecord *b) {
        return a->accountBalance > b->accountBalance;
    });
    for (const CustomerRecord *c : owing)
        r.line({(c->name.empty() ? c->phone : c->name) + (c->accountLimit.cents() > 0 && c->accountBalance >= c->accountLimit
                                                             ? "  (at the limit)" : ""),
                "", ctx.money(c->accountBalance)});
    r.total({"Owed to the store", count(std::int64_t(owing.size())), ctx.money(owed)});
    return r;
}


Report giftCardsSubReport(const std::string &mode, const std::vector<GiftCard> &cards, const std::vector<Check> &checks,
                          std::int64_t fromMs, std::int64_t toMs, const ReportContext &ctx, bool showPins)
{
    Report r; r.id = mode; r.subtitle = ctx.period;
    std::map<std::int64_t, std::string> staff;
    for (const Check &c : checks) if (!c.serverName.empty()) staff[c.id] = c.serverName;
    auto fmtCust = [](const std::string &s, const std::string &fallback) -> std::string {
        std::string v = (s.empty() || s == "-" || s == "PatronPal") ? fallback : s;
        if (v.empty() || v == "-") return "-";
        if (v.find(',') != std::string::npos) return v.substr(0, 29);
        auto p = v.find(' ');
        if (p == std::string::npos) return v.substr(0, 14);
        return v.substr(0, std::min<std::size_t>(p, 14)) + ", " + v.substr(p + 1, 14);
    };
    auto splitFL = [](const std::string &full) -> std::pair<std::string, std::string> {
        if (full.empty() || full == "-") return {"-", "-"};
        if (full == "Maloney") return {"-", "Maloney"};
        auto pos = full.find(' ');
        if (pos == std::string::npos) return {full.substr(0, 14), "-"};
        return {full.substr(0, std::min<std::size_t>(pos, 14)), full.substr(pos + 1, 14)};
    };
    if (mode == "gc_tx") {
        r.title = "Gift Cards — Transactions Audit (Landscape)";
        r.columns = {"Date/Time", "Card #", "First Name", "Last Name", "Purchased By (Customer)", "Sold By", "Activity", "Amount"};
        Money tot; std::int64_t cnt = 0;
        for (const GiftCard &g : cards) {
            auto [fnm, lnm] = splitFL(g.issuedTo);
            for (const LedgerEntry &e : g.history) {
                if ((fromMs > 0 && e.at < fromMs) || (toMs > 0 && e.at > toMs)) continue;
                std::string emp = staff.count(e.checkId) ? staff[e.checkId] : (e.at == 1767225600000LL ? "PatronPal" : "Staff");
                r.line({ctx.clock(e.at), g.number, fnm, lnm, fmtCust(g.purchasedBy, g.issuedTo), emp, e.what, ctx.money(e.amount)});
                tot += e.amount; ++cnt;
            }
        }
        r.total({"Total Transactions", count(cnt), "", "", "", "", "", ctx.money(tot)});
        return r;
    }
    r.title = mode == "gc_balances" ? "Gift Cards — Active Balances (>$0.00)" : mode == "gc_inactive" ? "Gift Cards — Inactive Inventory ($0.00)" : "Gift Cards — Activated & Issued Cards";
    r.columns = {"Card #", "PIN", "First Name", "Last Name", "Purchased By (Customer)", "Sold By", "Status / Date", "Balance"};
    Money tot; std::int64_t cnt = 0;
    for (const GiftCard &g : cards) {
        const bool isAct = (g.issuedAt > 0 || !g.history.empty() || !g.issuedTo.empty() || g.balance.cents() > 0);
        if ((mode == "gc_activated" && !isAct) || (mode == "gc_balances" && g.balance.cents() <= 0) || (mode == "gc_inactive" && isAct)) continue;
        if (isAct && fromMs > 0 && g.issuedAt > 0 && g.issuedAt != 1767225600000LL && (g.issuedAt < fromMs || (toMs > 0 && g.issuedAt > toMs))) continue;
        std::int64_t cid = g.history.empty() ? 0 : g.history.front().checkId;
        std::string emp = staff.count(cid) ? staff[cid] : (g.issuedAt == 1767225600000LL ? "PatronPal" : (isAct ? "Staff" : "-"));
        std::string dt = g.issuedAt == 1767225600000LL ? "Imported" : "";
        if (g.issuedAt > 0 && g.issuedAt != 1767225600000LL) { std::time_t tm = g.issuedAt / 1000; char b[24]; if (std::strftime(b, sizeof(b), "%m/%d/%y", std::localtime(&tm))) dt = b; }
        std::string st = std::string(g.balance.cents() > 0 ? "ACTIVE" : (isAct ? "USED($0)" : "AVAIL")) + (dt.empty() ? "" : " · " + dt);
        auto [fnm, lnm] = splitFL(g.issuedTo);
        r.line({g.number, g.pin.empty() ? "----" : (showPins ? g.pin : "••••"), fnm, lnm, fmtCust(g.purchasedBy, g.issuedTo), emp, st, ctx.money(g.balance)});
        tot += g.balance; ++cnt;
    }
    r.total({"Total Matching Cards", count(cnt), "", "", "", "", "", ctx.money(tot)});
    return r;
}

Report kitchenReport(const std::vector<const Check *> &checks, int lateMinutes, const ReportContext &ctx)
{
    Report r;
    r.id = "kitchen";
    r.title = "Kitchen Times";
    r.subtitle = ctx.period;
    r.columns = {"", "Tickets", "Average", "Longest", "Late"};

    // A ticket: one send from one check to one station.
    struct Ticket { const Check *check; std::int64_t sentAt; std::string station; std::int64_t madeAt = 0; bool done = true; };
    std::map<std::tuple<std::int64_t, std::int64_t, std::string>, Ticket> tickets;
    for (const Check *c : checks) {
        for (const OrderLine &l : c->lines) {
            if (!l.sent || l.voided || l.isComment() || l.isGiftCard())
                continue;
            const std::string station = l.printer.empty() ? "kitchen" : l.printer;
            Ticket &t = tickets.try_emplace({c->id, l.sentAt, station}, Ticket{c, l.sentAt, station}).first->second;
            if (l.made)
                t.madeAt = std::max(t.madeAt, l.madeAt);
            else
                t.done = false;
        }
    }
    const auto minutes = [](std::int64_t ms) {
        const std::int64_t s = ms / 1000;
        return std::to_string(s / 60) + ":" + (s % 60 < 10 ? "0" : "") + std::to_string(s % 60);
    };
    struct Times { std::int64_t count = 0, total = 0, longest = 0, late = 0, waiting = 0; };
    std::map<std::string, Times> byStation;
    std::vector<const Ticket *> made;
    for (const auto &[key, t] : tickets) {
        Times &s = byStation[t.station];
        if (!t.done || t.madeAt == 0) {
            ++s.waiting;
            continue;
        }
        const std::int64_t took = t.madeAt - t.sentAt;
        ++s.count;
        s.total += took;
        s.longest = std::max(s.longest, took);
        if (took > std::int64_t(lateMinutes) * 60'000)
            ++s.late;
        made.push_back(&t);
    }
    if (byStation.empty()) {
        r.note("No orders have gone to the kitchen yet.");
        return r;
    }
    r.section("By station (sent to made)");
    Times all;
    for (const auto &[station, s] : byStation) {
        std::string name = station;
        if (!name.empty())
            name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
        r.line({name, count(s.count), s.count ? minutes(s.total / s.count) : "-", s.count ? minutes(s.longest) : "-",
                count(s.late)});
        all.count += s.count;
        all.total += s.total;
        all.longest = std::max(all.longest, s.longest);
        all.late += s.late;
        all.waiting += s.waiting;
    }
    r.total({"All", count(all.count), all.count ? minutes(all.total / all.count) : "-",
             all.count ? minutes(all.longest) : "-", count(all.late)});
    if (all.waiting)
        r.note(std::to_string(all.waiting) + (all.waiting == 1 ? " ticket is" : " tickets are") + " still being made.");
    r.note("Late: over " + std::to_string(lateMinutes) + " minutes (Store Settings).");

    std::ranges::sort(made, [](const Ticket *a, const Ticket *b) { return a->madeAt - a->sentAt > b->madeAt - b->sentAt; });
    if (!made.empty()) {
        r.section("Slowest tickets");
        for (std::size_t i = 0; i < std::min<std::size_t>(5, made.size()); ++i) {
            const Ticket *t = made[i];
            r.line({t->check->label + " #" + std::to_string(t->check->id) + " (" + t->station + ")", "",
                    ctx.clock(t->sentAt), minutes(t->madeAt - t->sentAt), t->check->rush ? "rush" : ""});
        }
    }
    return r;
}

namespace {
// "$1,234.50", "-$3.00", "12", "70.4%" -> the number; nullopt if none.
std::optional<double> numberIn(const std::string &text)
{
    std::string digits;
    bool any = false;
    for (char ch : text) {
        if ((ch >= '0' && ch <= '9') || ch == '.') {
            digits += ch;
            any = any || ch != '.';
        } else if (ch == '-' && digits.empty()) {
            digits += ch;
        }
    }
    if (!any)
        return std::nullopt;
    try {
        return std::stod(digits);
    } catch (...) {
        return std::nullopt;
    }
}
} // namespace

Report compareReports(const Report &now, const Report &before, const std::string &beforeLabel)
{
    Report r = now;
    if (r.columns.empty())
        r.columns = {"", "Amount"};
    r.columns.push_back(beforeLabel);
    r.columns.push_back("Change");
    for (ReportRow &row : r.rows) {
        if (row.kind != ReportRow::Kind::Line && row.kind != ReportRow::Kind::Total)
            continue;
        if (row.cells.size() < 2)
            row.cells.resize(2);
        std::string was = "-";
        for (const ReportRow &old : before.rows) {
            if (old.kind == row.kind && !old.cells.empty() && old.cells.front() == row.cells.front()) {
                was = old.cells.back();
                break;
            }
        }
        // Rows line up with the value columns: pad short ones.
        while (row.cells.size() < now.columns.size())
            row.cells.push_back("");
        std::string change;
        const auto a = numberIn(row.cells.back());
        const auto b = numberIn(was);
        if (a && b && *b != 0) {
            const double pct = (*a - *b) / std::abs(*b) * 100.0;
            char buf[32];
            std::snprintf(buf, sizeof buf, "%+.1f%%", pct);
            change = buf;
        } else if (a && b && *a == *b) {
            change = "0.0%";
        } else if (a && was != "-" && b && *b == 0) {
            change = "new";
        }
        row.cells.push_back(was);
        row.cells.push_back(change.empty() ? "-" : change);
    }
    r.subtitle = now.subtitle + " vs " + beforeLabel;
    return r;
}

Report tableTurns(const std::vector<Check> &closed, const ReportContext &ctx)
{
    Report r;
    r.id = "turns";
    r.title = "Table Turns";
    r.subtitle = ctx.period;
    r.columns = {"", "Checks", "Avg minutes", "Avg check", "Per guest"};
    struct Tally { std::int64_t checks = 0, minutes = 0, guests = 0; Money total; };
    std::map<int, Tally> bySize;   // 1-2, 3-4, 5-6, 7+ (by the first of each)
    std::map<std::string, Tally> byTable;
    Tally all;
    for (const Check &c : closed) {
        if (c.type != CheckType::DineIn || c.closedAt <= c.openedAt)
            continue;
        const std::int64_t minutes = (c.closedAt - c.openedAt) / 60'000;
        const Money total = c.totals(ctx.settings.tax).total;
        const int band = c.guests <= 2 ? 1 : c.guests <= 4 ? 3 : c.guests <= 6 ? 5 : 7;
        for (Tally *t : {&bySize[band], &byTable[c.label], &all}) {
            ++t->checks;
            t->minutes += minutes;
            t->guests += std::max(1, c.guests);
            t->total += total;
        }
    }
    if (all.checks == 0) {
        r.note("No dine-in checks closed yet.");
        return r;
    }
    const auto line = [&](const std::string &label, const Tally &t, bool total) {
        std::vector<std::string> cells{label, count(t.checks), std::to_string(t.minutes / t.checks),
                                       ctx.money(Money::fromCents(t.total.cents() / t.checks)),
                                       ctx.money(Money::fromCents(t.total.cents() / std::max<std::int64_t>(1, t.guests)))};
        if (total)
            r.total(cells);
        else
            r.line(cells);
    };
    r.section("By party size");
    for (const auto &[band, t] : bySize) {
        const std::string label = band == 1 ? "1 - 2 guests" : band == 3 ? "3 - 4 guests" : band == 5 ? "5 - 6 guests" : "7 or more";
        line(label, t, false);
    }
    r.section("By table");
    for (const auto &[table, t] : byTable)
        line(table, t, false);
    line("All tables", all, true);
    return r;
}

Report customersReport(const std::vector<Check> &closed, const ReportContext &ctx)
{
    Report r;
    r.id = "customers";
    r.title = "Customers";
    r.subtitle = ctx.period;
    r.columns = {"Customer · orders most", "Visits", "Spent", "Average", "Last visit"};
    struct Tally {
        std::string name;
        std::int64_t visits = 0, last = 0;
        Money spent;
        std::map<std::string, std::int64_t> items;
    };
    std::map<std::string, Tally> byCustomer;   // their id, else name + phone
    for (const Check &c : closed) {
        if (c.training || (c.customerId.empty() && c.customer.name.empty() && c.customer.phone.empty()))
            continue;
        const std::string key = !c.customerId.empty() ? c.customerId : c.customer.name + "|" + c.customer.phone;
        Tally &t = byCustomer[key];
        if (t.name.empty())
            t.name = !c.customer.name.empty() ? c.customer.name : c.customer.phone;
        ++t.visits;
        t.spent += c.totals(ctx.settings.tax).total;
        t.last = std::max(t.last, c.closedAt);
        for (const OrderLine &l : c.lines)
            if (!l.voided && !l.isComment())
                t.items[l.name] += l.counted();
    }
    if (byCustomer.empty()) {
        r.note("No checks with a customer on them (takeout, delivery, or Check... -> Customer).");
        return r;
    }
    std::vector<const Tally *> rows;
    for (const auto &[key, t] : byCustomer)
        rows.push_back(&t);
    std::ranges::stable_sort(rows, [](const Tally *a, const Tally *b) { return a->spent.cents() > b->spent.cents(); });
    r.section("Best customers first");
    std::int64_t visits = 0;
    Money spent;
    for (const Tally *t : rows) {
        std::string favorite;
        std::int64_t most = 0;
        for (const auto &[item, n] : t->items)
            if (n > most) {
                most = n;
                favorite = item;
            }
        r.line({favorite.empty() ? t->name : t->name + "  ·  " + favorite, count(t->visits), ctx.money(t->spent),
                ctx.money(t->spent.scaled(1, std::max<std::int64_t>(1, t->visits))),
                ctx.date ? ctx.date(t->last) : ctx.clock(t->last)});
        visits += t->visits;
        spent += t->spent;
    }
    r.total({count(std::int64_t(rows.size())) + " customers", count(visits), ctx.money(spent),
             ctx.money(spent.scaled(1, std::max<std::int64_t>(1, visits))), ""});
    return r;
}

Report royaltyReport(const std::vector<Check> &closed, const ReportContext &ctx)
{
    Report r;
    r.id = "royalty";
    r.title = "Royalty";
    r.subtitle = ctx.period;
    r.columns = {"", "Amount"};
    Money gross, discounts, net, buydowns;
    std::int64_t checks = 0;
    for (const Check &c : closed) {
        if (c.training)
            continue;
        const Totals t = c.totals(ctx.settings.tax);
        gross += t.itemsExTax;
        discounts += t.discountsExTax;
        buydowns += t.buydownsExTax;
        net += t.subtotal;
        ++checks;
        for (const OrderLine &l : c.lines)   // gift cards sold aren't sales yet
            if (l.isGiftCard() && !l.voided)
                net -= l.total();
    }
    Money refunded;
    eachRefund(ctx, [&](const Refund &x) {
        for (const Refund::Part &p : x.parts)
            if (!p.giftCard)
                refunded += p.amount;
    });
    net -= refunded;
    const auto pct = [](std::int64_t bp) {
        return std::to_string(bp / 100) + (bp % 100 ? "." + std::to_string(100 + bp % 100).substr(1) : "") + "%";
    };
    r.section("Sales");
    r.line({"Checks", count(checks)});
    r.line({"Item sales", ctx.money(gross)});
    r.line({"Discounts & comps", ctx.money(-discounts)});
    if (buydowns.cents() != 0)
        r.line({"Buydowns", ctx.money(-buydowns)});
    if (refunded.cents() != 0)
        r.line({"Refunded sales", ctx.money(-refunded)});
    r.total({"Net sales (no tax, no gift cards sold)", ctx.money(net)});
    r.section("Owed to the franchise");
    const Money royalty = net.percent(ctx.settings.royaltyBp), adFund = net.percent(ctx.settings.adFundBp);
    r.line({"Royalty (" + pct(ctx.settings.royaltyBp) + ")", ctx.money(royalty)});
    r.line({"Advertising fund (" + pct(ctx.settings.adFundBp) + ")", ctx.money(adFund)});
    r.total({"Total", ctx.money(royalty + adFund)});
    if (ctx.settings.royaltyBp == 0 && ctx.settings.adFundBp == 0)
        r.note("Set the percents in Manager -> Store Settings -> Royalty.");
    return r;
}

Report accountingReport(const std::vector<Check> &closed, const std::map<std::string, std::string> &familyOf,
                        const ReportContext &ctx)
{
    Report r;
    r.id = "accounting";
    r.title = "Accounting";
    r.subtitle = ctx.period;
    r.columns = {"Account", "Debit", "Credit"};
    std::map<std::string, Money> debit, credit;   // by key
    std::map<std::string, std::string> tenderNames;
    for (const Check &c : closed) {
        if (c.training)
            continue;
        const Totals t = c.totals(ctx.settings.tax);
        for (const OrderLine &l : c.lines) {
            if (l.voided || l.isComment())
                continue;
            if (l.isGiftCard()) {
                credit["giftCardsSold"] += c.lineSales(l, ctx.settings.tax);
                continue;
            }
            const auto f = familyOf.find(l.itemId);
            credit["sales:" + (f == familyOf.end() || f->second.empty() ? std::string("other") : f->second)] += c.lineSales(l, ctx.settings.tax);
        }
        for (const auto &[cls, amount] : t.taxByClass)
            credit["tax:" + toString(cls)] += amount;
        credit["gratuity"] += t.gratuity;
        credit["tips"] += t.tips;
        credit["rounding"] += t.rounding;
        // Prices including tax: discounts without the tax in them (staff meals their share of that),
        // so the books balance with sales and tax kept apart. Tax added on top: as taken off.
        const Money staffEx = t.discounts.cents() > 0
                                  ? t.staffMeals.scaled(t.discountsExTax.cents(), t.discounts.cents())
                                  : Money();
        debit["discounts"] += t.discountsExTax - staffEx;
        debit["staffMeals"] += staffEx;
        debit["buydowns"] += t.buydownsExTax;   // manufacturer buydowns: claimed back from the maker
        bool cashBooked = false;
        for (const Payment &p : c.payments) {
            tenderNames[p.tenderId] = p.tenderName;
            const std::string key = "tender:" + p.tenderId;
            switch (p.kind) {
            case TenderKind::Cash:
                if (!cashBooked)   // cash kept: tendered less change, once a check
                    debit[key] += t.cashNet();
                cashBooked = true;
                break;
            case TenderKind::Card: debit[key] += p.amount + p.tip; break;
            case TenderKind::GiftCard:
            case TenderKind::HouseAccount:
            case TenderKind::Coupon: debit[key] += p.amount; break;
            case TenderKind::Discount: break;
            }
        }
    }
    // Refunds: off the same accounts, and out of what it was paid with.
    eachRefund(ctx, [&](const Refund &x) {
        for (const Refund::Part &p : x.parts) {
            const auto f = familyOf.find(p.itemId);
            credit[p.giftCard ? std::string("giftCardsSold")
                              : "sales:" + (f == familyOf.end() || f->second.empty() ? std::string("other") : f->second)] -= p.amount;
        }
        for (const auto &[cls, amount] : x.taxes)
            credit["tax:" + toString(cls)] -= amount;
        credit["gratuity"] -= x.gratuity;
        tenderNames.try_emplace(x.tenderId, x.tenderName);
        debit["tender:" + x.tenderId] -= x.amount;
    });
    // The store's account for a key, else the general one ("sales" for
    // "sales:burgers"), else the key itself.
    const auto account = [&](const std::string &key) {
        const auto &chart = ctx.settings.accounts;
        if (const auto it = chart.find(key); it != chart.end())
            return it->second;
        if (const auto colon = key.find(':'); colon != std::string::npos)
            if (const auto it = chart.find(key.substr(0, colon)); it != chart.end())
                return it->second + " (" + key.substr(colon + 1) + ")";
        if (key.starts_with("tender:") && tenderNames.contains(key.substr(7)))
            return tenderNames.at(key.substr(7));
        return key;
    };
    // Accounts that share a number (sales:burgers and sales:salads both
    // "4000 Food sales") add up on one line.
    std::map<std::string, std::pair<Money, Money>> lines;
    for (const auto &[k, m] : debit)
        if (m.cents() != 0)
            lines[account(k)].first += m;
    for (const auto &[k, m] : credit)
        if (m.cents() != 0)
            lines[account(k)].second += m;
    if (lines.empty()) {
        r.note("No sales in this period.");
        return r;
    }
    Money debits, credits;
    r.section("Journal");
    for (const auto &[name, dc] : lines) {
        // A negative amount goes on the other side (rounding given back).
        Money d = dc.first, c = dc.second;
        if (d.cents() < 0) { c -= d; d = Money(); }
        if (c.cents() < 0) { d -= c; c = Money(); }
        r.line({name, d.cents() ? ctx.money(d) : "", c.cents() ? ctx.money(c) : ""});
        debits += d;
        credits += c;
    }
    r.total({"Total", ctx.money(debits), ctx.money(credits)});
    if (debits != credits)
        r.note("Off by " + ctx.money(debits - credits) + ": a check may have been closed with a balance.");
    return r;
}

Report lossWatchReport(const std::vector<const Check *> &checks, const std::vector<DrawerSession> &drawers,
                       const ReportContext &ctx)
{
    Report r;
    r.id = "losswatch";
    r.title = "Loss Watch";
    r.subtitle = ctx.period;
    r.columns = {"Employee", "Sales", "Voids", "Comps", "Taken back", "Reopened", "No sales"};

    // The kinds: what counts, and its name in a sentence.
    struct Kind { std::vector<std::string> kinds; const char *name; bool perDay; };
    const Kind kinds[] = {
        {{"void"}, "voids of items already sent", false},
        {{"discount"}, "discounts and comps", false},
        {{"unpay", "undiscount"}, "payments and discounts taken back", false},
        {{"reopen"}, "reopened checks", false},
        {{"noSale"}, "drawer openings with no sale", true},
    };
    constexpr int K = 5;
    struct Did { std::int64_t at; std::string check, what, reason; Money amount; };
    struct Person {
        Money sales;
        std::set<int> days;
        std::int64_t times[K] = {};
        std::vector<Did> did[K];
    };
    std::map<std::string, Person> people;
    for (const Check *c : checks) {
        if (c->training)
            continue;
        const std::string label = c->label.empty() ? "#" + std::to_string(c->id) : c->label;
        if (!c->serverName.empty() && c->status == CheckStatus::Closed) {
            Person &p = people[c->serverName];
            p.sales += c->totals(ctx.settings.tax).subtotal;
            if (ctx.dayOf)
                p.days.insert(ctx.dayOf(c->closedAt ? c->closedAt : c->openedAt));
        }
        for (const CheckEvent &e : c->events) {
            if (e.who.empty())
                continue;
            for (int k = 0; k < K - 1; ++k)
                if (std::ranges::find(kinds[k].kinds, e.kind) != kinds[k].kinds.end()) {
                    Person &p = people[e.who];
                    ++p.times[k];
                    p.did[k].push_back({e.at, label, e.what, e.reason, e.amount});
                    if (ctx.dayOf)
                        p.days.insert(ctx.dayOf(e.at));
                }
        }
    }
    for (const DrawerSession &d : drawers)
        for (const CashMovement &m : d.movements)
            if (m.kind == CashMovement::Kind::NoSale && !m.by.empty()) {
                Person &p = people[m.by];
                ++p.times[K - 1];
                p.did[K - 1].push_back({m.at, d.name, "Drawer opened with no sale", {}, {}});
                if (ctx.dayOf)
                    p.days.insert(ctx.dayOf(m.at));
            }
    if (people.empty()) {
        r.note("Nothing to compare yet.");
        return r;
    }

    // The store's rates: per $1,000 sold (per day worked for no sales).
    Money allSales;
    std::int64_t allDays = 0, all[K] = {};
    for (const auto &[who, p] : people) {
        allSales += p.sales;
        allDays += std::max<std::int64_t>(1, std::int64_t(p.days.size()));
        for (int k = 0; k < K; ++k)
            all[k] += p.times[k];
    }
    const auto rate = [&](std::int64_t times, Money sales, std::int64_t days, bool perDay) {
        if (perDay)
            return double(times) / double(std::max<std::int64_t>(1, days));
        return sales.cents() > 0 ? double(times) * 100'000.0 / double(sales.cents()) : (times > 0 ? 1e9 : 0.0);
    };
    double storeRate[K];
    for (int k = 0; k < K; ++k)
        storeRate[k] = rate(all[k], allSales, allDays, kinds[k].perDay);
    const auto rateText = [](double v, bool perDay) {
        char b[48];
        std::snprintf(b, sizeof b, perDay ? "%.1f a day" : "%.1f per $1,000 sold", v);
        return std::string(b);
    };

    struct Flag { std::string who; int k; double theirs; };
    std::vector<Flag> flags;
    std::vector<std::pair<std::string, const Person *>> sorted;
    for (const auto &[who, p] : people)
        sorted.emplace_back(who, &p);
    std::ranges::stable_sort(sorted, [](const auto &a, const auto &b) { return a.second->sales > b.second->sales; });
    for (const auto &[who, p] : sorted) {
        std::vector<std::string> row{who, ctx.money(p->sales)};
        for (int k = 0; k < K; ++k) {
            const double theirs = rate(p->times[k], p->sales, std::max<std::int64_t>(1, std::int64_t(p->days.size())),
                                       kinds[k].perDay);
            // Against the store's rate (everyone's, theirs included).
            const bool flagged = p->times[k] >= 3 && people.size() > 1 && storeRate[k] > 0
                                 && theirs >= 2.5 * storeRate[k];
            if (flagged)
                flags.push_back({who, k, theirs});
            row.push_back(std::to_string(p->times[k]) + (flagged ? " ⚠" : ""));
        }
        r.line(row);
    }
    std::vector<std::string> totals{"All", ctx.money(allSales)};
    for (int k = 0; k < K; ++k)
        totals.push_back(std::to_string(all[k]));
    r.total(totals);

    if (flags.empty()) {
        r.note("Nobody stands out: everyone is close to the store's usual.");
    } else {
        r.note("⚠ Worth a look: 2.5 times the store's usual or more. Often there's a good reason; here's what they did.");
        for (const Flag &f : flags) {
            const Person &p = people.at(f.who);
            r.section(f.who + ": " + kinds[f.k].name + ", " + rateText(f.theirs, kinds[f.k].perDay) + " (the store: "
                      + rateText(storeRate[f.k], kinds[f.k].perDay) + ")");
            std::vector<Did> list = p.did[f.k];
            std::ranges::sort(list, {}, &Did::at);
            for (const Did &d : list) {
                const std::string when = (ctx.date ? ctx.date(d.at) + ", " : std::string()) + ctx.clock(d.at);
                r.note(when + " · " + d.check + " · " + d.what + (d.amount.cents() ? " · " + ctx.money(d.amount) : "")
                       + (d.reason.empty() ? "" : " · " + d.reason));
            }
        }
    }
    r.note("Voids, comps, taken back and reopened: per $1,000 each person sold. No sales: per day they worked.");
    return r;
}

// --- Buydowns (core/buydown.hh) ----------------------------------------------------------------------------

namespace {

// "2026-10-01 00:00" -> "10/01/2026 12:00AM" (as ILSA printed it); empty: "(none)".
std::string buydownWhen(const std::string &w)
{
    if (!buydown::validWhen(w))
        return w.empty() ? std::string("(none)") : w;
    const int h = std::stoi(w.substr(11, 2));
    char buf[40];
    std::snprintf(buf, sizeof buf, "%s/%s/%s %02d:%s%s", w.substr(5, 2).c_str(), w.substr(8, 2).c_str(),
                  w.substr(0, 4).c_str(), h % 12 == 0 ? 12 : h % 12, w.substr(14, 2).c_str(), h < 12 ? "AM" : "PM");
    return buf;
}

// 0.1 -> "0.1", 0.05 -> "0.05"; a carton (0 or 1): "1", as ILSA printed it.
std::string partText(double p)
{
    if (p <= 0.0 || p >= 1.0)
        return "1";
    char buf[24];
    std::snprintf(buf, sizeof buf, "%.4f", p);
    std::string t = buf;
    while (!t.empty() && t.back() == '0')
        t.pop_back();
    return t;
}

std::string cartonsText(double c)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", c);
    return buf;
}

void storeHeading(Report &r, const ReportContext &ctx)
{
    const PosSettings &s = ctx.settings;
    std::vector<std::string> address = textLines(s.storeAddress);
    if (address.empty() && s.storePhone.empty())
        address = textLines(s.receiptHeader);
    r.line({"Store: " + s.storeName});
    for (std::size_t i = 0; i < address.size(); ++i)
        r.line({(i == 0 ? "Address: " : "         ") + address[i]});
    if (!s.storePhone.empty())
        r.line({"Phone: " + s.storePhone});
    r.line({"Rpt Printed: " + printedStamp(ctx.now)});
}

} // namespace

Report buydownDefinitionReport(const std::vector<const Buydown *> &defs, const std::vector<MenuItem> &menu,
                               const ReportContext &ctx)
{
    Report r;
    r.id = "buydown_definitions";
    r.title = "Buydown Definition Report";
    r.subtitle = defs.size() == 1 ? defs.front()->name : std::to_string(defs.size()) + " buydowns";
    r.columns = {"UPC Number", "Description", "Part/Ctn", "Price", "Buydown Amount", "Sale Price"};
    storeHeading(r, ctx);
    std::map<std::string, const MenuItem *> byId;
    for (const MenuItem &m : menu)
        byId[m.id] = &m;
    for (const Buydown *b : defs) {
        r.section((b->isPromo() ? "PROMO: " : "BUYDOWN: ") + b->name + "   Amount: " + ctx.money(b->amount) + "   ID: "
                  + std::to_string(b->number));
        r.line({"Style: " + std::string(buydown::styleName(b->style)) + "   Qty: " + std::to_string(b->qty)
                + (b->capped() ? "   (" + std::to_string(b->used) + " of " + std::to_string(b->qty) + " used)" : std::string())});
        r.line({"Start Date: " + buydownWhen(b->start) + "   End Date: " + buydownWhen(b->end)});
        r.line({"Receipt: " + b->receiptText + "   Manufacturer: " + b->manufacturer});
        r.line({"Rpt Code: " + b->rptCode + "   Sale Acct: " + b->account});
        const bool before = buydown::taxBeforeFor(*b, ctx.settings.buydownTaxBefore);
        r.line({std::string("Taxes: ") + (before ? "Apply Taxes BEFORE Discount" : "Apply Taxes AFTER Discount")
                + "   Subunits: " + (b->usePartCtn ? "Use \"Part of Carton\" Field" : "Apply Full Discount Amount")});
        for (const BuydownItem &i : b->items) {
            const auto it = byId.find(i.itemId);
            const MenuItem *m = it == byId.end() ? nullptr : it->second;
            const Money off = buydown::amountFor(*b, i);
            if (!m) {
                r.line({i.upc, i.name + " (not in this store)", partText(i.partCtn), "", ctx.money(off), ""});
                continue;
            }
            r.line({i.upc, m->name, partText(i.partCtn), ctx.money(m->price), ctx.money(off), ctx.money(m->price - off)});
        }
        if (b->items.empty())
            r.note("No items in it yet.");
    }
    if (defs.empty())
        r.note("No buydowns chosen.");
    return r;
}

// --- System discounts (core/system_discount.hh) ----------------------------------------------------------

Report systemDiscountDefinitionReport(const std::vector<const SystemDiscount *> &defs, const std::vector<MenuItem> &menu,
                                      const ReportContext &ctx)
{
    Report r;
    r.id = "system_discount_definitions";
    r.title = "System Discount Definition Report";
    r.subtitle = defs.size() == 1 ? defs.front()->name : std::to_string(defs.size()) + " system discounts";
    r.columns = {"UPC Number", "Description", "Price"};
    storeHeading(r, ctx);
    std::map<std::string, const MenuItem *> byId;
    for (const MenuItem &m : menu)
        byId[m.id] = &m;
    for (const SystemDiscount *d : defs) {
        r.section("DISCOUNT: " + d->name + "   ID: " + std::to_string(d->number)
                  + (d->ilsaId.empty() ? std::string() : "   (ILSA " + d->ilsaId + ")"));
        r.line({std::string("Discount Type: ") + (sysdisc::isMixMatch(*d) ? "Mix-Match" : d->percent ? "% Off of Each Item" : "$ Off of Each Item") + "   Counts: "
                + (d->sameItemOnly ? "Same item only" : "Any mix of these items")});
        r.line({"Start Date: " + buydownWhen(d->start) + "   End Date: " + buydownWhen(d->end)});
        r.line({std::string("Taxes: ") + (d->taxBefore ? "Apply Taxes BEFORE Discount" : "Apply Taxes AFTER Discount")});
        if (sysdisc::isMixMatch(*d)) {
            char pct[24];
            std::snprintf(pct, sizeof pct, "%.2f%%", double(d->mixPercentBp) / 100.0);
            const std::string change = d->mixHow == "percent" ? std::string(pct) + " off"
                                       : d->mixHow == "price" ? "price " + ctx.money(d->mixAmount)
                                                              : ctx.money(d->mixAmount) + " off";
            r.line({"Mix-Match: starting with the sale of item # " + std::to_string(d->mixStart) + ", "
                    + std::to_string(d->mixCount) + " item(s) at " + change + "   Receipt: " + d->mixText});
        }
        for (std::size_t i = 0; i < d->levels.size(); ++i) {
            const SystemDiscountLevel &l = d->levels[i];
            if (l.qty <= 0)
                continue;
            char pct[24];
            std::snprintf(pct, sizeof pct, "%.2f%%", double(l.percentBp) / 100.0);
            r.line({"Level " + std::to_string(i + 1) + ": Qty " + std::to_string(l.qty) + (l.orMore ? " Or More" : "") + "   "
                    + (d->percent ? std::string(pct) : ctx.money(l.amount)) + " off each   Receipt: " + l.receiptText});
        }
        for (const SystemDiscountItem &i : d->items) {
            const auto it = byId.find(i.itemId);
            const MenuItem *m = it == byId.end() ? nullptr : it->second;
            if (!m)
                r.line({i.upc, i.name + " (not in this store)", ""});
            else
                r.line({i.upc, m->name, ctx.money(m->price)});
        }
        r.line({"Num Items: " + std::to_string(d->items.size())});
    }
    if (defs.empty())
        r.note("No system discounts chosen.");
    return r;
}

Report buydownsReport(const std::vector<Check> &closed, const std::vector<Buydown> &defs, const std::vector<MenuItem> &menu,
                      const ReportContext &ctx, const std::string &only)
{
    Report r;
    r.id = "buydowns";
    r.title = "Buydowns";
    r.subtitle = ctx.period;
    r.columns = {"", "Units", "Packs", "Cartons", "Carton equiv.", "Amount"};
    const std::map<std::string, buydown::Sold> sold = buydown::sold(closed, defs, menu);
    // Any case: sonoma finds SONOMA 2026Q4 (by its name, ID number or id).
    const auto lower = [](std::string t) {
        for (char &c : t)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        return t;
    };
    const std::string want = lower(only);
    const auto chosen = [&](const Buydown &b) {
        return want.empty() || lower(b.id) == want || std::to_string(b.number) == want || lower(b.name).find(want) != std::string::npos;
    };
    Money all;
    std::int64_t units = 0;
    double cartons = 0.0;
    std::map<std::string, std::pair<Money, double>> byMaker;
    int shown = 0;
    // Buydowns (the maker lowers the store's cost) first, then promotional sales (the store lowers its price).
    std::vector<const Buydown *> order;
    for (const Buydown &b : defs)
        if (!b.isPromo())
            order.push_back(&b);
    for (const Buydown &b : defs)
        if (b.isPromo())
            order.push_back(&b);
    Money typeTotal;
    double typeCartons = 0.0;
    int typeShown = 0;
    bool promos = false;
    const auto typeLine = [&] {
        if (typeShown > 1)
            r.total({promos ? "All promotional sales" : "All buydowns (manufacturer)", "", "", "", cartonsText(typeCartons),
                     ctx.money(typeTotal)});
        typeTotal = Money();
        typeCartons = 0.0;
        typeShown = 0;
    };
    for (const Buydown *bp : order) {
        const Buydown &b = *bp;
        if (!chosen(b))
            continue;
        if (b.isPromo() && !promos) {
            typeLine();
            promos = true;
        }
        const auto it = sold.find(b.id);
        if (it == sold.end() && want.empty())
            continue;   // the overview: only those that gave something
        ++shown;
        r.section((b.isPromo() ? "PROMO: " : "BUYDOWN: ") + b.name + "  (ID " + std::to_string(b.number) + ")");
        r.line({"Dates: " + buydownWhen(b.start) + " to " + buydownWhen(b.end)});
        r.line({"Manufacturer: " + (b.manufacturer.empty() ? std::string("(none)") : b.manufacturer) + "   Rpt Code: " + b.rptCode
                + "   Acct #: " + b.account});
        r.line({"Amount per carton: " + ctx.money(b.amount)});
        if (it == sold.end()) {
            r.note("Nothing sold with this buydown in these dates.");
            continue;
        }
        const buydown::Sold &s = it->second;
        for (const buydown::SoldLine &l : s.lines) {
            const bool pack = l.partCtn > 0.0;
            r.line({l.upc + "  " + l.name, count(l.units), pack ? count(l.units) : "", pack ? "" : count(l.units),
                    cartonsText(pack ? double(l.units) * l.partCtn : double(l.units)), ctx.money(l.amount)});
        }
        r.total({"Total " + b.name, count(s.units), count(s.packs), count(s.cartons), cartonsText(s.cartonEquivalents),
                 ctx.money(s.amount)});
        all += s.amount;
        units += s.units;
        cartons += s.cartonEquivalents;
        typeTotal += s.amount;
        typeCartons += s.cartonEquivalents;
        ++typeShown;
        auto &mk = byMaker[b.manufacturer.empty() ? std::string("(no manufacturer)") : b.manufacturer];
        mk.first += s.amount;
        mk.second += s.cartonEquivalents;
    }
    typeLine();
    if (shown == 0) {
        r.note(want.empty() ? "No buydowns given in these dates." : "No buydown by that name.");
        return r;
    }
    if (byMaker.size() > 1 || want.empty()) {
        r.section("By manufacturer");
        for (const auto &[maker, v] : byMaker)
            r.line({maker, "", "", "", cartonsText(v.second), ctx.money(v.first)});
    }
    r.total({want.empty() ? "All buydowns and promotions" : "Summary", count(units), "", "", cartonsText(cartons), ctx.money(all)});
    r.note("Sold at the register with the buydown line. Check it against what your distributor reports.");
    return r;
}

} // namespace vt::core
