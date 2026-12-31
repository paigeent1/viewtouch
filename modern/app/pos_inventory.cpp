// PosService: inventory - what each line uses up (recipes), stock taken
// when orders go to the kitchen and given back on a void, items sold out by
// themselves when their stock runs short, low-stock alerts, food cost.

#include "app/pos_json.hh"
#include "app/i18n.hh"
#include "app/pos_service.hh"
#include "core/kit.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

#include <QRegularExpression>
#include <QSet>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QDateTime>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

namespace {

// How much of a modifier's recipe a qualifier means: none of it for "No",
// twice for "Extra"/"Double", half for "Lite".
double qualifierFactor(Qualifier q)
{
    switch (q) {
    case Qualifier::No: return 0;
    case Qualifier::Extra:
    case Qualifier::Double: return 2;
    case Qualifier::Lite: return 0.5;
    default: return 1;
    }
}

QString amountText(double v)
{
    return QString::number(std::round(v * 100) / 100, 'g', 8);
}

} // namespace

Ingredient *PosShared::ingredient(const std::string &id)
{
    auto it = std::ranges::find_if(ingredients, [&](const Ingredient &i) { return i.id == id; });
    return it == ingredients.end() ? nullptr : &*it;
}

std::map<std::string, double> PosService::stockUse(const OrderLine &l) const
{
    std::map<std::string, double> use;
    if (l.isComment() || l.isGiftCard())
        return use;
    const auto add = [&](const MenuItem *m, double times) {
        if (!m)
            return;
        for (const RecipeLine &r : m->recipe)
            use[r.ingredientId] += r.quantity * times;
    };
    // By weight: the recipe is per unit (a pound of brisket), times the weight.
    const double qty = l.counted() * (l.weight > 0 ? l.weight / 1000.0 : 1.0);
    add(findItem(qs(l.itemId)), qty * (l.qualifier == Qualifier::No ? 0 : 1));
    for (const Modifier &m : l.modifiers) {
        if (!m.itemId.empty())
            add(findItem(qs(m.itemId)), qty * qualifierFactor(m.qualifier));
    }
    return use;
}

void PosService::takeStock(const std::vector<OrderLine> &lines, int sign)
{
    retailStockSold(lines, sign);   // retail items with an on hand kept (pos_transfers.cpp)
    std::map<std::string, double> total;
    for (const OrderLine &l : lines) {
        if (l.voided && sign > 0)
            continue;
        for (const auto &[id, q] : stockUse(l))
            total[id] += q;
    }
    if (total.empty())
        return;
    // Draft pours: out of the keg on their beer's line (pos_bar.cpp).
    for (const auto &[id, q] : total)
        if (id.starts_with("__draft__:") && q != 0)
            pourDraft(id.substr(10), q * sign);
    QStringList nowLow;
    for (int i = 0; i < int(s_->ingredients.size()); ++i) {
        Ingredient &g = s_->ingredients[i];
        const auto it = total.find(g.id);
        if (it == total.end() || it->second == 0)
            continue;
        const bool wasLow = g.low();
        g.onHand -= it->second * sign;
        g.sold += it->second * sign;
        if (!wasLow && g.low())
            nowLow << tr("%1 (%2 %3 left)").arg(qs(g.name), amountText(g.onHand), qs(g.unit));
        if (s_->sink)
            s_->sink->saveIngredient(g, i);
    }
    if (!nowLow.isEmpty())
        emit notice(tr("Running low: %1").arg(nowLow.join(u", "_s)));
    refreshSoldOut();
    emit s_->dayChanged();   // "5 left" on the buttons
}

QVariantMap PosService::stockLeftNow() const
{
    QVariantMap out;
    for (const MenuItem &m : s_->menu) {
        if (m.recipe.empty() || !m.available)
            continue;
        bool low = false;
        double left = -1;
        for (const RecipeLine &r : m.recipe) {
            const Ingredient *g = s_->ingredient(r.ingredientId);
            if (!g || r.quantity <= 0 || g->bar())   // the bar's bottles: counted, never "5 left"
                continue;
            low = low || g->low();
            const double n = std::floor((g->onHand + 1e-9) / r.quantity);
            left = left < 0 ? n : std::min(left, n);
        }
        if (low && left > 0) {
            out.insert(qs(m.id), int(left));
            out.insert(qs(m.name).toLower(), int(left));
        }
    }
    return out;
}

void PosService::refreshSoldOut()
{
    QStringList out, back;
    // The ingredients by id, once (each item's recipe looked each one up in the whole list; a price book's
    // items carry tags like __cost__ that are no ingredient, and were looked for too).
    std::unordered_map<std::string_view, const Ingredient *> byId;
    byId.reserve(s_->ingredients.size());
    for (const Ingredient &g : s_->ingredients)
        byId.emplace(g.id, &g);   // (the first of an id, as ingredient() finds it)
    for (int i = 0; i < int(s_->menu.size()); ++i) {
        MenuItem &m = s_->menu[i];
        if (m.recipe.empty())
            continue;
        bool shortOf = false;
        for (const RecipeLine &r : m.recipe) {
            const auto found = byId.find(r.ingredientId);
            const Ingredient *g = found == byId.end() ? nullptr : found->second;
            // The bar's bottles and kegs never sell a drink out by themselves (the count is a guess until
            // the shelf count; the bartender 86's it).
            if (g && !g->bar() && r.quantity > 0 && g->onHand + 1e-9 < r.quantity)
                shortOf = true;
        }
        if (shortOf && m.available) {
            m.available = false;
            m.autoSoldOut = true;
            out << qs(m.name);
        } else if (!shortOf && m.autoSoldOut) {
            m.available = true;
            m.autoSoldOut = false;
            back << qs(m.name);
        } else {
            continue;
        }
        if (s_->sink)
            s_->sink->saveMenuItem(m, i);
    }
    if (out.isEmpty() && back.isEmpty())
        return;
    if (!out.isEmpty())
        emit notice(tr("Out of stock, now sold out: %1").arg(out.join(u", "_s)));
    if (!back.isEmpty())
        emit notice(tr("Back in stock: %1").arg(back.join(u", "_s)));
    ++s_->adminRevision;
    emit s_->adminChanged();
}

Money PosService::recipeCost(const MenuItem &m) const
{
    double cents = 0;
    for (const auto &r : m.recipe)
        if (const Ingredient *g = const_cast<PosShared *>(s_)->ingredient(r.ingredientId))
            cents += r.quantity * double(g->cost.cents());
    return Money::fromCents(std::llround(cents));
}

QVariantList PosService::overFoodCost() const
{
    const int target = std::clamp(s_->settings.targetFoodCostPercent, 5, 90);
    struct Over { const MenuItem *m; Money cost; double percent; };
    std::vector<Over> over;
    for (const MenuItem &m : s_->menu) {
        if (m.isModifier || m.recipe.empty() || m.price.cents() <= 0)
            continue;
        const Money cost = recipeCost(m);
        const double percent = 100.0 * double(cost.cents()) / double(m.price.cents());
        if (percent > target)
            over.push_back({&m, cost, percent});
    }
    std::ranges::sort(over, [](const Over &a, const Over &b) { return a.percent > b.percent; });
    QVariantList out;
    for (const Over &o : over) {
        // The price that brings it back to the target, up to the next quarter.
        const std::int64_t at = std::llround(std::ceil(double(o.cost.cents()) * 100.0 / target / 25.0) * 25.0);
        out << QVariantMap{{u"name"_s, qs(o.m->name)}, {u"price"_s, format(o.m->price)}, {u"cost"_s, format(o.cost)},
                           {u"percent"_s, int(std::lround(o.percent))}, {u"suggested"_s, format(Money::fromCents(at))}};
    }
    return out;
}

std::optional<Money> PosService::itemCostNow(const MenuItem &m) const
{
    // The Menu Builder's cost (retail: cigars, merchandise; ILSA's cost) first.
    for (const RecipeLine &rl : m.recipe)
        if (rl.ingredientId == "__cost__" && rl.quantity > 0.0)
            return Money::fromCents(std::llround(rl.quantity * 100.0));
    // Else its recipe, at today's ingredient costs (only real ingredients count).
    bool any = false;
    double cents = 0;
    for (const RecipeLine &rl : m.recipe) {
        if (rl.ingredientId.starts_with("__"))
            continue;
        if (const Ingredient *g = const_cast<PosShared *>(s_)->ingredient(rl.ingredientId)) {
            any = true;
            cents += rl.quantity * double(g->cost.cents());
        }
    }
    if (!any)
        return std::nullopt;
    return Money::fromCents(std::llround(cents));
}

void PosService::stampModifier(Modifier &m) const
{
    m.costKnown = false;
    m.unitCost = Money();
    const MenuItem *item = m.itemId.empty() ? nullptr : findItem(qs(m.itemId));
    if (!item)
        return;
    if (const std::optional<Money> cost = itemCostNow(*item)) {
        m.costKnown = true;
        m.unitCost = Money::fromCents(std::llround(double(cost->cents()) * qualifierFactor(m.qualifier)));
    }
}

std::pair<std::string, std::string> PosService::ringer() const
{
    // The employee logged in on this terminal; the self-order kiosk has nobody.
    const Employee *u = user();
    if (selfOrder_ || (u && u->role == "kiosk"))
        return {std::string(), std::string("Kiosk")};
    return {u ? u->id : std::string(), u ? u->name : std::string()};
}

void PosService::stampPayment(Payment &p) const
{
    std::tie(p.takenById, p.takenByName) = ringer();
    p.at = now();
    p.takenOn = terminalHere();
}

void PosService::stampNewLine(OrderLine &l) const
{
    // Who rang it, and when.
    std::tie(l.addedById, l.addedByName) = ringer();
    l.addedAt = now();
    l.addedOn = terminalHere();   // and on which terminal
    // A cigarette carton (owner 2026-11-30: the receipt's and register's Cartons count, as ILSA's): CTN or
    // CARTON as a word of its name ("SHIELD BLUE BX CTN", "DUMAURIER LT REG CTN", "...CTN5").
    {
        static const QRegularExpression ctn(u"\\b(CTN\\d*|CARTON)\\b"_s, QRegularExpression::CaseInsensitiveOption);
        l.carton = !l.isComment() && ctn.match(qs(l.name)).hasMatch();
    }
    // Cigarettes are never discounted (owner 2026-11-30: a 10% off the check took 10% off a carton too; ILSA
    // left it out): a carton, an item in a cigarette category or a category marked No discounts, whatever
    // the item's own setting.
    if (!l.isComment() && !l.isGiftCard() && !l.noDiscount) {
        bool cig = l.carton;
        if (const MenuItem *item = cig ? nullptr : findItem(qs(l.itemId)))
            for (const MenuCategory &cat : s_->categories())
                if (cat.id == item->family)
                    cig = cat.noDiscount || qs(cat.name).contains(u"cigarette"_s, Qt::CaseInsensitive);
        if (cig)
            l.noDiscount = true;
    }
    // Its cost now, frozen: later cost changes never alter this sale.
    l.costKnown = false;
    l.unitCost = Money();
    if (!l.isComment() && !l.isGiftCard() && !l.isFee()) {
        if (const MenuItem *item = findItem(qs(l.itemId))) {
            if (const std::optional<Money> cost = itemCostNow(*item)) {
                l.costKnown = true;
                l.unitCost = l.qualifier == Qualifier::No ? Money() : *cost;
            }
        }
    }
    // Its department now, frozen too: realigning the price book never moves a past sale.
    l.deptId.clear();
    l.deptName.clear();
    if (!l.isComment() && !l.isGiftCard() && !l.isFee())
        if (const MenuItem *item = findItem(qs(l.itemId)); item && !item->family.empty()) {
            l.deptId = item->family;
            for (const MenuCategory &cat : s_->categories())
                if (cat.id == item->family)
                    l.deptName = cat.name;
        }
    for (Modifier &m : l.modifiers)
        stampModifier(m);
    // A manufacturer buydown / promotion running now: its line goes under the item (pos_buydowns.cpp).
    buydownOnNewLine(l);
    // A sampler kit: what's in it now, kept on the sale (and printed under it when the kit says so).
    l.kitContents.clear();
    l.kitPrint = false;
    if (const MenuItem *item = l.isComment() ? nullptr : findItem(qs(l.itemId)); item && kit::isKit(*item)) {
        for (const kit::Part &p : kit::partsOf(*item)) {
            const MenuItem *part = findItem(qs(p.upc));
            l.kitContents.push_back(kit::partText(p.qty, part ? part->name : p.upc));
        }
        l.kitPrint = kit::printsContents(*item);
    }
}

Money PosService::lineCost(const OrderLine &l, int *source) const
{
    if (source)
        *source = 0;
    if (l.isComment() || l.isGiftCard() || l.isFee())
        return Money();
    // Cost at the time of sale (the owner's rule: reports build from what it cost when it was sold).
    if (const std::optional<Money> atSale = l.costAtSale()) {
        if (source)
            *source = 2;
        return *atSale;
    }
    // A line rung before costs were kept: its item's (and modifiers') cost today.
    bool any = false;
    double cents = 0;
    const double qty = l.counted() * (l.weight > 0 ? l.weight / 1000.0 : 1.0);
    if (const MenuItem *m = findItem(qs(l.itemId))) {
        if (const std::optional<Money> c = itemCostNow(*m)) {
            any = true;
            cents += double(c->cents()) * qty * (l.qualifier == Qualifier::No ? 0 : 1);
        }
    }
    for (const Modifier &mo : l.modifiers) {
        const MenuItem *m = mo.itemId.empty() ? nullptr : findItem(qs(mo.itemId));
        if (!m)
            continue;
        if (const std::optional<Money> c = itemCostNow(*m)) {
            any = true;
            cents += double(c->cents()) * qty * qualifierFactor(mo.qualifier);
        }
    }
    if (!any)
        return Money();
    if (source)
        *source = 1;
    return Money::fromCents(std::llround(cents));
}

Report PosService::foodCostReport(const std::vector<Check> &closed, const ReportContext &ctx) const
{
    Report r;
    r.id = "foodcost";
    r.title = "Food Cost";
    r.subtitle = ctx.period;
    r.columns = {"Item", "Sold", "Sales", "Cost", "Cost %"};

    struct Row { std::string name; int sold = 0; Money sales, cost; bool today = false; };
    std::map<std::string, Row> rows;
    // Cost at the time of sale (frozen on each line when it was rung); lines rung before that was
    // kept: the item's cost today (marked); no cost at all: "-".
    int todays = 0, noCost = 0;
    const auto costOf = [&](const OrderLine &l, Row &row) {
        int source = 0;
        const Money cost = lineCost(l, &source);
        if (source == 1) {
            ++todays;
            row.today = true;
        } else if (source == 0) {
            ++noCost;
        }
        return cost;
    };
    for (const Check &c : closed) {
        if (c.training)
            continue;
        for (const OrderLine &l : c.lines) {
            if (l.voided || l.isComment() || l.isGiftCard() || l.isFee())
                continue;
            Row &row = rows[l.itemId];
            row.name = l.name;
            row.sold += l.counted();
            row.sales += c.lineSales(l, s_->settings.tax);   // GP: sales without tax
            row.cost += costOf(l, row);
        }
    }
    const auto percent = [](Money part, Money whole) {
        return whole.cents() > 0 ? QString::number(100.0 * double(part.cents()) / double(whole.cents()), 'f', 1).toStdString() + "%"
                                 : std::string("-");
    };
    std::vector<const Row *> sorted;
    for (const auto &[id, row] : rows)
        sorted.push_back(&row);
    std::ranges::sort(sorted, [](const Row *a, const Row *b) { return a->sales > b->sales; });
    Money sales, cost;
    if (sorted.empty())
        r.note("Nothing sold.");
    else
        r.section("Sold");
    for (const Row *row : sorted) {
        r.line({row->name + (row->today ? " +" : ""), std::to_string(row->sold), ctx.money(row->sales),
                row->cost.cents() ? ctx.money(row->cost) : "-", row->cost.cents() ? percent(row->cost, row->sales) : "-"});
        sales += row->sales;
        cost += row->cost;
    }
    if (!sorted.empty()) {
        r.total({"All", "", ctx.money(sales), ctx.money(cost), percent(cost, sales)});
        r.note("Cost: what each item cost when it was sold (kept on the sale line).");
        if (todays > 0)
            r.note(std::to_string(todays) + " line(s) sold before costs were kept on the sale (marked +): their item's cost today.");
        if (noCost > 0)
            r.note(std::to_string(noCost) + " line(s) with no cost (no cost or recipe on the item): not counted in Cost.");
    }

    if (const QVariantList over = overFoodCost(); !over.isEmpty()) {
        r.section("Prices to look at");
        r.note(ss(tr("Costing more than %1% of the price to make, at today's costs. Third column: the price now, and one "
                     "that brings it back to %1%.").arg(s_->settings.targetFoodCostPercent)));
        for (const QVariant &v : over) {
            const QVariantMap o = v.toMap();
            r.line({ss(o[u"name"_s].toString()), "", ss(o[u"price"_s].toString() + u" → "_s + o[u"suggested"_s].toString()),
                    ss(o[u"cost"_s].toString()), std::to_string(o[u"percent"_s].toInt()) + "%"});
        }
    }

    r.section("Stock");
    bool any = false;
    for (const Ingredient &g : s_->ingredients) {
        any = true;
        r.line({g.name + (g.onHand <= 0 ? "  (out)" : g.low() ? "  (low)" : ""), "",
                amountText(g.onHand).toStdString() + " " + g.unit, "", ""});
    }
    if (!any)
        r.note("No ingredients yet (Manager -> Inventory).");
    return r;
}

// Menu engineering: in each category, every item rated by how well it sells
// (its share of the category's count against 70% of an even share) and how
// much each one earns (price less food cost, against the category's
// average). Stars sell and earn; the rest say what to try.
Report PosService::menuEngineeringReport(const std::vector<Check> &closed, const ReportContext &ctx) const
{
    Report r;
    r.id = "engineering";
    r.title = "Menu Mix";
    r.subtitle = ctx.period;
    r.columns = {"Item", "Sold", "Of category", "Earns each", "Earned", "Rating"};

    struct Row { std::string name; std::int64_t sold = 0; Money sales, cost; bool costed = false; };
    std::map<std::string, std::map<std::string, Row>> families;   // family -> item id -> row
    // Everything on the menu, sold or not (a slow item is one not sold).
    for (const MenuItem &m : s_->menu) {
        if (m.isModifier || m.family.empty() || m.id.starts_with("giftcard"))
            continue;
        Row &row = families[m.family][m.id];
        row.name = m.name;
        row.costed = itemCostNow(m).has_value();
    }
    for (const Check &c : closed) {
        if (c.training)
            continue;
        for (const OrderLine &l : c.lines) {
            if (l.voided || l.isComment() || l.isGiftCard() || l.isFee())
                continue;
            const MenuItem *m = findItem(qs(l.itemId));
            if (!m || m->isModifier)
                continue;
            Row &row = families[m->family.empty() ? std::string("other") : m->family][l.itemId];
            if (row.name.empty())
                row.name = l.name;
            int source = 0;   // cost at the time of sale; old lines: today's
            row.cost += lineCost(l, &source);
            row.costed = row.costed || source != 0;
            row.sold += l.counted();
            row.sales += c.lineSales(l, s_->settings.tax);   // GP: sales without tax
        }
    }
    std::map<std::string, std::string> names;
    for (const MenuCategory &c : s_->categories())
        names[c.id] = c.name;

    const auto percent = [](double v) { return QString::number(v, 'f', 1).toStdString() + "%"; };
    bool anySold = false;
    bool uncosted = false;
    for (const auto &[family, items] : families) {
        std::int64_t sold = 0;
        Money earned;
        for (const auto &[id, row] : items) {
            sold += row.sold;
            earned += row.sales - row.cost;
        }
        if (sold == 0)
            continue;   // nothing sold in it: nothing to compare
        anySold = true;
        const double popular = 0.7 / double(items.size());       // the share that counts as selling well
        const double average = double(earned.cents()) / double(sold);   // earned per item sold, in cents
        std::vector<std::pair<std::string, const Row *>> sorted;
        for (const auto &[id, row] : items)
            sorted.emplace_back(id, &row);
        std::ranges::sort(sorted, [](const auto &a, const auto &b) {
            return (a.second->sales - a.second->cost) > (b.second->sales - b.second->cost);
        });
        const auto it = names.find(family);
        std::string title = it != names.end() ? it->second : family;
        if (!title.empty())
            title[0] = char(std::toupper(static_cast<unsigned char>(title[0])));
        r.section(title);
        for (const auto &[id, row] : sorted) {
            const double mix = double(row->sold) / double(sold);
            // Each one: what it sold for, else what it sells for now.
            Money each;
            if (row->sold > 0) {
                each = Money::fromCents((row->sales - row->cost).cents() / row->sold);
            } else if (const MenuItem *m = findItem(qs(id))) {
                OrderLine one;
                one.itemId = m->id;
                one.quantity = 1;
                each = m->price - lineCost(one);
            }
            const bool sells = mix >= popular;
            const bool earns = double(each.cents()) >= average;
            const std::string rating = sells && earns ? "Star" : sells ? "Workhorse" : earns ? "Hidden gem" : "Weak";
            if (!row->costed)
                uncosted = true;
            r.line({row->name + (row->costed ? "" : " *"), std::to_string(row->sold), percent(100.0 * mix), ctx.money(each),
                    ctx.money(row->sales - row->cost), rating});
        }
        r.total({"All", std::to_string(sold), "100.0%", ctx.money(Money::fromCents(std::llround(average))),
                 ctx.money(earned), ""});
    }
    if (!anySold)
        r.note("Nothing sold.");
    else {
        r.note("Star: sells well and earns well. Keep it as it is.");
        r.note("Workhorse: sells well, earns little. Raise the price a little, or make it for less.");
        r.note("Hidden gem: earns well, sells slowly. Show it off: a picture, the top of the page, suggest it.");
        r.note("Weak: sells slowly and earns little. Change it, or take it off the menu.");
        r.note("Sells well: at least 70% of an even share of its category. Earns well: at least the category's "
               "average, after food cost.");
        if (uncosted)
            r.note("* No cost or recipe: its cost isn't counted (Manager -> Inventory, or the item's cost).");
        r.note("Earned: sales less what each sold item cost when it was sold (older sales: its cost today).");
    }
    return r;
}

QVariantList PosService::lowStock() const
{
    QVariantList out;
    for (const Ingredient &g : s_->ingredients) {
        if (g.low() && !(g.bar() && g.countedAt == 0))   // bar goods: once counted
            out.append(QVariantMap{{u"name"_s, qs(g.name)}, {u"onHand"_s, amountText(g.onHand)},
                                   {u"unit"_s, qs(g.unit)}, {u"out"_s, g.onHand <= 0}});
    }
    return out;
}

// --- deliveries ------------------------------------------------------------------------

bool PosService::receiveDelivery(const QVariantMap &r)
{
    if (!require(perm::Manager, tr("Receiving deliveries")))
        return false;
    Delivery d;
    const QString vendorId = r.value(u"vendor"_s).toString();
    if (!vendorId.isEmpty()) {
        const auto v = std::ranges::find_if(s_->settings.vendors, [&](const Vendor &x) { return qs(x.id) == vendorId; });
        if (v == s_->settings.vendors.end())
            return fail(tr("There is no vendor '%1'.").arg(vendorId));
        d.vendorId = v->id;
        d.vendorName = v->name;
    }
    d.invoice = ss(r.value(u"invoice"_s).toString().trimmed());
    for (const QVariant &v : r.value(u"lines"_s).toList()) {
        const QVariantMap l = v.toMap();
        const auto g = std::ranges::find_if(s_->ingredients, [&](const Ingredient &x) { return qs(x.id) == l.value(u"ingredient"_s).toString(); });
        // The bar: bottles (and cases x bottles per case) of a good kept in ounces; bottled beer and kegs by
        // the bottle or keg (and case). A good bought in more than one size: the size of the line ("size",
        // its oz; none: the main size), its bottles per case, its ounces.
        const bool found = g != s_->ingredients.end();
        const bool bottle = found && g->kind == "bottle" && g->packOz > 0;
        const double sizeAsked = l.value(u"size"_s).toDouble();
        const bool otherAsked = bottle && sizeAsked > 0 && !sameBottleSize(sizeAsked, g->packOz);
        const BottleSize *other = otherAsked ? g->otherSize(sizeAsked) : nullptr;
        if (otherAsked && !other)
            return fail(tr("%1 doesn't come in %2 (Manager → Inventory: Other sizes).")
                            .arg(qs(g->name), QString::fromStdString(bottleSizeLabel(sizeAsked))));
        const double packOz = other ? other->oz : found ? g->packOz : 0;
        const int perCase = other ? other->perCase : found ? g->perCase : 0;
        const bool byPack = l.contains(u"bottles"_s) || l.contains(u"cases"_s);
        const double packs = l.value(u"bottles"_s).toDouble() + l.value(u"cases"_s).toDouble() * perCase;
        const double qty = byPack ? (bottle ? packs * packOz : packs) : l.value(u"qty"_s).toDouble();
        if (qty == 0)
            continue;
        if (!found)
            return fail(tr("There is no ingredient '%1' (see Manager → Inventory).").arg(l.value(u"ingredient"_s).toString()));
        if (l.value(u"cases"_s).toDouble() != 0 && perCase <= 0)
            return fail(tr("%1 has no bottles per case set (Manager → Inventory).").arg(qs(g->name)));
        // Damaged or swapped goods: plus/minus lines (a minus only with its reason).
        const QString reason = l.value(u"reason"_s).toString().trimmed().toLower();
        if (!reason.isEmpty() && reason != u"damaged" && reason != u"swap")
            return fail(tr("A line's reason is Damaged or Swap."));
        if (qty < 0 && reason.isEmpty())
            return fail(tr("Amounts received can't be negative: %1.").arg(qs(g->name)));
        // The invoice's cost (typed; none typed or empty: the system cost). Never the system cost's new value.
        // By the bottle for a bottle good (of the size received: that size's system cost; none set: the main
        // size's cost per oz times its ounces).
        const Money systemEach = other ? (other->cost.cents() > 0 ? other->cost : g->costOf(other->oz))
                                       : bottle ? g->packCost : g->cost;
        const QString typed = l.value(u"cost"_s).toString().trimmed();
        const double cost = l.contains(u"cost"_s) && !typed.isEmpty() ? l.value(u"cost"_s).toDouble()
                                                                        : double(systemEach.cents()) / 100.0;
        if (cost < 0)
            return fail(tr("Costs can't be negative: %1.").arg(qs(g->name)));
        const Money each = Money::fromCents(std::llround(cost * 100));
        // Bought in more than one size: the size goes with its name ("Vodka (1.75L)").
        const std::string name = bottle && !g->sizes.empty() ? g->name + " (" + bottleSizeLabel(packOz) + ")" : g->name;
        Delivery::Line line{g->id, name, g->unit, qty, bottle ? each.scaled(1000, milli(packOz)) : each};
        line.systemCost = other ? systemEach.scaled(1000, milli(packOz)) : g->cost;
        line.systemCostKnown = true;
        if (bottle) {
            line.packs = qty / packOz;
            line.packCost = each;
            line.packSystemCost = systemEach;
            line.packOz = other ? other->oz : 0;
        }
        line.reason = ss(reason);
        d.lines.push_back(line);
    }
    if (d.lines.empty())
        return fail(tr("Type how much came of each item."));
    // Price watch: which items the invoice's prices would put over the food cost target. Only a
    // warning: the system cost stays as it is (the item editor or the price book changes it).
    QSet<QString> overBefore;
    for (const QVariant &v : overFoodCost())
        overBefore.insert(v.toMap()[u"name"_s].toString());
    QStringList nowOver;
    {
        std::vector<std::pair<Ingredient *, Money>> kept;
        for (const Delivery::Line &l : d.lines)
            if (Ingredient *g = s_->ingredient(l.ingredientId); g && l.unitCost.cents() > 0 && l.unitCost != g->cost) {
                kept.emplace_back(g, g->cost);
                g->cost = l.unitCost;
            }
        if (!kept.empty())
            for (const QVariant &v : overFoodCost())
                if (!overBefore.contains(v.toMap()[u"name"_s].toString()))
                    nowOver << v.toMap()[u"name"_s].toString();
        for (auto it = kept.rbegin(); it != kept.rend(); ++it)
            it->first->cost = it->second;
    }
    // On the shelf now; the system cost as it was.
    for (const Delivery::Line &l : d.lines) {
        const auto g = std::ranges::find_if(s_->ingredients, [&](const Ingredient &x) { return x.id == l.ingredientId; });
        g->onHand += l.qty;
        g->received += l.qty;
        if (s_->sink)
            s_->sink->saveIngredient(*g, int(g - s_->ingredients.begin()));
    }
    d.id = ++s_->lastDeliveryId;
    d.at = now();
    d.by = user()->name;
    s_->deliveries.push_back(d);
    if (s_->sink)
        s_->sink->saveDelivery(d);
    refreshSoldOut();   // what was out is back
    if (!nowOver.isEmpty())
        emit notice(tr("At these invoice prices, over %1% food cost: %2. The system cost is unchanged: see Cost differences.")
                        .arg(s_->settings.targetFoodCostPercent).arg(nowOver.join(u", "_s)));
    if (const int diffs = int(std::ranges::count_if(d.lines, [](const Delivery::Line &l) { return l.costDifference().cents() != 0; })))
        emit notice(tr("%n invoice cost(s) differ from the system cost: see Cost differences.", "", diffs));
    ++s_->adminRevision;
    emit s_->adminChanged();
    emit notice(d.vendorName.empty()
                    ? tr("Received %n item(s): %1", "", int(d.lines.size())).arg(format(d.total()))
                    : tr("Received %n item(s) from %1: %2", "", int(d.lines.size())).arg(qs(d.vendorName), format(d.total())));
    return true;
}

QVariantMap PosService::receiving() const
{
    if (!can(u"manager"_s))
        return {};
    QVariantList vendors;
    for (const Vendor &v : s_->settings.vendors)
        vendors.append(QVariantMap{{u"id"_s, qs(v.id)}, {u"name"_s, qs(v.name)}});
    QVariantList ingredients;
    const auto upcList = [](const std::vector<std::string> &upcs) {
        QStringList out;
        for (const std::string &u : upcs)
            out << qs(u);
        return out;
    };
    for (const Ingredient &g : s_->ingredients) {
        // A bottle good is received by the bottle (or case): its on hand and cost by the bottle too. Bought in
        // more than one size: a row for each size ("key" tells them apart; "size" the oz of another size).
        const bool bottle = g.kind == "bottle" && g.packOz > 0;
        const bool sized = bottle && !g.sizes.empty();
        const QString name = sized ? qs(g.name) + u" ("_s + qs(bottleSizeLabel(g.packOz)) + u')' : qs(g.name);
        ingredients.append(QVariantMap{{u"id"_s, qs(g.id)}, {u"key"_s, qs(g.id)}, {u"name"_s, name},
                                       {u"unit"_s, bottle ? tr("bottles") : g.kind == "keg" ? tr("kegs") : qs(g.unit)},
                                       {u"onHand"_s, bottle ? std::round(g.onHand / g.packOz * 10) / 10 : g.onHand},
                                       {u"cost"_s, double((bottle ? g.packCost : g.cost).cents()) / 100.0},
                                       {u"vendor"_s, qs(g.vendor)}, {u"low"_s, g.low()}, {u"kind"_s, qs(g.kind)},
                                       {u"perCase"_s, g.perCase}, {u"upcs"_s, upcList(g.upcs)}});
        if (!sized)
            continue;
        for (const BottleSize &z : g.sizes) {
            const Money each = z.cost.cents() > 0 ? z.cost : g.costOf(z.oz);
            ingredients.append(QVariantMap{{u"id"_s, qs(g.id)}, {u"key"_s, qs(g.id) + u'@' + qs(z.label())},
                                           {u"size"_s, z.oz},
                                           {u"name"_s, qs(g.name) + u" ("_s + qs(z.label()) + u')'},
                                           {u"unit"_s, tr("bottles")},
                                           {u"onHand"_s, std::round(g.onHand / z.oz * 10) / 10},
                                           {u"cost"_s, double(each.cents()) / 100.0},
                                           {u"vendor"_s, qs(g.vendor)}, {u"low"_s, g.low()}, {u"kind"_s, qs(g.kind)},
                                           {u"perCase"_s, z.perCase}, {u"upcs"_s, upcList(z.upcs)}});
        }
    }
    QVariantList recent;
    for (auto it = s_->deliveries.rbegin(); it != s_->deliveries.rend() && recent.size() < 15; ++it)
        recent.append(QVariantMap{{u"when"_s, i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(it->at), u"ddd M/d h:mm AP"_s)},
                                  {u"vendor"_s, qs(it->vendorName)}, {u"invoice"_s, qs(it->invoice)},
                                  {u"items"_s, int(it->lines.size())}, {u"total"_s, format(it->total())},
                                  {u"by"_s, qs(it->by)}});
    return {{u"vendors"_s, vendors}, {u"ingredients"_s, ingredients}, {u"recent"_s, recent},
            {u"costDifferences"_s, costDifferences()}};
}

QVariantList PosService::costDifferences() const
{
    // Newest first: each line received at an invoice cost other than the item's system cost then.
    QVariantList out;
    if (!can(u"manager"_s))
        return out;
    for (auto it = s_->deliveries.rbegin(); it != s_->deliveries.rend() && out.size() < 200; ++it)
        for (const Delivery::Line &l : it->lines) {
            const Money diff = l.costDifference();
            if (diff.cents() == 0)
                continue;
            out.append(QVariantMap{{u"when"_s, i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(it->at), u"ddd M/d h:mm AP"_s)},
                                   {u"at"_s, qint64(it->at)}, {u"vendor"_s, qs(it->vendorName)}, {u"invoice"_s, qs(it->invoice)},
                                   {u"item"_s, qs(l.name)},
                                   // By the bottle (as the difference is): a bottle's system and invoice cost.
                                   {u"systemCost"_s, format(l.packs != 0 ? l.packSystemCost : l.systemCost)},
                                   {u"invoiceCost"_s, format(l.packs != 0 ? l.packCost : l.unitCost)},
                                   {u"difference"_s, (diff.cents() > 0 ? u"+"_s : QString()) + format(diff)},
                                   {u"differenceCents"_s, qint64(diff.cents())}});
        }
    return out;
}

// --- stock counts ------------------------------------------------------------------------

QVariantMap PosService::stockCounting() const
{
    if (!can(u"manager"_s))
        return {};
    const bool show = s_->settings.stockCountShowsExpected;
    const auto date = [](std::int64_t at) {
        return i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(at), u"ddd M/d h:mm AP"_s);
    };
    QVariantList vendors;
    for (const Vendor &v : s_->settings.vendors)
        vendors.append(QVariantMap{{u"id"_s, qs(v.id)}, {u"name"_s, qs(v.name)}});
    QVariantList ingredients;
    for (const Ingredient &g : s_->ingredients) {
        QVariantMap m{{u"id"_s, qs(g.id)}, {u"name"_s, qs(g.name)}, {u"unit"_s, qs(g.unit)},
                      {u"vendor"_s, qs(g.vendor)},
                      {u"lastCounted"_s, g.countedAt ? date(g.countedAt) : tr("never")}};
        if (show)
            m.insert(u"expected"_s, amountText(g.onHand));
        ingredients.append(m);
    }
    QVariantList recent;
    for (auto it = s_->stockCounts.rbegin(); it != s_->stockCounts.rend() && recent.size() < 15; ++it)
        recent.append(QVariantMap{{u"when"_s, date(it->at)}, {u"by"_s, qs(it->by)},
                                  {u"items"_s, int(it->lines.size())}, {u"value"_s, format(it->value())},
                                  {u"short"_s, it->value().cents() < 0}});
    return {{u"vendors"_s, vendors}, {u"ingredients"_s, ingredients}, {u"showExpected"_s, show},
            {u"recent"_s, recent}};
}

bool PosService::saveStockCount(const QVariantMap &r)
{
    if (!require(perm::Manager, tr("Counting stock")))
        return false;
    StockCount count;
    for (const QVariant &v : r.value(u"lines"_s).toList()) {
        const QVariantMap l = v.toMap();
        const QVariant typed = l.value(u"counted"_s);
        if (!typed.isValid() || typed.toString().trimmed().isEmpty())
            continue;   // not counted
        bool ok = false;
        const double counted = typed.toString().trimmed().replace(u',', u'.').toDouble(&ok);
        const Ingredient *g = s_->ingredient(ss(l.value(u"ingredient"_s).toString()));
        if (!g)
            return fail(tr("There is no ingredient '%1' (see Manager → Inventory).").arg(l.value(u"ingredient"_s).toString()));
        if (!ok || counted < 0)
            return fail(tr("Type how many there are of %1 (0 or more).").arg(qs(g->name)));
        count.lines.push_back({g->id, g->name, g->unit, g->countedAt, g->start, g->received, g->sold, g->adjusted,
                               g->onHand, counted, g->cost, g->wasted});
    }
    if (count.lines.empty())
        return fail(tr("Type how many there are of at least one item."));
    count.id = ++s_->lastStockCountId;
    count.at = now();
    count.by = user()->name;
    // What was counted is what there is, from now on.
    for (const StockCount::Line &l : count.lines) {
        const auto g = std::ranges::find(s_->ingredients, l.ingredientId, &Ingredient::id);
        g->onHand = g->start = l.counted;
        g->countedAt = count.at;
        g->received = g->sold = g->wasted = g->adjusted = 0;
        if (s_->sink)
            s_->sink->saveIngredient(*g, int(g - s_->ingredients.begin()));
    }
    s_->stockCounts.push_back(count);
    if (s_->stockCounts.size() > 30)
        s_->stockCounts.erase(s_->stockCounts.begin());
    if (s_->sink)
        s_->sink->saveStockCount(count);
    refreshSoldOut();
    ++s_->adminRevision;
    emit s_->adminChanged();
    const Money value = count.value();
    emit notice(value.cents() < 0 ? tr("Counted %n item(s): %1 missing", "", int(count.lines.size())).arg(format(-value))
                : value.cents() > 0 ? tr("Counted %n item(s): %1 more than expected", "", int(count.lines.size())).arg(format(value))
                                    : tr("Counted %n item(s): as expected", "", int(count.lines.size())));
    return true;
}

// --- prep labels -------------------------------------------------------------------------

std::string PosService::labelPrinterId() const
{
    for (const TerminalConfig &t : s_->settings.terminals)
        if (qs(t.name) == terminal_ && !t.labelPrinter.empty() && s_->settings.printer(t.labelPrinter))
            return t.labelPrinter;
    if (!s_->settings.labelPrinter.empty() && s_->settings.printer(s_->settings.labelPrinter))
        return s_->settings.labelPrinter;
    for (const PrinterConfig &p : s_->settings.printers)   // the store's label printer
        if (p.type != "none" && (p.effectiveFormat() == "zpl" || p.effectiveFormat() == "tspl"))
            return p.id;
    return {};
}

QVariantMap PosService::prepLabels() const
{
    QVariantList ingredients;
    for (const Ingredient &g : s_->ingredients)
        ingredients.append(QVariantMap{{u"id"_s, qs(g.id)}, {u"name"_s, qs(g.name)}, {u"hours"_s, g.shelfLifeHours}});
    const PrinterConfig *p = s_->settings.printer(labelPrinterId());
    return {{u"ingredients"_s, ingredients}, {u"printer"_s, p ? qs(p->name) : QString()}};
}

bool PosService::printPrepLabels(const QVariantMap &r)
{
    if (user() && !require(perm::Order, tr("Printing labels")))
        return false;
    QString name = r.value(u"name"_s).toString().trimmed();
    if (const Ingredient *g = s_->ingredient(ss(r.value(u"ingredient"_s).toString())); g && name.isEmpty())
        name = qs(g->name);
    if (name.isEmpty())
        return fail(tr("Choose what the label is for."));
    const int hours = std::clamp(r.value(u"hours"_s).toInt(), 0, 24 * 365);
    const int count = r.value(u"count"_s, 1).toInt();
    if (count < 1 || count > 50)
        return fail(tr("Print 1 to 50 labels at a time."));
    const std::string printer = labelPrinterId();
    if (printer.empty())
        return fail(tr("Set up a label printer first (Manager → Printers; then Store Settings → Inventory)."));
    if (!s_->printer)
        return fail(tr("No printer is set up."));
    // In the store's language and its way of writing dates.
    const i18n::Scope language(i18n::printLanguage(qs(s_->settings.language)));
    const auto when = [](std::int64_t ms) {
        return i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(ms), u"ddd M/d h:mm AP"_s).toStdString();
    };
    const std::int64_t made = now();
    std::vector<std::string> lines{tr("Made %1").arg(qs(when(made))).toStdString()};
    if (hours > 0)
        lines.push_back(tr("Use by %1").arg(qs(when(made + std::int64_t(hours) * 3'600'000))).toStdString());
    const QString who = user() ? qs(user()->name).section(u' ', 0, 0) : terminal_;
    const QString note = r.value(u"note"_s).toString().trimmed().left(40);
    lines.push_back((note.isEmpty() ? who : note + u"  ·  "_s + who).toStdString());
    std::vector<std::pair<std::string, std::vector<std::string>>> labels(std::size_t(count), {ss(name), lines});
    s_->printer->printLabels(s_->settings, labels, printer);
    emit notice(tr("Printing %n label(s): %1", "", count).arg(name));
    return true;
}

// --- retail labels (the label utility, from any screen) ----------------------------------

namespace {

// The label utility's launcher (scripts/bin/vt-label-utility). VT_LABEL_LAUNCHER stands in for it (tests).
QString labelLauncher()
{
    const QString other = qEnvironmentVariable("VT_LABEL_LAUNCHER");
    return other.isEmpty() ? u"/usr/local/bin/vt-label-utility"_s : other;
}

// The label utility's templates on this computer (the same file it uses). Read again only when one of its
// files changes (every Look Up answer used to read and parse it); `generation` changes when it's read again.
const QJsonObject &labelTemplates(std::uint64_t *generation = nullptr)
{
    struct Kept {
        QStringList stamps;
        QJsonObject templates;
        std::uint64_t generation = 0;
    };
    static Kept kept;
    const QString dir = QDir::homePath() + u"/.local/share/ViewTouch/"_s;
    const QStringList names{u"label_templates.json"_s, u"claude_label_templates.json"_s};
    QStringList stamps;
    for (const QString &name : names) {
        const QFileInfo fi(dir + name);
        stamps << fi.absoluteFilePath() + u'|'
                      + (fi.exists() ? QString::number(fi.lastModified().toMSecsSinceEpoch()) + u'|' + QString::number(fi.size()) : u"-"_s);
    }
    if (kept.generation == 0 || stamps != kept.stamps) {
        kept.stamps = stamps;
        kept.templates = {};
        for (const QString &name : names) {
            QFile f(dir + name);
            if (f.open(QIODevice::ReadOnly)) {
                const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
                if (!o.isEmpty()) {
                    kept.templates = o;
                    break;
                }
            }
        }
        ++kept.generation;
    }
    if (generation)
        *generation = kept.generation;
    return kept.templates;
}

QString digitsOnly(const QString &s)
{
    QString out;
    for (QChar ch : s)
        if (ch.isDigit())
            out += ch;
    return out;
}

// The label utility's tree (tools/vt_label_utility.py: dept_group, category, infer_brand):
// group (Cigars / Retail / Food & drink) > category > brand (from the name) > items.
QString labelGroup(const MenuItem &m, const QString &category)
{
    const QString name = qs(m.name).toUpper(), cat = category.toUpper();
    if (cat.contains(u"CIGAR"_s) || name.contains(u"CIGAR"_s))
        return QObject::tr("Cigars");
    bool retail = m.taxClass == TaxClass::Merchandise;
    for (const std::string &b : m.barcodes)
        retail = retail || std::ranges::count_if(b, [](char c) { return c >= '0' && c <= '9'; }) >= 8;
    for (const RecipeLine &r : m.recipe)
        retail = retail || (r.ingredientId == "__retail__" && r.quantity > 0.5) || r.ingredientId.starts_with("__parent__:");
    for (const char *k : {"TOBACCO", "RETAIL", "PIPE", "ACCESS", "HUMIDOR", "LIGHTER", "CUTTER", "VAPE", "SMOKE"})
        retail = retail || cat.contains(QLatin1String(k));
    return retail ? QObject::tr("Retail") : QObject::tr("Food & drink");
}

QString labelBrand(const MenuItem &m)
{
    // The price book's maker, unless it's no brand (GENERAL, or a number).
    if (const QString maker = qs(m.manufacturer).trimmed().toUpper();
        !maker.isEmpty() && maker != u"GENERAL"_s && !std::ranges::all_of(maker, [](QChar ch) { return ch.isDigit(); }))
        return maker;
    const QString name = qs(m.name).trimmed().toUpper();
    for (const char *p : {"ALEC BRADLEY", "AJ FERNANDEZ", "CASA FERNANDEZ", "BAHAMA MAMA", "ARMANDO RAMOS", "BUENA VISTA",
                          "CROWNED HEADS", "ROMEO Y", "MONTECRISTO", "ARTURO FUENTE", "DREW ESTATE", "LA AROMA",
                          "MY FATHER", "OLIVA", "PADRON", "PERDOMO", "ROCKY PATEL", "MACANUDO"})
        if (name.startsWith(QLatin1String(p)))
            return QLatin1String(p);
    return name.section(u' ', 0, 0, QString::SectionSkipEmpty);
}

QString noLeadingZeros(const QString &s)
{
    qsizetype i = 0;
    while (i < s.size() - 1 && s.at(i) == u'0')
        ++i;
    return s.mid(i);
}

QString brandFromName(const QString &upperName)
{
    for (const char *p : {"ALEC BRADLEY", "AJ FERNANDEZ", "CASA FERNANDEZ", "BAHAMA MAMA", "ARMANDO RAMOS", "BUENA VISTA",
                          "CROWNED HEADS", "ROMEO Y", "MONTECRISTO", "ARTURO FUENTE", "DREW ESTATE", "LA AROMA",
                          "MY FATHER", "OLIVA", "PADRON", "PERDOMO", "ROCKY PATEL", "MACANUDO"})
        if (upperName.startsWith(QLatin1String(p)))
            return QLatin1String(p);
    return upperName.section(u' ', 0, 0, QString::SectionSkipEmpty);
}

// Finding items by name, the same on Item Look Up, the Labels screen and Find: every word typed is somewhere
// in the name, in any order ("oliva mel" finds OLIVA V MELANIO). Names are looked at in small letters, made
// once with each list of items.
struct NameWords {
    QStringList words;
    explicit NameWords(const QString &typed)
        : words(typed.trimmed().toLower().split(u' ', Qt::SkipEmptyParts))
    {
    }
    bool matches(const QString &lowerName) const
    {
        return !words.isEmpty() && std::ranges::all_of(words, [&](const QString &w) { return lowerName.contains(w); });
    }
    // How well a name it matches does (Find puts the best first): 0 the name starts with the first word,
    // 1 every word starts a word of the name, 2 some word is only inside a word.
    int rank(const QString &lowerName) const
    {
        if (lowerName.startsWith(words.first()))
            return 0;
        const auto startsAWord = [&](const QString &w) {
            for (qsizetype at = lowerName.indexOf(w); at >= 0; at = lowerName.indexOf(w, at + 1))
                if (at == 0 || !lowerName.at(at - 1).isLetterOrNumber())
                    return true;
            return false;
        };
        return std::ranges::all_of(words, startsAWord) ? 1 : 2;
    }
};

// One item on the Labels screen, from ViewTouch's menu or from the ILSA price book.
struct LabelItem {
    QString id, name, price;
    QStringList at;        // group, category, brand (the price book: then product group, sub group)
    QVariantList upcs;     // [{label, code}]
    QStringList codes;     // the same codes, for scanning
    // Made once with the list (not again for every item on every search):
    QString lowerName;     // the name in small letters, for searching by name
    QStringList plainCodes;   // the codes without leading zeros, for searching by UPC
};

void finishLabelItem(LabelItem &it)
{
    it.lowerName = it.name.toLower();
    it.plainCodes.clear();
    for (const QString &c : it.codes)
        it.plainCodes << noLeadingZeros(c);
}

// Changes whenever a list of label items is made again (ViewTouch's menu, or the price book read again), so a
// kept Look Up answer is known to be from an older list.
std::uint64_t gLabelItemsGeneration = 1;

// Once the ILSA price book has been imported into ViewTouch (at least this many items with a UPC), the Labels
// screen lists ViewTouch's own items and Neil's file is no longer read (tools/vt_label_utility.py
// OWN_PRICE_BOOK_ITEMS: the same rule).
constexpr std::size_t kOwnPriceBookItems = 1000;

// Until then, while ~/.local/share/ViewTouch/ilsa_temp_pricebook.db exists (Neil's ILSA price book), the
// label utility prints from it, so the Labels screen lists it too: same groups, brands and UPCs as
// tools/vt_label_utility.py load_from_viewtouch_db(). Read-only; read again only when the file changes.
QString pricebookPath()
{
    return QDir::homePath() + u"/.local/share/ViewTouch/ilsa_temp_pricebook.db"_s;
}

const std::vector<LabelItem> &pricebookItems()
{
    static std::vector<LabelItem> items;
    static QDateTime stamp;
    const QFileInfo fi(pricebookPath());
    if (!fi.exists()) {
        if (!items.empty() || stamp.isValid())
            ++gLabelItemsGeneration;
        items.clear();
        stamp = {};
        return items;
    }
    if (fi.lastModified() == stamp)
        return items;
    stamp = fi.lastModified();
    items.clear();
    ++gLabelItemsGeneration;
    const QString conn = u"vt_label_pricebook"_s;
    {
        QSqlDatabase db = QSqlDatabase::contains(conn) ? QSqlDatabase::database(conn, false) : QSqlDatabase::addDatabase(u"QSQLITE"_s, conn);
        db.setDatabaseName(fi.absoluteFilePath());
        db.setConnectOptions(u"QSQLITE_OPEN_READONLY"_s);
        if (db.open()) {
            QStringList cols;
            QSqlQuery info(u"PRAGMA table_info(items)"_s, db);
            while (info.next())
                cols << info.value(1).toString();
            const QString dg = cols.contains(u"dept_grp"_s) ? u"dept_grp"_s : u"''"_s;
            const QString pg = cols.contains(u"prod_grp"_s) ? u"prod_grp"_s : u"''"_s;
            const QString sg = cols.contains(u"sub_grp"_s) ? u"sub_grp"_s : u"''"_s;
            QSqlQuery q(db);
            q.setForwardOnly(true);
            if (q.exec(u"SELECT upc, name, %1, category, price, mfg, altupc, %2, %3 FROM items"_s.arg(dg, pg, sg))) {
                QSet<QString> seen;
                while (q.next()) {
                    LabelItem it;
                    it.name = q.value(1).toString().trimmed().toUpper();
                    if (it.name.isEmpty())
                        continue;
                    QStringList raw{q.value(0).toString()};
                    raw += q.value(6).toString().split(u';', Qt::SkipEmptyParts);
                    for (const QString &r : raw) {
                        const QString c = digitsOnly(r);   // exactly as the price book has it
                        if (c.isEmpty() || std::ranges::any_of(it.codes, [&](const QString &x) { return noLeadingZeros(x) == noLeadingZeros(c); }))
                            continue;
                        it.upcs.append(QVariantMap{{u"label"_s, it.codes.isEmpty() ? QObject::tr("Primary UPC") : QObject::tr("Alt UPC %1").arg(it.codes.size())},
                                                   {u"code"_s, c}});
                        it.codes << c;
                    }
                    if (it.codes.isEmpty() || seen.contains(it.name + u'|' + it.codes.first()))
                        continue;
                    seen.insert(it.name + u'|' + it.codes.first());
                    QString cat = q.value(3).toString().trimmed().toUpper();
                    if (cat.isEmpty())
                        cat = u"RETAIL"_s;
                    QString group = q.value(2).toString().trimmed().toUpper();
                    if (group.isEmpty())
                        group = (cat.contains(u"CIGAR"_s) || it.name.contains(u"CIGAR"_s)) ? u"CIGARS"_s : u"RETAIL"_s;
                    QString brand = q.value(5).toString().trimmed().toUpper();
                    bool numeric = !brand.isEmpty();
                    for (QChar ch : brand)
                        numeric = numeric && ch.isDigit();
                    if (brand.isEmpty() || brand == u"GENERAL"_s || numeric)
                        brand = brandFromName(it.name);
                    it.at = {group, cat, brand.isEmpty() ? u"GENERAL"_s : brand};
                    // ILSA's product group and sub group, when the item has them (a sub group only under a product group).
                    if (const QString p = q.value(7).toString().trimmed().toUpper(); !p.isEmpty()) {
                        it.at << p;
                        if (const QString s = q.value(8).toString().trimmed().toUpper(); !s.isEmpty())
                            it.at << s;
                    }
                    it.id = u"ilsa:"_s + it.codes.first();
                    bool ok = false;
                    const double price = q.value(4).toDouble(&ok);
                    it.price = u"$"_s + QString::number(ok ? price : 0.0, 'f', 2);
                    finishLabelItem(it);
                    items.push_back(std::move(it));
                }
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    std::ranges::sort(items, [](const LabelItem &a, const LabelItem &b) { return std::tie(a.at, a.name) < std::tie(b.at, b.name); });
    return items;
}

} // namespace

// What retailLabels() last answered and what it came from, and the last search by name.
struct PosService::LabelLookup {
    bool valid = false;
    const void *items = nullptr;
    std::uint64_t itemsGeneration = 0, templatesGeneration = 0;
    QString query, language, preview, previewName, previewError;
    QStringList path;
    bool browsing = false, showItems = false, ready = false, previewBusy = false;
    QVariantMap answer;
    // The last search by name: every item it found among the first `scanned` (in list order). A search that
    // starts with it (one more letter typed) can only find some of those, so it looks at them, then on from there.
    bool searched = false;
    const void *searchItems = nullptr;
    std::uint64_t searchGeneration = 0;
    QString searchLower;
    std::vector<std::uint32_t> hits;
    std::size_t scanned = 0;
};

// Below its category, an item's place in the label tree: its maker (brand), then the price book's product
// group and sub group when it has them (a sub group only under a product group). Menu Builder's tree of a
// price book department is the same (pos_menu.cpp builderItems).
QStringList PosService::labelPathBelowCategory(const MenuItem &m)
{
    QStringList at{labelBrand(m)};
    if (const QString p = qs(m.productGroup).trimmed().toUpper(); !p.isEmpty()) {
        at << p;
        if (const QString s = qs(m.subGroup).trimmed().toUpper(); !s.isEmpty())
            at << s;
    }
    return at;
}

QVariantMap PosService::retailLabels() const
{
    static const QStringList productFields{u"name"_s, u"upc"_s, u"barcode_img"_s, u"barcode_upca"_s, u"barcode_upce"_s,
                                           u"barcode_code39"_s, u"price_fmt"_s, u"manufacturer"_s};
    const QString q = labelQuery_.trimmed();
    // The items: ViewTouch's menu once the price book is in it; until then Neil's ILSA price book while it's
    // there (the label utility prints from it).
    // ViewTouch's own items, made once per menu change (every screen showing labels or Item Look Up
    // asks again on each change of its own; a 30,000-item price book took a moment each time).
    struct MenuLabels {
        std::uint64_t shared = 0;
        int revision = -1;
        std::size_t size = 0;
        std::vector<LabelItem> items;
    };
    static MenuLabels cache;
    std::vector<LabelItem> &fromMenu = cache.items;
    static const std::vector<LabelItem> noBook;
    const auto withUpc = std::ranges::count_if(s_->menu, [](const MenuItem &m) { return !m.barcodes.empty(); });
    const std::vector<LabelItem> &book = std::size_t(withUpc) >= kOwnPriceBookItems ? noBook : pricebookItems();
    if (book.empty() && (cache.shared != s_->serial || cache.revision != s_->adminRevision || cache.size != s_->menu.size())) {
        cache.shared = s_->serial;
        cache.revision = s_->adminRevision;
        cache.size = s_->menu.size();
        fromMenu.clear();
        ++gLabelItemsGeneration;
        std::map<QString, QString> categoryNames, categoryGroups;
        for (const MenuCategory &c : s_->categories()) {
            categoryNames[qs(c.id)] = qs(c.name);
            categoryGroups[qs(c.id)] = qs(c.group).trimmed().toUpper();
        }
        for (const MenuItem &m : s_->menu) {
            LabelItem it;
            for (const std::string &b : m.barcodes) {
                const QString c = digitsOnly(qs(b));
                if (!c.isEmpty()) {
                    it.upcs.append(QVariantMap{{u"label"_s, it.upcs.isEmpty() ? tr("Primary UPC") : tr("Alt UPC %1").arg(it.upcs.size())}, {u"code"_s, c}});
                    it.codes << c;
                }
            }
            for (const RecipeLine &r : m.recipe)
                if (r.ingredientId.starts_with("__parent__:"))
                    if (const QString c = digitsOnly(qs(r.ingredientId.substr(11))); !c.isEmpty()) {
                        it.upcs.append(QVariantMap{{u"label"_s, tr("Carton UPC")}, {u"code"_s, c}});
                        it.codes << c;
                    }
            if (it.codes.isEmpty())
                continue;
            const auto cn = categoryNames.find(qs(m.family));
            const QString category = cn != categoryNames.end() && !cn->second.isEmpty() ? cn->second : (m.family.empty() ? tr("Other") : qs(m.family));
            it.id = qs(m.id);
            it.name = qs(m.name);
            it.price = format(m.price);
            // The department group (the price book's, else Cigars / Retail / Food & drink), category, maker,
            // then the price book's product group and sub group when it has them (a sub group only under one).
            const QString group = categoryGroups[qs(m.family)];
            it.at = QStringList{group.isEmpty() ? labelGroup(m, category) : group, category} + labelPathBelowCategory(m);
            finishLabelItem(it);
            fromMenu.push_back(std::move(it));
        }
    }
    const std::vector<LabelItem> &items = book.empty() ? fromMenu : book;

    // Nothing it comes from has changed (the screen asks again after every change of any kind): the same
    // answer, the very same data (so a tablet isn't sent it again either).
    std::uint64_t templatesGeneration = 0;
    const QJsonObject &all = labelTemplates(&templatesGeneration);
    const bool ready = QFile::exists(labelLauncher());
    const QString language = tr("Department groups");   // the words in the answer follow the screen's language
    if (!labelLookup_)
        labelLookup_ = std::make_shared<LabelLookup>();
    LabelLookup &kept = *labelLookup_;
    if (kept.valid && kept.items == &items && kept.itemsGeneration == gLabelItemsGeneration
        && kept.templatesGeneration == templatesGeneration && kept.query == q && kept.path == labelPath_
        && kept.browsing == labelBrowsing_ && kept.showItems == labelShowItems_ && kept.ready == ready
        && kept.language == language && kept.previewBusy == labelPreviewBusy_ && kept.preview == labelPreview_
        && kept.previewName == labelPreviewName_ && kept.previewError == labelPreviewError_)
        return kept.answer;

    QVariantList templates;
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QJsonObject t = it.value().toObject();
        bool product = false;
        for (const QJsonValue &e : t.value(u"elements").toArray())
            product = product || productFields.contains(e.toObject().value(u"field").toString());
        templates.append(QVariantMap{{u"name"_s, it.key()},
                                     {u"size"_s, tr("%1 x %2 in").arg(t.value(u"width_in").toDouble(2.0)).arg(t.value(u"height_in").toDouble(1.0))},
                                     {u"product"_s, product}});
    }
    QVariantList matches;
    const auto entry = [](const LabelItem &it) {
        return QVariantMap{{u"id"_s, it.id}, {u"name"_s, it.name}, {u"price"_s, it.price}, {u"upcs"_s, it.upcs}};
    };
    // The items shown, by name (as the screens used to sort them; among the same names, the one found first first).
    const auto byName = [&](std::vector<std::uint32_t> &found) {
        std::ranges::stable_sort(found, [&](std::uint32_t a, std::uint32_t b) {
            return QString::localeAwareCompare(items[a].name, items[b].name) < 0;
        });
        for (std::uint32_t i : found)
            matches.append(entry(items[i]));
    };
    const auto under = [this](const LabelItem &it) {
        return it.at.size() >= labelPath_.size() && std::equal(labelPath_.cbegin(), labelPath_.cend(), it.at.cbegin());
    };
    // Browsing the tree: the names one level down from the path (with how many items under each),
    // and, when asked (Show Items) or at the bottom of the tree, every item under the path.
    QVariantList children;
    int itemCount = 0;
    bool showingItems = false;
    if (q.isEmpty() && labelBrowsing_) {
        std::map<QString, int> counts;
        for (const LabelItem &it : items) {
            if (!under(it))
                continue;
            ++itemCount;
            if (it.at.size() > labelPath_.size())
                ++counts[it.at.at(labelPath_.size())];
        }
        for (const auto &[name, n] : counts)
            children.append(QVariantMap{{u"name"_s, name}, {u"count"_s, n}});
        showingItems = labelShowItems_ || (children.isEmpty() && !labelPath_.isEmpty());
        if (showingItems) {
            std::vector<std::uint32_t> found;   // the first 300 under the path
            for (std::size_t i = 0; i < items.size() && found.size() < 300; ++i)
                if (under(items[i]))
                    found.push_back(std::uint32_t(i));
            byName(found);
        }
    }
    if (!q.isEmpty()) {
        const QString code = digitsOnly(q);
        const bool byCode = code.size() >= 4 && code.size() == q.size();
        std::vector<std::uint32_t> found;   // the first 40 found, in list order
        if (byCode) {
            const QString plain = noLeadingZeros(code);
            for (std::size_t i = 0; i < items.size() && found.size() < 40; ++i)
                if (items[i].plainCodes.contains(plain))
                    found.push_back(std::uint32_t(i));
        } else {
            const QString lower = q.toLower();
            const NameWords words(q);
            const auto hit = [&](const LabelItem &it) { return words.matches(it.lowerName); };
            std::vector<std::uint32_t> hits;
            std::size_t from = 0;
            if (kept.searched && kept.searchItems == &items && kept.searchGeneration == gLabelItemsGeneration
                && lower.startsWith(kept.searchLower)) {
                for (std::uint32_t i : kept.hits)
                    if (hit(items[i]))
                        hits.push_back(i);
                from = kept.scanned;
            }
            for (; from < items.size() && hits.size() < 40; ++from)
                if (hit(items[from]))
                    hits.push_back(std::uint32_t(from));
            found.assign(hits.begin(), hits.begin() + std::ptrdiff_t(std::min<std::size_t>(hits.size(), 40)));
            kept.searched = true;
            kept.searchItems = &items;
            kept.searchGeneration = gLabelItemsGeneration;
            kept.searchLower = lower;
            kept.hits = std::move(hits);
            kept.scanned = from;
        }
        byName(found);
    }
    kept.valid = true;
    kept.items = &items;
    kept.itemsGeneration = gLabelItemsGeneration;
    kept.templatesGeneration = templatesGeneration;
    kept.query = q;
    kept.path = labelPath_;
    kept.browsing = labelBrowsing_;
    kept.showItems = labelShowItems_;
    kept.ready = ready;
    kept.language = language;
    kept.previewBusy = labelPreviewBusy_;
    kept.preview = labelPreview_;
    kept.previewName = labelPreviewName_;
    kept.previewError = labelPreviewError_;
    kept.answer = {{u"templates"_s, templates}, {u"query"_s, q}, {u"matches"_s, matches},
            {u"path"_s, labelPath_}, {u"children"_s, children}, {u"ready"_s, ready},
            {u"itemCount"_s, itemCount}, {u"showingItems"_s, showingItems}, {u"showItemsAsked"_s, labelShowItems_},
            // What the next level's buttons are, as on the main computer's label utility.
            {u"levelTitle"_s, [&] {
                const QStringList titles{tr("Department groups"), tr("Categories"), tr("Manufacturers"),
                                         tr("Product groups"), tr("Sub groups")};
                return labelPath_.size() < titles.size() ? titles.at(labelPath_.size()) : QString();
            }()},
            {u"preview"_s, labelPreview_}, {u"previewName"_s, labelPreviewName_}, {u"previewBusy"_s, labelPreviewBusy_},
            {u"previewError"_s, labelPreviewError_},
            // Changes with every new answer (on every session, and after a restart): a screen redraws its list only then.
            {u"rev"_s, [] {
                static qint64 next = QDateTime::currentMSecsSinceEpoch();
                return ++next;
            }()}};
    return kept.answer;
}

bool PosService::browseRetailLabels(const QStringList &path)
{
    labelPath_ = path.mid(0, 5);
    labelQuery_.clear();
    labelBrowsing_ = true;
    labelShowItems_ = false;
    emit sessionChanged();
    return true;
}

bool PosService::showRetailLabelItems(const QStringList &path)
{
    browseRetailLabels(path);
    labelShowItems_ = true;
    emit sessionChanged();
    return true;
}

bool PosService::findRetailLabels(const QString &query)
{
    labelQuery_ = query.trimmed();
    labelBrowsing_ = false;
    emit sessionChanged();
    return true;
}

// --- Find on the order screens (the same finding by name as Item Look Up) ------------------------

// What Find last found: the items (best first) for one search on one menu; the answer last given.
struct PosService::ItemFind {
    std::uint64_t generation = 0;
    QString lower;                         // the search, in small letters
    bool byName = false;                   // found by name only (no number / UPC)
    std::vector<std::uint32_t> found;      // every item found, best first
    QVariantMap answer;
};

bool PosService::findItems(const QString &text, int limit)
{
    limit = std::clamp(limit <= 0 ? 50 : limit, 1, 1000);
    if (itemQuery_ == text.trimmed() && itemLimit_ == limit)
        return true;
    itemQuery_ = text.trimmed();
    itemLimit_ = limit;
    emit sessionChanged();
    return true;
}

QVariantMap PosService::itemSearch() const
{
    // Every item made ready once per menu change: its name in small letters, number, UPCs without
    // leading zeros, and its place among all the names A-Z.
    struct Ready {
        std::uint64_t shared = 0;
        int revision = -1;
        std::size_t size = 0;
        std::uint64_t generation = 0;
        std::vector<QString> lowerName, number;
        std::vector<QStringList> plainCodes;
        std::vector<char> modifier;
        std::vector<std::uint32_t> nameOrder;
    };
    static Ready ready;
    if (ready.shared != s_->serial || ready.revision != s_->adminRevision || ready.size != s_->menu.size()) {
        ready.shared = s_->serial;
        ready.revision = s_->adminRevision;
        ready.size = s_->menu.size();
        ++ready.generation;
        const std::size_t n = s_->menu.size();
        ready.lowerName.assign(n, {});
        ready.number.assign(n, {});
        ready.plainCodes.assign(n, {});
        ready.modifier.assign(n, 0);
        ready.nameOrder.assign(n, 0);
        std::vector<std::uint32_t> byName(n);
        std::vector<QString> names(n);
        for (std::size_t i = 0; i < n; ++i) {
            const MenuItem &m = s_->menu[i];
            names[i] = qs(m.name);
            ready.lowerName[i] = names[i].toLower();
            ready.number[i] = qs(m.number);
            for (const std::string &b : m.barcodes)
                if (const QString c = digitsOnly(qs(b)); !c.isEmpty())
                    ready.plainCodes[i] << noLeadingZeros(c);
            ready.modifier[i] = m.isModifier ? 1 : 0;
            byName[i] = std::uint32_t(i);
        }
        std::ranges::stable_sort(byName, [&](std::uint32_t a, std::uint32_t b) {
            return QString::localeAwareCompare(names[a], names[b]) < 0;
        });
        for (std::size_t k = 0; k < n; ++k)
            ready.nameOrder[byName[k]] = std::uint32_t(k);
    }
    if (!itemFind_)
        itemFind_ = std::make_shared<ItemFind>();
    ItemFind &kept = *itemFind_;

    // The items found, best first: its own number typed, or a UPC; a number that starts so; then by name
    // (the name starts with the first word, every word starts a word, the words are somewhere); then A-Z.
    const QString lower = itemQuery_.toLower();
    const bool digits = !lower.isEmpty() && std::ranges::all_of(lower, [](QChar ch) { return ch >= u'0' && ch <= u'9'; });
    if (kept.generation != ready.generation || kept.lower != lower) {
        const NameWords words(lower);
        const QString plain = noLeadingZeros(lower);
        std::vector<std::pair<int, std::uint32_t>> hits;   // how well, which
        const auto look = [&](std::uint32_t i) {
            if (ready.modifier[i])
                return;
            int rank = -1;
            if (digits) {
                const QString &number = ready.number[i];
                if (!number.isEmpty() && number == lower)
                    rank = 0;
                else if (lower.size() >= 4 && ready.plainCodes[i].contains(plain))
                    rank = 0;
                else if (!number.isEmpty() && number.startsWith(lower))
                    rank = 1;
            }
            if (rank < 0 && words.matches(ready.lowerName[i]))
                rank = 2 + words.rank(ready.lowerName[i]);
            if (rank >= 0)
                hits.emplace_back(rank, i);
        };
        // One more letter typed (by name): only what the last search found can still be found.
        if (kept.byName && !digits && kept.generation == ready.generation && !kept.lower.isEmpty() && lower.startsWith(kept.lower)) {
            for (std::uint32_t i : kept.found)
                look(i);
        } else if (!lower.isEmpty()) {
            for (std::size_t i = 0; i < s_->menu.size(); ++i)
                look(std::uint32_t(i));
        }
        std::ranges::sort(hits, [&](const auto &a, const auto &b) {
            return a.first != b.first ? a.first < b.first : ready.nameOrder[a.second] < ready.nameOrder[b.second];
        });
        kept.found.clear();
        kept.found.reserve(hits.size());
        for (const auto &h : hits)
            kept.found.push_back(h.second);
        kept.generation = ready.generation;
        kept.lower = lower;
        kept.byName = !digits;
    }

    // The best 50 (or as many as asked: More…) as they are now (sold out, prices of the hour): the very same
    // answer while nothing changed.
    QVariantList items;
    if (user()) {
        const std::string period = currentMealPeriod();
        for (std::size_t k = 0; k < kept.found.size() && k < std::size_t(itemLimit_); ++k) {
            const MenuItem &m = s_->menu[kept.found[k]];
            QStringList allergens;
            for (const std::string &a : m.allergens)
                allergens << qs(a);
            items.append(QVariantMap{{u"id"_s, qs(m.id)}, {u"name"_s, qs(m.name)}, {u"family"_s, qs(m.family)},
                                     {u"price"_s, format(m.priceDuring(period))},
                                     {u"available"_s, m.available && ticketsLeft(m) != 0}, {u"byWeight"_s, m.byWeight},
                                     {u"unit"_s, qs(m.weightUnit)}, {u"number"_s, qs(m.number)},
                                     {u"upc"_s, m.barcodes.empty() ? QString() : qs(m.barcodes.front())},
                                     {u"allergens"_s, allergens}});
        }
    }
    const int count = user() ? int(kept.found.size()) : 0;
    if (!kept.answer.isEmpty() && kept.answer.value(u"query"_s).toString() == itemQuery_
        && kept.answer.value(u"count"_s).toInt() == count && kept.answer.value(u"limit"_s).toInt() == itemLimit_
        && kept.answer.value(u"items"_s).toList() == items)
        return kept.answer;
    static qint64 next = QDateTime::currentMSecsSinceEpoch();
    kept.answer = {{u"query"_s, itemQuery_}, {u"count"_s, count}, {u"limit"_s, itemLimit_}, {u"items"_s, items}, {u"rev"_s, ++next}};
    return kept.answer;
}

bool PosService::previewRetailLabel(const QVariantMap &job)
{
    const QString tpl = job.value(u"template"_s).toString();
    if (tpl.isEmpty() || !labelTemplates().contains(tpl))
        return fail(tr("Choose a label."));
    if (!QFile::exists(labelLauncher()))
        return fail(tr("The label utility isn't installed on the main computer."));
    const QString base = QDir::tempPath() + u"/vt_label_preview_"_s + QString::number(now());
    QFile f(base + u".json"_s);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return fail(tr("Couldn't hand the label to the label utility."));
    f.write(QJsonDocument(QJsonObject{{u"template"_s, tpl}, {u"upc"_s, digitsOnly(job.value(u"upc"_s).toString())}}).toJson());
    f.close();
    const int run = ++labelPreviewRun_;
    labelPreview_.clear();
    labelPreviewError_.clear();
    labelPreviewName_ = job.value(u"name"_s).toString().isEmpty() ? tpl : job.value(u"name"_s).toString() + u"  ·  "_s + tpl;
    labelPreviewBusy_ = true;
    auto *proc = new QProcess(this);
    connect(proc, &QProcess::finished, this, [this, proc, run, base](int code, QProcess::ExitStatus status) {
        proc->deleteLater();
        QFile png(base + u".png"_s);
        const bool ok = status == QProcess::NormalExit && code == 0 && png.open(QIODevice::ReadOnly);
        const QByteArray bytes = ok ? png.readAll() : QByteArray();
        png.close();
        QFile::remove(base + u".png"_s);
        QFile::remove(base + u".json"_s);
        if (run != labelPreviewRun_)
            return;   // a newer preview was asked for
        labelPreviewBusy_ = false;
        if (bytes.isEmpty())
            labelPreviewError_ = tr("Couldn't draw the label (see /tmp/vt_label_utility.log on the main computer).");
        else
            labelPreview_ = u"data:image/png;base64,"_s + QString::fromLatin1(bytes.toBase64());
        emit sessionChanged();
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc, run](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        proc->deleteLater();
        if (run != labelPreviewRun_)
            return;
        labelPreviewBusy_ = false;
        labelPreviewError_ = tr("Couldn't start the label utility.");
        emit sessionChanged();
    });
    proc->start(labelLauncher(), {u"--preview-job"_s, base + u".json"_s, u"--out"_s, base + u".png"_s});
    emit sessionChanged();
    return true;
}

bool PosService::closeRetailLabelPreview()
{
    ++labelPreviewRun_;
    labelPreview_.clear();
    labelPreviewName_.clear();
    labelPreviewError_.clear();
    labelPreviewBusy_ = false;
    emit sessionChanged();
    return true;
}

bool PosService::printRetailLabels(const QVariantMap &job)
{
    if (user() && !require(perm::Order, tr("Printing labels")))
        return false;
    const QString tpl = job.value(u"template"_s).toString();
    if (tpl.isEmpty() || !labelTemplates().contains(tpl))
        return fail(tr("Choose a label."));
    if (!QFile::exists(labelLauncher()))
        return fail(tr("The label utility isn't installed on the main computer."));
    QJsonArray items;
    int total = 0;
    for (const QVariant &v : job.value(u"items"_s).toList()) {
        const QVariantMap i = v.toMap();
        const QString upc = digitsOnly(i.value(u"upc"_s).toString());
        const int qty = std::clamp(i.value(u"qty"_s, 1).toInt(), 1, 500);
        if (upc.isEmpty())
            continue;
        items.append(QJsonObject{{u"upc"_s, upc}, {u"qty"_s, qty}});
        total += qty;
    }
    const int alone = std::clamp(job.value(u"qty"_s, 1).toInt(), 1, 500);
    if (items.isEmpty())
        total = alone;
    if (total > 1000)
        return fail(tr("Print up to 1,000 labels at a time."));
    const QString path = QDir::tempPath() + u"/vt_label_job_"_s + QString::number(now()) + u".json"_s;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return fail(tr("Couldn't hand the labels to the label utility."));
    f.write(QJsonDocument(QJsonObject{{u"template"_s, tpl}, {u"items"_s, items}, {u"qty"_s, alone}}).toJson());
    f.close();
    if (!QProcess::startDetached(labelLauncher(), {u"--print-job"_s, path}))
        return fail(tr("Couldn't start the label utility."));
    emit notice(tr("Printing %n label(s): %1", "", total).arg(tpl));
    return true;
}

// --- Quick Label (typed text, as the label utility's Quick Label window) ----------------------

namespace {

// Up to 3 lines of at most 40 characters, without control characters (the label utility checks again).
QStringList quickLines(const QStringList &given)
{
    QStringList out;
    for (const QString &line : given.mid(0, PosService::kQuickLabelLines)) {
        QString clean;
        for (QChar ch : line)
            if (ch.isPrint())
                clean += ch;
        out << clean.trimmed().left(PosService::kQuickLabelChars);
    }
    return out;
}

// A file for the label utility, readable by this user only (it holds the typed text): its path, or empty.
QString quickJobFile(const QString &kind, const QJsonObject &job)
{
    static int seq = 0;
    const QString path = QDir::tempPath() + u"/vt_quick_label_"_s + kind + u'_'
                         + QString::number(QDateTime::currentMSecsSinceEpoch()) + u'_' + QString::number(++seq) + u".json"_s;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(job).toJson(QJsonDocument::Compact));
    return path;
}

// What a preview shows, so the screen knows the picture is of what's typed now.
QString quickPreviewKey(const QStringList &lines, const QString &roll)
{
    return QString::fromUtf8(QJsonDocument(QJsonArray{QJsonArray::fromStringList(lines), roll}).toJson(QJsonDocument::Compact));
}

constexpr int kQuickLabelTimeoutMs = 45'000;   // a printer that never answers: given up

} // namespace

QVariantMap PosService::quickLabel() const
{
    return {{u"ready"_s, QFile::exists(labelLauncher())}, {u"rolls"_s, quickRolls_}, {u"roll"_s, quickRoll_},
            {u"loading"_s, quickLoading_}, {u"preview"_s, quickPreview_}, {u"previewFor"_s, quickPreviewFor_},
            {u"previewBusy"_s, quickPreviewBusy_}, {u"previewError"_s, quickPreviewError_},
            {u"printing"_s, quickPrinting_}, {u"status"_s, quickStatus_}, {u"statusOk"_s, quickStatusOk_},
            {u"maxLines"_s, kQuickLabelLines}, {u"maxChars"_s, kQuickLabelChars}, {u"maxCopies"_s, kQuickLabelCopies}};
}

bool PosService::quickLabelRolls()
{
    if (!user())
        return fail(tr("Log in first."));
    if (!QFile::exists(labelLauncher()))
        return fail(tr("The label utility isn't installed on the main computer."));
    if (quickLoading_)
        return true;
    const QString out = QDir::tempPath() + u"/vt_quick_label_rolls_"_s + QString::number(QDateTime::currentMSecsSinceEpoch()) + u".json"_s;
    quickLoading_ = true;
    auto *proc = new QProcess(this);
    connect(proc, &QProcess::finished, this, [this, proc, out](int code, QProcess::ExitStatus status) {
        proc->deleteLater();
        QFile f(out);
        const QJsonObject o = status == QProcess::NormalExit && code == 0 && f.open(QIODevice::ReadOnly)
                                  ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        f.close();
        QFile::remove(out);
        quickLoading_ = false;
        quickRolls_.clear();
        for (const QJsonValue &v : o.value(u"rolls").toArray()) {
            const QJsonObject r = v.toObject();
            quickRolls_.append(QVariantMap{{u"key"_s, r.value(u"key").toString()}, {u"name"_s, r.value(u"name").toString()},
                                           {u"size"_s, r.value(u"size").toString()}, {u"printer"_s, r.value(u"printer").toString()}});
        }
        quickRoll_ = o.value(u"last").toString();
        if (quickRolls_.isEmpty()) {
            quickStatus_ = o.isEmpty() ? tr("Couldn't ask the label utility for the label rolls (see /tmp/vt_label_utility.log on the main computer).")
                                       : tr("There are no label templates to take the label size and printer from.");
            quickStatusOk_ = false;
        }
        emit sessionChanged();
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        proc->deleteLater();
        quickLoading_ = false;
        quickStatus_ = tr("Couldn't start the label utility.");
        quickStatusOk_ = false;
        emit sessionChanged();
    });
    proc->start(labelLauncher(), {u"--quick-rolls"_s, u"--out"_s, out});
    QTimer::singleShot(kQuickLabelTimeoutMs, proc, [proc] { proc->kill(); });
    emit sessionChanged();
    return true;
}

bool PosService::quickLabelPreview(const QStringList &given, const QString &roll)
{
    if (!user())
        return fail(tr("Log in first."));
    const QStringList lines = quickLines(given);
    const QString key = quickPreviewKey(lines, roll);
    const int run = ++quickPreviewRun_;
    quickPreviewFor_ = key;
    quickPreviewError_.clear();
    if (std::ranges::all_of(lines, [](const QString &l) { return l.isEmpty(); })) {
        quickPreview_.clear();   // nothing typed: nothing to draw
        quickPreviewBusy_ = false;
        emit sessionChanged();
        return true;
    }
    if (roll.isEmpty() || !labelTemplates().contains(roll))
        return fail(tr("Choose a label roll."));
    if (!QFile::exists(labelLauncher()))
        return fail(tr("The label utility isn't installed on the main computer."));
    const QString job = quickJobFile(u"preview"_s, QJsonObject{{u"lines"_s, QJsonArray::fromStringList(lines)}, {u"roll"_s, roll}});
    if (job.isEmpty())
        return fail(tr("Couldn't hand the label to the label utility."));
    const QString png = job + u".png"_s;
    quickPreviewBusy_ = true;
    auto *proc = new QProcess(this);
    connect(proc, &QProcess::finished, this, [this, proc, run, job, png, key](int code, QProcess::ExitStatus status) {
        proc->deleteLater();
        QFile f(png);
        const bool ok = status == QProcess::NormalExit && code == 0 && f.open(QIODevice::ReadOnly);
        const QByteArray bytes = ok ? f.readAll() : QByteArray();
        f.close();
        QFile::remove(png);
        QFile::remove(job);
        if (run != quickPreviewRun_)
            return;   // something newer was typed
        quickPreviewBusy_ = false;
        quickPreviewFor_ = key;
        if (bytes.isEmpty()) {
            quickPreview_.clear();
            quickPreviewError_ = tr("Couldn't draw the label (see /tmp/vt_label_utility.log on the main computer).");
        } else {
            quickPreview_ = u"data:image/png;base64,"_s + QString::fromLatin1(bytes.toBase64());
        }
        emit sessionChanged();
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc, run, job](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        proc->deleteLater();
        QFile::remove(job);
        if (run != quickPreviewRun_)
            return;
        quickPreviewBusy_ = false;
        quickPreviewError_ = tr("Couldn't start the label utility.");
        emit sessionChanged();
    });
    proc->start(labelLauncher(), {u"--quick-preview"_s, job, u"--out"_s, png});
    QTimer::singleShot(kQuickLabelTimeoutMs, proc, [proc] { proc->kill(); });
    emit sessionChanged();
    return true;
}

bool PosService::printQuickLabel(const QStringList &given, const QString &roll, int copies)
{
    // Open to everyone, as on the main computer's label utility: anyone logged in.
    if (!user())
        return fail(tr("Log in first."));
    const QStringList lines = quickLines(given);
    if (std::ranges::all_of(lines, [](const QString &l) { return l.isEmpty(); }))
        return fail(tr("Type the label's text first."));
    if (roll.isEmpty() || !labelTemplates().contains(roll))
        return fail(tr("Choose a label roll."));
    if (!QFile::exists(labelLauncher()))
        return fail(tr("The label utility isn't installed on the main computer."));
    if (quickPrinting_)
        return fail(tr("Still printing the last label: try again in a moment."));
    const int n = std::clamp(copies, 1, kQuickLabelCopies);
    const QString job = quickJobFile(u"print"_s, QJsonObject{{u"lines"_s, QJsonArray::fromStringList(lines)}, {u"roll"_s, roll},
                                                             {u"copies"_s, n}});
    if (job.isEmpty())
        return fail(tr("Couldn't hand the label to the label utility."));
    const QString out = job + u".out"_s;
    quickPrinting_ = true;
    quickRoll_ = roll;
    quickStatus_ = tr("Printing %n label(s)…", "", n);
    quickStatusOk_ = true;
    auto *proc = new QProcess(this);
    connect(proc, &QProcess::finished, this, [this, proc, job, out](int code, QProcess::ExitStatus status) {
        proc->deleteLater();
        QFile f(out);
        const QJsonObject o = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        f.close();
        QFile::remove(out);
        QFile::remove(job);
        quickPrinting_ = false;
        quickStatusOk_ = status == QProcess::NormalExit && code == 0 && o.value(u"ok").toBool();
        if (quickStatusOk_ && !o.value(u"printer").toString().isEmpty() && o.value(u"message").toString().startsWith(u"Printed"))
            quickStatus_ = tr("Printed %1 on %2").arg(o.value(u"copies").toInt()).arg(o.value(u"printer").toString());
        else if (!o.value(u"message").toString().isEmpty())
            quickStatus_ = o.value(u"message").toString();
        else
            quickStatus_ = tr("Couldn't print (see /tmp/vt_label_utility.log on the main computer).");
        emit sessionChanged();
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc, job](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        proc->deleteLater();
        QFile::remove(job);
        quickPrinting_ = false;
        quickStatus_ = tr("Couldn't start the label utility.");
        quickStatusOk_ = false;
        emit sessionChanged();
    });
    proc->start(labelLauncher(), {u"--quick-job"_s, job, u"--out"_s, out});
    QTimer::singleShot(kQuickLabelTimeoutMs, proc, [proc] { proc->kill(); });
    emit sessionChanged();
    return true;
}

bool PosService::closeQuickLabel()
{
    ++quickPreviewRun_;
    quickPreview_.clear();
    quickPreviewFor_.clear();
    quickPreviewError_.clear();
    quickPreviewBusy_ = false;
    if (!quickPrinting_)
        quickStatus_.clear();
    emit sessionChanged();
    return true;
}

// --- waste -------------------------------------------------------------------------------

QVariantMap PosService::wasteLog() const
{
    QVariantList items;
    for (const MenuItem &m : s_->menu)
        if (!m.recipe.empty())
            items.append(QVariantMap{{u"id"_s, qs(m.id)}, {u"name"_s, qs(m.name)}});
    QVariantList ingredients;
    for (const Ingredient &g : s_->ingredients)
        ingredients.append(QVariantMap{{u"id"_s, qs(g.id)}, {u"name"_s, qs(g.name)}, {u"unit"_s, qs(g.unit)}});
    // The starting reasons, in the screen's language (a store's own as typed).
    static constexpr const char *kStarting[] = {
        QT_TR_NOOP("Dropped or spilled"), QT_TR_NOOP("Expired or spoiled"), QT_TR_NOOP("Made wrong"),
        QT_TR_NOOP("Sent back by a guest"), QT_TR_NOOP("Overcooked or burnt"),
    };
    QStringList reasons;
    for (const std::string &r : s_->settings.wasteReasons)
        reasons << (std::ranges::find(kStarting, r, [](const char *k) { return std::string(k); }) != std::end(kStarting)
                        ? tr(r.c_str()) : qs(r));
    QVariantList today;
    for (auto it = s_->waste.rbegin(); it != s_->waste.rend() && it->at >= s_->day.openedAt; ++it)
        today.append(QVariantMap{{u"when"_s, i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(it->at), u"h:mm AP"_s)},
                                 {u"what"_s, qs(it->what)},
                                 {u"qty"_s, amountText(it->qty) + (it->unit.empty() ? QString() : u" "_s + qs(it->unit))},
                                 {u"reason"_s, qs(it->reason)}, {u"by"_s, qs(it->by)}, {u"value"_s, format(it->value())}});
    return {{u"items"_s, items}, {u"ingredients"_s, ingredients}, {u"reasons"_s, reasons}, {u"today"_s, today}};
}

bool PosService::logWaste(const QVariantMap &r)
{
    // Anyone working, or a kitchen screen nobody is logged in to.
    if (user() && !require(perm::Order, tr("Logging waste")))
        return false;
    bool ok = false;
    const double qty = r.value(u"qty"_s, 1).toString().trimmed().replace(u',', u'.').toDouble(&ok);
    if (!ok || qty <= 0)
        return fail(tr("Type how much was thrown away."));
    const QString reason = r.value(u"reason"_s).toString().trimmed();
    if (reason.isEmpty())
        return fail(tr("Choose why it was thrown away."));
    Waste w;
    w.qty = qty;
    w.reason = ss(reason.left(80));
    std::map<std::string, double> use;
    if (const QString itemId = r.value(u"item"_s).toString(); !itemId.isEmpty()) {
        const MenuItem *m = findItem(itemId);
        if (!m || m->recipe.empty())
            return fail(tr("%1 has no recipe to take off the shelf (Menu Builder).").arg(m ? qs(m->name) : itemId));
        w.what = m->name;
        for (const RecipeLine &l : m->recipe)
            use[l.ingredientId] += l.quantity * qty;
    } else {
        const Ingredient *g = s_->ingredient(ss(r.value(u"ingredient"_s).toString()));
        if (!g)
            return fail(tr("Choose what was thrown away."));
        w.what = g->name;
        w.unit = g->unit;
        use[g->id] = qty;
    }
    for (const auto &[id, q] : use) {
        const auto g = std::ranges::find(s_->ingredients, id, &Ingredient::id);
        if (g == s_->ingredients.end())
            continue;
        g->onHand -= q;
        g->wasted += q;
        w.lines.push_back({g->id, g->name, g->unit, q, g->cost});
        if (s_->sink)
            s_->sink->saveIngredient(*g, int(g - s_->ingredients.begin()));
    }
    w.id = ++s_->lastWasteId;
    w.at = now();
    w.by = user() ? user()->name : ss(terminal_);
    s_->waste.push_back(w);
    std::erase_if(s_->waste, [&](const Waste &x) { return x.at < now() - 60LL * 24 * 3'600'000; });
    if (s_->sink)
        s_->sink->saveWaste(w);
    refreshSoldOut();
    ++s_->adminRevision;
    emit s_->adminChanged();
    emit notice(tr("Logged: %1 %2 (%3), %4").arg(amountText(qty), qs(w.what), reason, format(w.value())));
    return true;
}

// The Stock report's other parts: today's waste, and what to order (below par).
void PosService::stockExtras(Report &r, const ReportContext &ctx) const
{
    std::vector<const Waste *> today;
    for (const Waste &w : s_->waste)
        if (w.at >= s_->day.openedAt)
            today.push_back(&w);
    if (!today.empty()) {
        r.section("Thrown away today");
        Money total;
        for (const Waste *w : today) {
            r.line({ctx.clock(w->at) + " · " + w->what + " · " + w->reason + " · " + w->by,
                    amountText(w->qty).toStdString() + (w->unit.empty() ? "" : " " + w->unit), "", "",
                    ctx.money(-w->value())});
            total += w->value();
        }
        r.total({"All", "", "", "", ctx.money(-total)});
    }
    std::map<std::string, std::vector<const Ingredient *>> byVendor;
    for (const Ingredient &g : s_->ingredients)
        if (g.par > 0 && g.onHand < g.par)
            byVendor[g.vendor].push_back(&g);
    for (const auto &[vendor, list] : byVendor) {
        const auto v = std::ranges::find(s_->settings.vendors, vendor, &Vendor::id);
        r.section("To order: " + (v == s_->settings.vendors.end() ? std::string("(no vendor)") : v->name)
                  + " (on hand, par, order)");
        Money total;
        for (const Ingredient *g : list) {
            const double order = std::ceil(g->par - g->onHand - 1e-9);
            const Money cost = Money::fromCents(std::llround(double(g->cost.cents()) * order));
            r.line({g->name + " (" + g->unit + ")", amountText(g->onHand).toStdString(), amountText(g->par).toStdString(),
                    amountText(order).toStdString(), ctx.money(cost)});
            total += cost;
        }
        r.total({"About", "", "", "", ctx.money(total)});
    }
}

Report PosService::stockCountReport(const ReportContext &ctx) const
{
    Report r;
    r.id = "stock";
    r.title = "Stock Count";
    r.subtitle = ctx.period;
    r.columns = {"", "Should be", "Counted", "Off by", "Cost"};
    std::vector<const StockCount *> counts;
    for (const StockCount &c : s_->stockCounts)
        if (c.at >= s_->day.openedAt)
            counts.push_back(&c);
    const bool earlier = counts.empty() && !s_->stockCounts.empty();
    if (earlier)
        counts.push_back(&s_->stockCounts.back());   // none today: the latest one
    if (counts.empty()) {
        r.note("No stock counted yet (Manager -> Inventory -> Count Stock).");
        stockExtras(r, ctx);
        return r;
    }
    const auto amount = [](double v) { return amountText(v).toStdString(); };
    for (const StockCount *c : counts) {
        const QString when = earlier ? i18n::locale().toString(QDateTime::fromMSecsSinceEpoch(c->at), u"ddd M/d h:mm AP"_s)
                                     : QString::fromStdString(ctx.clock(c->at));
        r.section(when.toStdString() + " · " + c->by);
        std::vector<const StockCount::Line *> lines;
        for (const StockCount::Line &l : c->lines)
            lines.push_back(&l);
        // The biggest losses first.
        std::ranges::stable_sort(lines, [](const auto *a, const auto *b) { return a->value().cents() < b->value().cents(); });
        for (const StockCount::Line *l : lines) {
            const double off = std::round(l->off() * 100) / 100;
            r.line({l->name + " (" + l->unit + ")", amount(l->expected), amount(l->counted),
                    off == 0 ? std::string("0") : (off > 0 ? "+" : "") + amount(off), ctx.money(l->value())});
        }
        if (c->wasteValue().cents() != 0)
            r.total({"Thrown away (logged)", "", "", "", ctx.money(-c->wasteValue())});
        r.total({"Missing or extra", "", "", "", ctx.money(c->value())});
    }
    stockExtras(r, ctx);
    r.note("Should be: last count + deliveries - sales (by recipe) - waste logged + changes by hand.");
    r.note("Less than that: unlogged waste, big portions, theft, or a recipe that's off.");
    return r;
}

Report PosService::costDifferencesReport(const ReportContext &ctx) const
{
    Report r;
    r.id = "costdiffs";
    r.title = "Cost differences";
    r.subtitle = ctx.period;
    r.columns = {"Item", "System cost", "Invoice cost", "Difference"};
    bool any = false;
    for (auto it = s_->deliveries.rbegin(); it != s_->deliveries.rend(); ++it) {
        if (it->at < s_->day.openedAt)
            continue;
        bool header = false;
        for (const Delivery::Line &l : it->lines) {
            const Money diff = l.costDifference();
            if (diff.cents() == 0)
                continue;
            if (!header) {
                r.section((it->vendorName.empty() ? std::string("Delivery") : it->vendorName) + ", " + ctx.clock(it->at)
                          + (it->invoice.empty() ? std::string() : ", #" + it->invoice));
                header = true;
            }
            r.line({l.name, ctx.money(l.packs != 0 ? l.packSystemCost : l.systemCost), ctx.money(l.packs != 0 ? l.packCost : l.unitCost),
                    (diff.cents() > 0 ? "+" : "") + ctx.money(diff)});
            any = true;
        }
    }
    if (!any)
        r.note("No invoice costs differed from the system cost today.");
    r.note("Receiving never changes the system cost. Change it in the item editor (Manager -> Inventory), "
           "or let the price book sync do it.");
    return r;
}

Report PosService::purchasesReport(const ReportContext &ctx) const
{
    Report r;
    r.id = "purchases";
    r.title = "Purchases";
    r.subtitle = ctx.period;
    r.columns = {"", "Items", "Invoice", "Total"};
    std::vector<const Delivery *> today;
    for (const Delivery &d : s_->deliveries)
        if (d.at >= s_->day.openedAt)
            today.push_back(&d);
    if (today.empty()) {
        r.note("No deliveries received today (Manager -> Inventory -> Receive a Delivery).");
        return r;
    }
    std::map<std::string, Money> byVendor;
    Money total;
    for (const Delivery *d : today) {
        byVendor[d->vendorName.empty() ? "(no vendor)" : d->vendorName] += d->total();
        total += d->total();
    }
    r.section("By vendor");
    for (const auto &[vendor, amount] : byVendor)
        r.line({vendor, "", "", ctx.money(amount)});
    r.total({"Total received", "", "", ctx.money(total)});
    for (const Delivery *d : today) {
        r.section((d->vendorName.empty() ? std::string("Delivery") : d->vendorName) + ", " + ctx.clock(d->at) + ", " + d->by);
        for (const Delivery::Line &l : d->lines) {
            char qty[32];
            std::snprintf(qty, sizeof qty, "%g %s", l.qty, l.unit.c_str());
            if (l.packs != 0)   // by the bottle
                std::snprintf(qty, sizeof qty, "%g bottles", std::round(l.packs * 100) / 100);
            r.line({l.name + (l.reason.empty() ? std::string() : " (" + l.reason + ")"), qty,
                    ctx.money(l.packs != 0 ? l.packCost : l.unitCost) + " each", ctx.money(l.total())});
        }
        r.total({"Total", "", d->invoice.empty() ? "" : "#" + d->invoice, ctx.money(d->total())});
    }
    return r;
}

} // namespace vt::app
