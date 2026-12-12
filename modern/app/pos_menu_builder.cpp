// PosService: the Menu Builder (Manager -> Menu Builder). Categories (their
// order, color, meal periods and what new items in them start with), an
// item's card (name, price, category, photo, choices, what's on it), and
// what's on an item: its own group of ingredients that come on it, so No,
// Lite, Extra and on the Side work for it everywhere.

#include "app/pos_json.hh"
#include "app/pos_service.hh"
#include "app/slow_log.hh"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ranges>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

using namespace Qt::StringLiterals;
using namespace vt::core;

namespace vt::app {

namespace {

QString slugOf(const QString &text)
{
    static const QRegularExpression nonWord(u"[^a-z0-9]+"_s);
    QString s = text.toLower().normalized(QString::NormalizationForm_KD);
    s.replace(nonWord, u"-"_s);
    while (s.startsWith(u'-'))
        s.remove(0, 1);
    while (s.endsWith(u'-'))
        s.chop(1);
    return s.isEmpty() ? u"item"_s : s;
}

template <typename Taken>
std::string freeId(const QString &wanted, Taken taken)
{
    QString id = slugOf(wanted);
    for (int n = 2; taken(id.toStdString()); ++n)
        id = slugOf(wanted) + u'-' + QString::number(n);
    return id.toStdString();
}

// What's on an item: its own group.
std::string onItGroupId(const std::string &itemId)
{
    return "on-" + itemId;
}

// Its sizes (Small, Large...): its own choice group, asked first.
std::string sizeGroupId(const std::string &itemId)
{
    return "size-" + itemId;
}

// One item's own groups (what's on it, its sizes): not on the Choice Groups list.
bool isOwnGroup(const std::string &groupId)
{
    return groupId.starts_with("on-") || groupId.starts_with("size-");
}

// A list, or typed: "lettuce, tomato, onion".
QStringList strings(const QVariant &v)
{
    QStringList out;
    if (v.typeId() == QMetaType::QString) {
        for (const QString &s : v.toString().split(u',', Qt::SkipEmptyParts))
            if (!s.trimmed().isEmpty())
                out << s.trimmed();
        return out;
    }
    for (const QVariant &x : v.toList())
        if (const QString s = x.toString().trimmed(); !s.isEmpty())
            out << s;
    return out;
}

// Whether going from one menu to the other changes the price book: a retail item (on either side) or a
// Retail category added, changed or removed.
bool priceBookDiffers(const PosShared::MenuState &a, const PosShared::MenuState &b)
{
    const auto sa = categoryScopes(a.categories, a.menu), sb = categoryScopes(b.categories, b.menu);
    std::unordered_map<std::string, const MenuItem *> inB;
    for (const MenuItem &m : b.menu)
        inB.emplace(m.id, &m);
    std::unordered_set<std::string> seen;
    for (const MenuItem &m : a.menu) {
        seen.insert(m.id);
        const auto o = inB.find(m.id);
        const MenuItem *other = o == inB.end() ? nullptr : o->second;
        if ((other && *other == m) || !(inPriceBook(m, sa) || (other && inPriceBook(*other, sb))))
            continue;
        return true;
    }
    for (const MenuItem &m : b.menu)
        if (!seen.contains(m.id) && inPriceBook(m, sb))
            return true;
    const auto retail = [](const std::map<std::string, std::string> &sc, const std::string &id) {
        const auto it = sc.find(id);
        return it != sc.end() && it->second == kScopeRetail;
    };
    for (const MenuCategory &c : a.categories) {
        const auto o = std::ranges::find_if(b.categories, [&](const MenuCategory &x) { return x.id == c.id; });
        if ((o == b.categories.end() || !(*o == c)) && (retail(sa, c.id) || (o != b.categories.end() && retail(sb, c.id))))
            return true;
    }
    for (const MenuCategory &c : b.categories)
        if (std::ranges::none_of(a.categories, [&](const MenuCategory &x) { return x.id == c.id; }) && retail(sb, c.id))
            return true;
    return false;
}

} // namespace

// "11.50", "$11.50", "11,50": a price in cents; -1 if it isn't one.
qint64 priceCents(QString text, const QString &symbol)
{
    text = text.remove(symbol).trimmed();
    if (!text.contains(u'.') && text.count(u',') == 1)
        text.replace(u',', u'.');           // 3,50
    else
        text.remove(u',');                  // 1,250.00
    bool ok = false;
    const double v = text.toDouble(&ok);
    // Not "inf", "nan" or 1e300 (Qt reads them; rounding one to whole cents
    // is undefined): an amount under ten million.
    return ok && std::isfinite(v) && v >= 0 && v < 10'000'000 ? std::llround(v * 100.0) : -1;
}

PosShared::MenuState PosService::menuState() const
{
    return {s_->menu, s_->settings.menuCategories, s_->settings.modifierGroups};
}

// One Menu Builder change, as one step to undo: what it was before, kept if
// the change changed something (nested changes are part of the outer one).
PosService::MenuStep::MenuStep(PosService *pos, QString label)
    : pos_(pos), label_(std::move(label)), outer_(pos->s_->menuUndoDepth++ == 0)
{
    if (outer_)
        before_ = pos_->menuState();
}

PosService::MenuStep::~MenuStep()
{
    --pos_->s_->menuUndoDepth;
    if (!outer_)
        return;
    SlowLog::markCurrent(u"other"_s);
    const bool heard = std::exchange(pos_->s_->menuChangeHeard, false);
    PosShared::MenuState after = pos_->menuState();
    if (after == before_) {
        if (heard) {   // (settings that aren't the menu's state, a sold-out mark undone meanwhile)
            emit pos_->s_->adminChanged();
            SlowLog::markCurrent(u"refresh"_s);
        }
        return;
    }
    pos_->logMenuChanges(before_, after, label_);
    SlowLog::markCurrent(u"undo"_s);
    auto &undo = pos_->s_->menuUndo;
    undo.push_back({label_, std::move(before_), std::move(after)});
    if (undo.size() > 20)
        undo.erase(undo.begin());
    ++pos_->s_->adminRevision;
    emit pos_->s_->adminChanged();
    SlowLog::markCurrent(u"refresh"_s);
}

QString PosService::menuUndoText() const
{
    return s_->menuUndo.empty() ? QString() : s_->menuUndo.back().label;
}

bool PosService::undoMenuChange()
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    auto &undo = s_->menuUndo;
    if (undo.empty())
        return fail(tr("Nothing to undo."));
    if (!(menuState() == undo.back().after)) {
        // Changed since, elsewhere (another screen, Manager -> Menu): not over that.
        undo.clear();
        ++s_->adminRevision;
        emit s_->adminChanged();
        return fail(tr("The menu has changed since, so that can't be undone."));
    }
    if (!requirePriceBook([&] { return priceBookDiffers(undo.back().before, undo.back().after); }))
        return false;
    PosShared::MenuUndo step = std::move(undo.back());
    undo.pop_back();
    logMenuChanges(step.after, step.before, tr("Undone: %1").arg(step.label));
    // Items gone from the store's records, then every item where it was.
    for (const MenuItem &m : s_->menu)
        if (s_->sink && std::ranges::none_of(step.before.menu, [&](const MenuItem &x) { return x.id == m.id; }))
            s_->sink->deleteMenuItem(m.id);
    s_->menu = std::move(step.before.menu);
    if (s_->sink)
        for (int i = 0; i < int(s_->menu.size()); ++i)
            s_->sink->saveMenuItem(s_->menu[i], i);
    s_->settings.menuCategories = std::move(step.before.categories);
    s_->settings.modifierGroups = std::move(step.before.groups);
    settingsChanged();
    menuChanged();
    emit notice(tr("Undone: %1").arg(step.label));
    return true;
}

// For the Changes report: each item's name, price and sold out; added and
// removed items and categories; anything else as the step's name.
void PosService::logMenuChanges(const PosShared::MenuState &before, const PosShared::MenuState &after,
                                const QString &step)
{
    const QString area = tr("Menu");
    int logged = 0;
    const auto log = [&](const QString &item, const QString &field, const QString &was, const QString &is) {
        if (++logged <= 40)
            logChange(area, item, field, was, is);
    };
    // Each item found by its id (usually in the same place; else by an index: a 20,000-item price book
    // searched once for each item was 200 million compares, seconds on the Pi).
    std::unordered_map<std::string_view, const MenuItem *> beforeById, afterById;
    const auto in = [](const std::vector<MenuItem> &list, std::unordered_map<std::string_view, const MenuItem *> &index,
                       std::size_t i, const std::string &id) -> const MenuItem * {
        if (i < list.size() && list[i].id == id)
            return &list[i];
        if (index.empty())
            for (const MenuItem &x : list)
                index.emplace(x.id, &x);
        const auto it = index.find(id);
        return it == index.end() ? nullptr : it->second;
    };
    for (std::size_t i = 0; i < after.menu.size(); ++i) {
        const MenuItem &m = after.menu[i];
        const MenuItem *old = in(before.menu, beforeById, i, m.id);
        if (!old) {
            log(qs(m.name), QString(), QString(), tr("Added, %1").arg(format(m.price)));
            continue;
        }
        if (*old == m)
            continue;
        MenuItem rest = *old;
        if (old->name != m.name)
            log(qs(old->name), tr("Name"), qs(old->name), qs(m.name));
        if (old->price != m.price)
            log(qs(m.name), tr("Price"), format(old->price), format(m.price));
        if (old->available != m.available)
            log(qs(m.name), tr("Sold out"), old->available ? tr("no") : tr("yes"), m.available ? tr("no") : tr("yes"));
        rest.name = m.name;
        rest.price = m.price;
        rest.available = m.available;
        rest.soldOutToday = m.soldOutToday;
        if (!(rest == m))
            log(qs(m.name), tr("Other details"), QString(), step);
    }
    for (std::size_t i = 0; i < before.menu.size(); ++i)
        if (!in(after.menu, afterById, i, before.menu[i].id))
            log(qs(before.menu[i].name), QString(), QString(), tr("Removed"));
    for (const MenuCategory &c : after.categories) {
        const auto old = std::ranges::find(before.categories, c.id, &MenuCategory::id);
        if (old == before.categories.end())
            log(tr("Category %1").arg(qs(c.name)), QString(), QString(), tr("Added"));
        else if (old->name != c.name)
            log(tr("Category %1").arg(qs(old->name)), tr("Name"), qs(old->name), qs(c.name));
        else if (!(*old == c))
            log(tr("Category %1").arg(qs(c.name)), tr("Other details"), QString(), step);
    }
    for (const MenuCategory &c : before.categories)
        if (std::ranges::find(after.categories, c.id, &MenuCategory::id) == after.categories.end())
            log(tr("Category %1").arg(qs(c.name)), QString(), QString(), tr("Removed"));
    if (!(before.groups == after.groups))
        log(tr("Choices"), QString(), QString(), step);
    if (logged > 40)
        logChange(area, QString(), QString(), QString(), tr("%1 (and %2 more changes)").arg(step).arg(logged - 40));
}

void PosService::menuChanged()
{
    SlowLog::markCurrent(u"other"_s);
    massRememberItems();   // (Mass Updates' New items: only when the menu has more items than before)
    refreshSoldOut();
    SlowLog::markCurrent(u"sold out"_s);
    ++s_->adminRevision;
    if (s_->menuUndoDepth > 0) {   // inside a Menu Builder step: told once, when it ends (MenuStep)
        s_->menuChangeHeard = true;
        return;
    }
    emit s_->adminChanged();
    SlowLog::markCurrent(u"refresh"_s);
}

// --- categories ----------------------------------------------------------------------

bool PosService::saveCategory(const QVariantMap &record)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const MenuStep step(this, tr("Category %1").arg(record.value(u"name"_s).toString().trimmed()));
    const QString name = record.value(u"name"_s).toString().trimmed();
    if (name.isEmpty())
        return fail(tr("The category needs a name."));
    // The categories as shown (families not set up yet become set up now).
    std::vector<MenuCategory> list = s_->categories();
    const std::string id = ss(record.value(u"id"_s).toString());
    auto it = std::ranges::find_if(list, [&](const MenuCategory &c) { return !id.empty() && c.id == id; });
    for (const MenuCategory &c : list)
        if (c.id != id && QString::compare(qs(c.name), name, Qt::CaseInsensitive) == 0)
            return fail(tr("There's already a category called %1.").arg(name));
    MenuCategory c = it != list.end() ? *it : MenuCategory{};
    c.name = ss(name);
    if (c.id.empty())
        c.id = freeId(name, [&](const std::string &x) {
            return std::ranges::any_of(list, [&](const MenuCategory &o) { return o.id == x; })
                   || std::ranges::any_of(s_->menu, [&](const MenuItem &m) { return m.family == x; });
        });
    if (record.contains(u"color"_s))
        c.color = ss(record.value(u"color"_s).toString());
    if (record.contains(u"periods"_s)) {
        c.periods.clear();
        for (const QString &p : strings(record.value(u"periods"_s))) {
            if (std::ranges::none_of(s_->settings.mealPeriods, [&](const MealPeriod &m) { return qs(m.id) == p; }))
                return fail(tr("There is no meal period '%1'.").arg(p));
            c.periods.push_back(ss(p));
        }
        // Every meal period: all day.
        if (c.periods.size() == s_->settings.mealPeriods.size())
            c.periods.clear();
    }
    if (record.contains(u"printer"_s))
        c.printer = ss(record.value(u"printer"_s).toString());
    if (record.contains(u"station"_s))
        c.station = ss(record.value(u"station"_s).toString());
    if (record.contains(u"taxClass"_s))
        c.taxClass = ss(record.value(u"taxClass"_s).toString());
    if (record.contains(u"group"_s))
        c.group = ss(record.value(u"group"_s).toString().trimmed());
    if (record.contains(u"retailOnly"_s))
        c.retailOnly = record.value(u"retailOnly"_s).toBool();
    // Its kind (Menu Builder's modes, owner 2026-11-23): retail is sold on the Retail screen only,
    // hospitality on the menus; an event category either way. Moved to another kind, its items' marks
    // (isRetail / isEvent) change with it (Menu Builder asks first).
    std::string movedTo;
    if (record.contains(u"scope"_s)) {
        const std::string scope = ss(record.value(u"scope"_s).toString().trimmed().toLower());
        if (!scope.empty() && !validScope(scope))
            return fail(tr("A category is Retail, Hospitality or Event."));
        const auto scopes = categoryScopes(list, s_->menu);   // as it was (a new one: none)
        const auto known = scopes.find(c.id);
        const std::string was = known != scopes.end() ? known->second : std::string();
        c.scope = scope;
        if (!scope.empty() && !was.empty() && scope != was)
            movedTo = scope;
    } else if (record.contains(u"retailOnly"_s) && (c.scope == kScopeRetail || c.scope == kScopeHospitality)) {
        c.scope = c.retailOnly ? kScopeRetail : kScopeHospitality;   // the switch, from older screens
    }
    if (c.scope == kScopeRetail)
        c.retailOnly = true;
    else if (c.scope == kScopeHospitality)
        c.retailOnly = false;
    // A Retail category (before or after): the price book's.
    if (!requirePriceBook([&] {
            return (it != list.end() && priceBookCategory(c.id)) || categoryScope(c) == kScopeRetail;
        }))
        return false;
    if (record.contains(u"buttonSize"_s)) {
        const QString size = record.value(u"buttonSize"_s).toString();
        if (!QStringList{QString(), u"small"_s, u"medium"_s, u"large"_s}.contains(size))
            return fail(tr("Button size is small, medium or large."));
        c.buttonSize = ss(size);
    }
    if (record.contains(u"photos"_s))
        c.photos = record.value(u"photos"_s).toBool();
    if (record.contains(u"hidePrice"_s))
        c.hidePrice = record.value(u"hidePrice"_s).toBool();
    if (record.contains(u"shades"_s))
        c.shades = record.value(u"shades"_s).toBool();
    if (record.contains(u"preferential"_s))
        c.preferential = record.value(u"preferential"_s).toBool();
    // No discounts for the whole category: on (or off) for every item in it.
    if (record.contains(u"noDiscount"_s)) {
        const bool was = c.noDiscount;
        c.noDiscount = record.value(u"noDiscount"_s).toBool();
        if (c.noDiscount != was)
            for (int i = 0; i < int(s_->menu.size()); ++i) {
                MenuItem &m = s_->menu[i];
                if (m.family != c.id || m.noDiscount == c.noDiscount)
                    continue;
                m.noDiscount = c.noDiscount;
                if (s_->sink)
                    s_->sink->saveMenuItem(m, i);
            }
    }
    if (it != list.end())
        *it = c;
    else
        list.push_back(c);
    // (Last: nothing above can still refuse the save.)
    int moved = 0;
    if (!movedTo.empty()) {
        for (int i = 0; i < int(s_->menu.size()); ++i) {
            MenuItem &m = s_->menu[i];
            if (m.family != c.id || m.isModifier || !applyScope(m, movedTo))
                continue;
            ++moved;
            if (s_->sink)
                s_->sink->saveMenuItem(m, i);
        }
    }
    s_->settings.menuCategories = list;
    settingsChanged();
    menuChanged();
    emit notice(moved ? tr("Saved; %n item(s) moved with it", "", moved) : tr("Saved"));
    return true;
}

// Colors…: every category's color at once ({id: "#rrggbb"}); one Undo step.
bool PosService::setCategoryColors(const QVariantMap &colors)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    static const QRegularExpression hex(u"^#[0-9a-fA-F]{6}$"_s);
    std::vector<MenuCategory> list = s_->categories();
    for (auto c = colors.begin(); c != colors.end(); ++c) {
        if (!hex.match(c.value().toString()).hasMatch())
            return fail(tr("That isn't a color."));
        if (std::ranges::none_of(list, [&](const MenuCategory &x) { return qs(x.id) == c.key(); }))
            return fail(tr("There is no category '%1'.").arg(c.key()));
    }
    if (!requirePriceBook([&] {
            const auto scopes = scopesNow();
            return std::ranges::any_of(list, [&](const MenuCategory &c) {
                const auto sc = scopes.find(c.id);
                return colors.contains(qs(c.id)) && sc != scopes.end() && sc->second == kScopeRetail
                       && colors.value(qs(c.id)).toString().toLower() != qs(c.color);
            });
        }))
        return false;
    const MenuStep step(this, tr("Category colors"));
    for (MenuCategory &c : list)
        if (colors.contains(qs(c.id)))
            c.color = ss(colors.value(qs(c.id)).toString().toLower());
    s_->settings.menuCategories = list;
    settingsChanged();
    menuChanged();
    emit notice(tr("Saved"));
    return true;
}

bool PosService::moveCategory(const QString &id, int by)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    SlowLog slow(u"move"_s, u"move category '%1'"_s.arg(id));   // (HCA 2026-11-26: the arrow keys seemed dead)
    const MenuStep step(this, tr("Move a category"));
    slow.mark(u"undo"_s);
    std::vector<MenuCategory> list = s_->categories();
    const auto it = std::ranges::find_if(list, [&](const MenuCategory &c) { return qs(c.id) == id; });
    if (it == list.end())
        return fail(tr("That category is gone."));
    const int from = int(it - list.begin());
    const int to = std::clamp(from + (by > 0 ? 1 : -1), 0, int(list.size()) - 1);
    if (to == from)
        return true;
    std::swap(list[from], list[to]);
    s_->settings.menuCategories = list;
    settingsChanged();
    slow.mark(u"store"_s);
    menuChanged();
    return true;
}

bool PosService::moveCategoryTo(const QString &id, int position)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    SlowLog slow(u"move"_s, u"move category '%1'"_s.arg(id));   // (HCA 2026-11-26: the arrow keys seemed dead)
    const MenuStep step(this, tr("Move a category"));
    slow.mark(u"undo"_s);
    std::vector<MenuCategory> list = s_->categories();
    const auto it = std::ranges::find_if(list, [&](const MenuCategory &c) { return qs(c.id) == id; });
    if (it == list.end())
        return fail(tr("That category is gone."));
    MenuCategory c = *it;
    list.erase(it);
    list.insert(list.begin() + std::clamp(position, 0, int(list.size())), c);
    s_->settings.menuCategories = list;
    settingsChanged();
    slow.mark(u"store"_s);
    menuChanged();
    return true;
}

// Its place among its category's items (dragged in the Menu Builder): the
// category's items trade the places they have in the menu.
bool PosService::moveMenuItemTo(const QString &id, int position)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const MenuStep step(this, tr("Move an item"));
    auto &menu = s_->menu;
    const auto it = std::ranges::find_if(menu, [&](const MenuItem &m) { return qs(m.id) == id; });
    if (it == menu.end())
        return fail(tr("'%1' is not on the menu.").arg(id));
    if (!requirePriceBook([&] { return priceBookItem(*it); }))
        return false;
    const std::string family = it->family;
    std::vector<int> places;
    std::vector<MenuItem> items;
    for (int i = 0; i < int(menu.size()); ++i)
        if (menu[i].family == family && !menu[i].isModifier) {
            places.push_back(i);
            items.push_back(menu[i]);
        }
    const auto from = std::ranges::find_if(items, [&](const MenuItem &m) { return qs(m.id) == id; });
    if (from == items.end())
        return fail(tr("'%1' is not on the menu.").arg(id));   // a choice, not an item
    MenuItem moved = *from;
    items.erase(from);
    items.insert(items.begin() + std::clamp(position, 0, int(items.size())), moved);
    for (std::size_t k = 0; k < places.size(); ++k) {
        if (menu[places[k]].id == items[k].id)
            continue;
        menu[places[k]] = items[k];
        if (s_->sink)
            s_->sink->saveMenuItem(menu[places[k]], places[k]);
    }
    menuChanged();
    return true;
}

bool PosService::deleteCategory(const QString &id)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const MenuStep step(this, tr("Remove a category"));
    const auto items = std::ranges::count_if(s_->menu, [&](const MenuItem &m) { return qs(m.family) == id && !m.isModifier; });
    if (items > 0)
        return fail(tr("Move or remove its %n item(s) first.", nullptr, int(items)));
    if (!requirePriceBook([&] { return priceBookCategory(ss(id)); }))
        return false;
    std::vector<MenuCategory> list = s_->categories();
    std::erase_if(list, [&](const MenuCategory &c) { return qs(c.id) == id; });
    s_->settings.menuCategories = list;
    // Screens that started orders on it: the meal's categories again.
    for (TerminalConfig &t : s_->settings.terminals)
        if (qs(t.startCategory) == id)
            t.startCategory.clear();
    settingsChanged();
    menuChanged();
    emit notice(tr("Category removed"));
    return true;
}

// --- ready to go? ----------------------------------------------------------------------

QVariantList PosService::menuProblems() const
{
    QVariantList out;
    const auto problem = [&](const QString &text, const QString &item = {}, const QString &group = {},
                             const QString &category = {}, bool serious = true) {
        out.append(QVariantMap{{u"text"_s, text}, {u"item"_s, item}, {u"group"_s, group}, {u"category"_s, category},
                               {u"serious"_s, serious}});
    };
    const std::vector<MenuCategory> categories = s_->categories();
    QHash<QString, QString> seen;   // name, lower case -> the first item's id
    // Kitchen tickets for a printer that isn't set up print in the kitchen,
    // or nowhere without one (a store with no printers at all uses screens).
    QMap<QString, QStringList> unrouted;
    QHash<QString, QString> firstOf;
    // A price book's departments (Retail screen only): the same name twice is a merge to review, not a
    // menu problem (scans find the exact UPC), and $0.00 items are counted, not listed one by one.
    std::unordered_set<std::string> retail;
    for (const MenuCategory &c : categories)
        if (c.retailOnly)
            retail.insert(c.id);
    int retailSameName = 0, retailNoPrice = 0;
    for (const MenuItem &m : s_->menu) {
        if (m.isModifier)
            continue;
        const QString id = qs(m.id), name = qs(m.name);
        if (retail.contains(m.family)) {
            retailNoPrice += m.price.cents() == 0 && !m.byWeight ? 1 : 0;
            if (const QString key = name.toLower(); seen.contains(key))
                ++retailSameName;
            else
                seen.insert(key, id);
            continue;
        }
        if (m.price.cents() == 0 && !m.byWeight)
            problem(tr("%1 has no price.").arg(name), id, {}, {}, false);
        if (m.family.empty())
            problem(tr("%1 is in no category, so it's on no menu screen.").arg(name), id);
        for (const std::string &g : m.modifierGroups)
            if (!s_->settings.modifierGroup(g))
                problem(tr("%1 asks for a choice group that's gone.").arg(name), id);
        if (!m.printer.empty() && !s_->settings.printer(m.printer) && !s_->settings.printers.empty())
            unrouted[qs(m.printer)] << name;
        if (unrouted.contains(qs(m.printer)) && !firstOf.contains(qs(m.printer)))
            firstOf.insert(qs(m.printer), id);
        if (const QString key = name.toLower(); seen.contains(key))
            problem(tr("There are two %1: the screens can't tell them apart.").arg(name), id);
        else
            seen.insert(key, id);
    }
    if (retailNoPrice > 0)
        problem(tr("Retail price book: %n item(s) at $0.00 (they ring up free until priced).", nullptr, retailNoPrice), {}, {}, {}, false);
    if (retailSameName > 0)
        problem(tr("Retail price book: %n item(s) have the same name as another (possible duplicates to review; scans still find each by its UPC).",
                   nullptr, retailSameName), {}, {}, {}, false);
    const bool kitchen = s_->settings.printer("kitchen");
    for (auto it = unrouted.cbegin(); it != unrouted.cend(); ++it) {
        QStringList names = it.value();
        const int n = int(names.size());
        if (n > 3)
            names = names.mid(0, 3) << tr("%n more", nullptr, n - 3);
        if (kitchen)
            problem(tr("%n item(s) go to the printer %1, which isn't set up, so they print in the kitchen: %2", nullptr, n)
                        .arg(it.key(), names.join(u", "_s)), firstOf.value(it.key()), {}, {}, false);
        else
            problem(tr("%n item(s) go to the printer %1, which isn't set up, and there's no kitchen printer: their tickets print nowhere: %2", nullptr, n)
                        .arg(it.key(), names.join(u", "_s)), firstOf.value(it.key()));
    }
    for (const ModifierGroup &g : s_->settings.modifierGroups) {
        if (isOwnGroup(g.id))
            continue;
        if (g.options.empty())
            problem(tr("The choice group %1 has no options.").arg(qs(g.name)), {}, qs(g.id));
        else if (g.min > int(g.options.size()))
            problem(tr("%1 asks for %2 choices but has only %3 options.").arg(qs(g.name)).arg(g.min).arg(g.options.size()),
                    {}, qs(g.id));
    }
    for (const MenuCategory &c : categories) {
        for (const std::string &p : c.periods)
            if (std::ranges::none_of(s_->settings.mealPeriods, [&](const MealPeriod &x) { return x.id == p; }))
                problem(tr("%1 is on a meal period that isn't set up (%2).").arg(qs(c.name), qs(p)), {}, {}, qs(c.id));
        if (std::ranges::none_of(s_->menu, [&](const MenuItem &m) { return m.family == c.id && !m.isModifier; }))
            problem(tr("%1 has no items yet.").arg(qs(c.name)), {}, {}, qs(c.id), false);
    }
    return out;
}

// --- choice groups ---------------------------------------------------------------------

bool PosService::saveChoiceGroup(const QVariantMap &record)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const MenuStep step(this, tr("Choice group %1").arg(record.value(u"name"_s).toString().trimmed()));
    const QString name = record.value(u"name"_s).toString().trimmed();
    if (name.isEmpty())
        return fail(tr("The choice group needs a name."));
    auto &list = s_->settings.modifierGroups;
    const std::string id = ss(record.value(u"id"_s).toString());
    auto it = std::ranges::find_if(list, [&](const ModifierGroup &g) { return !id.empty() && g.id == id; });
    ModifierGroup g = it != list.end() ? *it : ModifierGroup{};
    g.name = ss(name);
    g.min = std::max(0, record.value(u"min"_s).toInt());
    g.max = std::max(0, record.value(u"max"_s).toInt());
    if (g.max > 0 && g.min > g.max)
        return fail(tr("It can't require more choices than it allows."));
    g.askHow = record.value(u"askHow"_s).toBool();
    std::vector<ModifierOption> options;
    for (const QVariant &v : record.value(u"options"_s).toList()) {
        const QVariantMap o = v.toMap();
        const QString optName = o.value(u"name"_s).toString().trimmed();
        if (optName.isEmpty())
            continue;   // a row left empty
        const QString priceText = o.value(u"price"_s).toString().remove(qs(s_->settings.currencySymbol)).trimmed();
        const qint64 price = priceText.isEmpty() ? 0 : priceCents(priceText, {});
        if (price < 0)
            return fail(tr("%1: type its price, like 1.50 (or leave it empty).").arg(optName));
        if (std::ranges::any_of(options, [&](const ModifierOption &x) { return QString::compare(qs(x.name), optName, Qt::CaseInsensitive) == 0; }))
            return fail(tr("%1 is in it twice.").arg(optName));
        // Kept: what the Menu Builder doesn't show (a combo's menu item).
        ModifierOption opt;
        if (it != list.end())
            if (const auto old = std::ranges::find_if(it->options, [&](const ModifierOption &x) { return qs(x.name) == optName; });
                old != it->options.end())
                opt = *old;
        opt.name = ss(optName);
        opt.price = Money::fromCents(price);
        opt.included = o.value(u"included"_s).toBool();
        if (o.contains(u"kitchenName"_s))
            opt.kitchenName = ss(o.value(u"kitchenName"_s).toString().trimmed());
        // By size: {"Large": "1.50"}; empty: its price on that size too.
        if (o.contains(u"sizePrices"_s)) {
            opt.sizePrices.clear();
            const QVariantMap sizes = o.value(u"sizePrices"_s).toMap();
            for (auto s = sizes.begin(); s != sizes.end(); ++s) {
                const QString text = s.value().toString().trimmed();
                if (text.isEmpty())
                    continue;
                const qint64 cents = priceCents(text, qs(s_->settings.currencySymbol));
                if (cents < 0)
                    return fail(tr("%1 on a %2: type its price, like 1.50 (or leave it empty).").arg(optName, s.key()));
                opt.sizePrices[ss(s.key().toLower())] = Money::fromCents(cents);
            }
        }
        options.push_back(std::move(opt));
    }
    if (options.empty())
        return fail(tr("Add its options."));
    if (g.min > int(options.size()))
        return fail(tr("It requires more choices than it has options."));
    g.options = std::move(options);
    if (it != list.end()) {
        *it = g;
    } else {
        g.id = freeId(name, [&](const std::string &x) {
            return std::ranges::any_of(list, [&](const ModifierGroup &o) { return o.id == x; });
        });
        list.push_back(g);
    }
    settingsChanged();
    menuChanged();
    emit notice(tr("Saved"));
    return true;
}

bool PosService::deleteChoiceGroup(const QString &id)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const MenuStep step(this, tr("Remove a choice group"));
    auto &list = s_->settings.modifierGroups;
    if (std::erase_if(list, [&](const ModifierGroup &g) { return qs(g.id) == id; }) == 0)
        return fail(tr("That choice group is gone."));
    // Items stop asking for it.
    for (int i = 0; i < int(s_->menu.size()); ++i) {
        MenuItem &m = s_->menu[i];
        if (std::erase(m.modifierGroups, ss(id)) > 0 && s_->sink)
            s_->sink->saveMenuItem(m, i);
    }
    settingsChanged();
    menuChanged();
    emit notice(tr("Choice group removed"));
    return true;
}

// --- an item's card ------------------------------------------------------------------

bool PosService::saveMenuItemCard(const QVariantMap &card)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    // Timed (owner 2026-11-26: 5-15 s at HCA): over 500 ms, one "slow: save item ..." line in the log.
    SlowLog slow(u"save"_s, u"save item '%1'"_s.arg(card.value(u"name"_s).toString().trimmed()));
    const MenuStep step(this, card.value(u"name"_s).toString().trimmed());
    slow.mark(u"undo"_s);
    const QString name = card.value(u"name"_s).toString().trimmed();
    if (name.isEmpty())
        return fail(tr("The item needs a name."));
    // Sizes on the card (the quick card): checked first, put on once it's saved.
    std::optional<std::vector<std::pair<QString, qint64>>> sizes;
    if (card.contains(u"sizes"_s) && !(sizes = sizeList(card.value(u"sizes"_s).toList())))
        return false;
    const bool sized = sizes && !sizes->empty();
    const qint64 price = priceCents(card.value(u"price"_s).toString(), qs(s_->settings.currencySymbol));
    if (card.contains(u"price"_s) && price < 0 && !sized)
        return fail(tr("Type the price, like 11.50."));
    const std::string id = ss(card.value(u"id"_s).toString());
    auto &menu = s_->menu;
    auto it = std::ranges::find_if(menu, [&](const MenuItem &m) { return !id.empty() && m.id == id; });
    const bool adding = it == menu.end();
    for (const MenuItem &m : menu)
        if (m.id != id && !m.isModifier && QString::compare(qs(m.name), name, Qt::CaseInsensitive) == 0)
            return fail(tr("%1 is already on the menu.").arg(name));
    const std::string family = card.contains(u"family"_s) ? ss(card.value(u"family"_s).toString())
                                                         : (adding ? std::string() : it->family);
    if (family.empty())
        return fail(tr("Choose its category."));
    const std::vector<MenuCategory> categories = s_->categories();
    const auto category = std::ranges::find_if(categories, [&](const MenuCategory &c) { return c.id == family; });
    if (category == categories.end())
        return fail(tr("There is no category '%1'.").arg(qs(family)));
    // The retail price book (an admin's): a retail item before or after this change, unless all it
    // changes is Sold Out / For Sale (a store's daily business, a manager's as before).
    {
        static const QSet<QString> dailyOnly{u"id"_s, u"name"_s, u"available"_s};
        bool onlyAvailable = !adding && qs(it->name) == name;
        for (auto k = card.begin(); onlyAvailable && k != card.end(); ++k)
            onlyAvailable = dailyOnly.contains(k.key());
        if (!onlyAvailable && !requirePriceBook([&] {
                if (!adding && priceBookItem(*it))
                    return true;
                const bool event = card.contains(u"isEvent"_s) ? card.value(u"isEvent"_s).toBool() : !adding && itemIsEvent(*it);
                if (event)
                    return false;
                if (card.contains(u"isRetail"_s) ? card.value(u"isRetail"_s).toBool()
                                                 : (!adding && itemIsRetail(*it)))
                    return true;
                if (!card.value(u"parentUpc"_s).toString().trimmed().isEmpty()
                    || card.value(u"taxClass"_s).toString() == u"merchandise"_s)
                    return true;
                return priceBookCategory(family);
            }))
            return false;
    }
    const PriceBookGrant priceBookAsked(this);   // (its sizes, below, don't ask again)
    // A single in a box or carton (Add Item -> Single in a box, owner 2026-11-24): its box is an item here,
    // and how many come in the box is 1 or more.
    {
        const QString parentUpc = card.value(u"parentUpc"_s).toString().trimmed();
        const bool child = card.value(u"child"_s).toBool();
        QString had;
        if (!adding)
            for (const RecipeLine &rl : it->recipe)
                if (rl.ingredientId.starts_with("__parent__:"))
                    had = qs(rl.ingredientId.substr(11));
        if (child && parentUpc.isEmpty())
            return fail(tr("A single needs its box: scan or type the box's UPC."));
        if (!parentUpc.isEmpty() && (child || parentUpc != had)) {
            const bool found = std::ranges::any_of(menu, [&](const MenuItem &m) {
                return m.id != id && std::ranges::find(m.barcodes, ss(parentUpc)) != m.barcodes.end();
            });
            if (!found)
                return fail(tr("No item has the box's UPC %1. Add the box first.").arg(parentUpc));
        }
        if (!parentUpc.isEmpty() && card.contains(u"packSize"_s)) {
            const QString t = card.value(u"packSize"_s).toString().trimmed();
            bool ok = false;
            const int n = t.toInt(&ok);
            if ((child || !t.isEmpty()) && (!ok || n < 1))
                return fail(tr("Type how many singles come in the box (1 or more)."));
        }
    }

    MenuItem item = adding ? MenuItem{} : *it;
    if (adding) {
        // What its category's items start with.
        item.id = freeId(name, [&](const std::string &x) {
            return std::ranges::any_of(menu, [&](const MenuItem &m) { return m.id == x; });
        });
        item.printer = category->printer.empty() ? "kitchen" : category->printer;
        item.station = category->station;
        item.taxClass = taxClassFromString(category->taxClass.empty() ? "food" : category->taxClass);
        item.available = true;
    } else if (item.family != family) {
        // Moved to another category: its kitchen and tax come along only if
        // they were the old category's.
        const auto old = std::ranges::find_if(categories, [&](const MenuCategory &c) { return c.id == item.family; });
        if (old != categories.end()) {
            if (item.printer == (old->printer.empty() ? "kitchen" : old->printer) && !category->printer.empty())
                item.printer = category->printer;
            if (item.station == old->station)
                item.station = category->station;
        }
    }
    item.name = ss(name);
    item.family = family;
    if (card.contains(u"price"_s) && price >= 0)
        item.price = Money::fromCents(price);
    if (card.contains(u"image"_s)) {
        if (!isPictureRef(card.value(u"image"_s).toString()))
            return fail(tr("Pictures come from the store's pictures (or a picture file on the store's computer)."));
        item.image = ss(card.value(u"image"_s).toString());
    }
    if (card.contains(u"description"_s))
        item.description = ss(card.value(u"description"_s).toString().trimmed());
    if (card.contains(u"available"_s) && card.value(u"available"_s).toBool() != item.available) {
        item.available = card.value(u"available"_s).toBool();
        item.soldOutToday = false;   // decided here: until changed here
    }
    if (card.contains(u"kioskHide"_s))
        item.kioskHide = card.value(u"kioskHide"_s).toBool();
    if (card.contains(u"noDiscount"_s))   // never discounted or comped (cigarettes at the state minimum)
        item.noDiscount = card.value(u"noDiscount"_s).toBool();
    if (card.contains(u"favorite"_s))
        item.favorite = card.value(u"favorite"_s).toBool();
    if (card.contains(u"allergens"_s)) {
        const QStringList wanted = strings(card.value(u"allergens"_s));
        item.allergens.clear();
        for (const std::string &a : allergenIds())
            if (wanted.contains(qs(a)))
                item.allergens.push_back(a);
    }
    if (card.contains(u"taxClass"_s))
        item.taxClass = taxClassFromString(ss(card.value(u"taxClass"_s).toString()));
    if (card.contains(u"manufacturer"_s))
        item.manufacturer = ss(card.value(u"manufacturer"_s).toString().trimmed());
    // Tobacco scan data (core/scan_data.hh): maker, product type, how it's sold and its consumer units.
    const auto scanCode = [&](const QString &key, const std::vector<std::string> &known, std::string &into) {
        if (!card.contains(key))
            return true;
        const std::string v = ss(card.value(key).toString().trimmed().toLower());
        if (!v.empty() && std::ranges::find(known, v) == known.end())
            return false;
        into = v;
        return true;
    };
    static const std::vector<std::string> scanUoms{"pack", "carton", "roll", "can", "each", "box"};
    if (!scanCode(u"scanMaker"_s, core::scandata::makers(), item.scanMaker)
        || !scanCode(u"scanCategory"_s, core::scandata::categories(), item.scanCategory)
        || !scanCode(u"scanUom"_s, scanUoms, item.scanUom))
        return fail(tr("Choose the scan data maker, type and how it's sold from the lists."));
    if (card.contains(u"scanUnits"_s)) {
        const QString t = card.value(u"scanUnits"_s).toString().trimmed();
        bool ok = t.isEmpty();
        const int n = ok ? 0 : t.toInt(&ok);
        if (!ok || n < 0 || n > 999)
            return fail(tr("Consumer units: a whole number (10 for a carton), or leave it empty."));
        item.scanUnits = n;
    }
    if (card.contains(u"productGroup"_s))
        item.productGroup = ss(card.value(u"productGroup"_s).toString().trimmed());
    if (card.contains(u"subGroup"_s))
        item.subGroup = ss(card.value(u"subGroup"_s).toString().trimmed());
    // A cigar's size: length (6 1/8, 6.125, 6⅛, 6+) and ring gauges.
    if (card.contains(u"length"_s)) {
        const double len = cigarLengthFrom(card.value(u"length"_s).toString());
        if (len < 0)
            return fail(tr("Type the length in inches, like 6 1/8 or 6.125, or leave it empty."));
        item.length = len;
    }
    for (const auto &[key, field] : {std::pair{u"ringGauge"_s, &MenuItem::ringGauge}, {u"ringGauge2"_s, &MenuItem::ringGauge2}})
        if (card.contains(key)) {
            const QString t = card.value(key).toString().trimmed();
            bool ok = t.isEmpty();
            const int rg = t.isEmpty() ? 0 : t.toInt(&ok);
            if (!ok || rg < 0 || rg > 200)
                return fail(tr("The ring gauge is a whole number, like 52, or empty."));
            item.*field = rg;
        }
    if (card.contains(u"printer"_s))
        item.printer = ss(card.value(u"printer"_s).toString());
    if (card.contains(u"station"_s))
        item.station = ss(card.value(u"station"_s).toString());
    if (card.contains(u"kitchenName"_s))
        item.kitchenName = ss(card.value(u"kitchenName"_s).toString().trimmed());
    if (card.contains(u"section"_s))
        item.section = ss(card.value(u"section"_s).toString().simplified());
    if (card.contains(u"breakBefore"_s)) {
        const QString b = card.value(u"breakBefore"_s).toString();
        if (!QStringList{QString(), u"space"_s, u"row"_s}.contains(b))
            return fail(tr("Before an item: nothing, a space or a new row."));
        item.breakBefore = ss(b);
    }
    if (card.contains(u"buttonColor"_s))
        item.buttonColor = ss(card.value(u"buttonColor"_s).toString().trimmed());
    if (card.contains(u"prepMinutes"_s)) {
        const QString t = card.value(u"prepMinutes"_s).toString().trimmed();
        bool ok = t.isEmpty();
        const int minutes = ok ? 0 : t.toInt(&ok);
        if (!ok || minutes < 0 || minutes > 240)
            return fail(tr("Kitchen time is minutes, like 12 (or empty)."));
        item.prepMinutes = minutes;
    }
    if (card.contains(u"number"_s)) {
        const QString plu = card.value(u"number"_s).toString().trimmed();
        if (!plu.isEmpty()) {
            if (plu.size() > 6 || !std::ranges::all_of(plu, [](QChar c) { return c.isDigit(); }))
                return fail(tr("The number is digits only (up to 6), like 104."));
            const std::string number = ss(plu);   // (compared as stored: no conversion per item)
            for (const MenuItem &m : menu)
                if (m.id != item.id && m.number == number)
                    return fail(tr("%1 already has number %2.").arg(qs(m.name), plu));
        }
        item.number = ss(plu);
    }
    if (card.contains(u"barcodes"_s) || card.contains(u"upc"_s) || card.contains(u"altupc"_s)) {
        QString rawCodes = card.value(u"barcodes"_s).toString();
        if (card.contains(u"upc"_s) || card.contains(u"altupc"_s))
            rawCodes = card.value(u"upc"_s).toString() + u", "_s + card.value(u"altupc"_s).toString();
        const QStringList codes = barcodeList(rawCodes);
        if (const QString problem = barcodeProblem(codes, item.id); !problem.isEmpty())
            return fail(problem);
        item.barcodes.clear();
        for (const QString &c : codes)
            item.barcodes.push_back(ss(c));
    }
    // A drink's ABV (%) and pour (oz), kept in its recipe as __abv__ / __pour_oz__ (no stock taken).
    for (const auto &[key, tag, top] : {std::tuple{u"abv"_s, kAbvTag, 100.0}, {u"pourOz"_s, kPourOzTag, 1000.0}})
        if (card.contains(key)) {
            QString t = card.value(key).toString().trimmed();
            t.remove(u'%');
            if (t.endsWith(u"oz"_s, Qt::CaseInsensitive))
                t.chop(2);
            t = t.trimmed();
            bool ok = t.isEmpty();
            const double v = t.isEmpty() ? 0.0 : t.toDouble(&ok);
            if (!ok || !std::isfinite(v) || v < 0 || v > top)
                return fail(key == u"abv"_s ? tr("Type the ABV as a percent, like 5 or 40, or leave it empty.")
                                            : tr("Type the pour in ounces, like 1.25 or 12, or leave it empty."));
            setRecipeValue(item, tag, v);
        }
    // Retail POS Cost & Parent/Child (Box/Carton <-> Pack/Single) relationship stored in item.recipe
    if (card.contains(u"isEvent"_s)) {
        std::erase_if(item.recipe, [](const RecipeLine &rl) { return rl.ingredientId == "__event__"; });
        item.recipe.push_back({"__event__", card.value(u"isEvent"_s).toBool() ? 1.0 : 0.0});
    }
    if (card.contains(u"isRetail"_s)) {
        std::erase_if(item.recipe, [](const RecipeLine &rl) { return rl.ingredientId == "__retail__"; });
        item.recipe.push_back({"__retail__", card.value(u"isRetail"_s).toBool() ? 1.0 : 0.0});
    }
    if (card.contains(u"cost"_s) || card.contains(u"parentUpc"_s) || card.contains(u"packSize"_s)) {
        std::erase_if(item.recipe, [](const RecipeLine &rl) {
            return rl.ingredientId == "__cost__" || rl.ingredientId.starts_with("__parent__:");
        });
        double myCost = 0.0;
        const QString costStr = card.value(u"cost"_s).toString().trimmed();
        if (!costStr.isEmpty()) {
            bool ok = false;
            const double v = costStr.toDouble(&ok);
            if (!ok || v < 0.0)
                return fail(tr("Type a valid unit cost, like 8.50, or leave it empty."));
            myCost = v;
        }
        const QString parentUpc = card.value(u"parentUpc"_s).toString().trimmed();
        const int packSz = std::max(1, card.value(u"packSize"_s).toString().trimmed().toInt());
        if (!parentUpc.isEmpty()) {
            item.recipe.push_back({"__parent__:" + ss(parentUpc), double(packSz)});
            // If child cost was left 0 or blank, auto-compute from Parent UPC cost / packSize
            if (myCost <= 0.0) {
                for (const MenuItem &pm : menu) {
                    if (std::ranges::find(pm.barcodes, ss(parentUpc)) != pm.barcodes.end()) {
                        for (const RecipeLine &prl : pm.recipe) {
                            if (prl.ingredientId == "__cost__" && prl.quantity > 0.0) {
                                myCost = std::round((prl.quantity / double(packSz)) * 100.0) / 100.0;
                                break;
                            }
                        }
                        break;
                    }
                }
            }
        }
        if (myCost > 0.0)
            item.recipe.push_back({"__cost__", myCost});

        // CASCADE UPDATE: If this item is a Parent (has a UPC and a cost > 0), auto-update all Child subunits!
        const std::string myPrimaryUpc = item.barcodes.empty() ? std::string() : item.barcodes.front();
        if (!myPrimaryUpc.empty() && myCost > 0.0) {
            const std::string parentTag = "__parent__:" + myPrimaryUpc;
            for (MenuItem &child : menu) {
                if (child.id == item.id)
                    continue;
                for (const RecipeLine &crl : child.recipe) {
                    if (crl.ingredientId == parentTag) {
                        const double div = std::max(1.0, crl.quantity);
                        const double subCost = std::round((myCost / div) * 100.0) / 100.0;
                        const std::vector<RecipeLine> was = child.recipe;
                        std::erase_if(child.recipe, [](const RecipeLine &r) { return r.ingredientId == "__cost__"; });
                        child.recipe.push_back({"__cost__", subCost});
                        // (Kept in the store's records too: only in memory, it was lost at the next start.)
                        if (s_->sink && !(child.recipe == was))
                            s_->sink->saveMenuItem(child, int(&child - menu.data()));
                        break;
                    }
                }
            }
        }
    }
    // A single's units for its family's on hand ("box" / "ea"; empty: the defaults; pos_retail_stock.cpp).
    if (card.contains(u"parentUnit"_s) || card.contains(u"singleUnit"_s)) {
        std::erase_if(item.recipe, [](const RecipeLine &rl) { return rl.ingredientId.starts_with("__units__:"); });
        const auto unit = [&](const QString &key) {
            QString u = card.value(key).toString().trimmed().left(8);
            u.remove(u'/');
            return u;
        };
        const QString a = unit(u"parentUnit"_s), b = unit(u"singleUnit"_s);
        if (!a.isEmpty() || !b.isEmpty())
            item.recipe.push_back({"__units__:" + ss(a) + "/" + ss(b), 1.0});
    }
    // (Buydowns are no longer on the item: Mass Updates > Buydowns / Promotions, app/pos_buydowns.cpp.)
    // Other prices: empty is the regular price.
    const auto otherPrice = [&](const QVariant &v, Money &into) {
        const QString t = v.toString().trimmed();
        const qint64 c = t.isEmpty() ? 0 : priceCents(t, qs(s_->settings.currencySymbol));
        if (c < 0)
            return false;
        into = Money::fromCents(c);
        return true;
    };
    if (card.contains(u"takeoutPrice"_s) && !otherPrice(card.value(u"takeoutPrice"_s), item.takeoutPrice))
        return fail(tr("Type the takeout price, like 11.50, or leave it empty."));
    if (card.contains(u"periodPrices"_s)) {
        const QVariantMap wanted = card.value(u"periodPrices"_s).toMap();
        const QStringList known = periodIds();
        item.periodPrices.clear();
        for (auto p = wanted.begin(); p != wanted.end(); ++p) {
            if (p.value().toString().trimmed().isEmpty())
                continue;
            if (!known.contains(p.key()))
                return fail(tr("There is no meal period '%1'.").arg(p.key()));
            Money m;
            if (!otherPrice(p.value(), m))
                return fail(tr("Type the price, like 11.50, or leave it empty."));
            item.periodPrices[ss(p.key())] = m;
        }
    }

    // Its choices: groups picked from the list (its own What's on it first).
    const std::string onIt = onItGroupId(item.id);
    if (card.contains(u"groups"_s)) {
        std::vector<std::string> groups;
        for (const QString &g : strings(card.value(u"groups"_s))) {
            if (!s_->settings.modifierGroup(ss(g)))
                return fail(tr("There is no choice group '%1'.").arg(g));
            if (ss(g) != onIt && ss(g) != sizeGroupId(item.id))
                groups.push_back(ss(g));
        }
        const bool hadOnIt = std::ranges::find(item.modifierGroups, onIt) != item.modifierGroups.end();
        const bool hadSizes = std::ranges::find(item.modifierGroups, sizeGroupId(item.id)) != item.modifierGroups.end();
        item.modifierGroups = groups;
        if (hadOnIt)
            item.modifierGroups.insert(item.modifierGroups.begin(), onIt);
        if (hadSizes)
            item.modifierGroups.insert(item.modifierGroups.begin(), sizeGroupId(item.id));
    }
    // What's on it: "lettuce, tomato, onion" -> its own group, each one that
    // comes on it (No, Lite, Extra, on the Side).
    if (card.contains(u"onIt"_s)) {
        const QStringList ingredients = strings(card.value(u"onIt"_s));
        auto &groups = s_->settings.modifierGroups;
        // (Saved, and every screen's checks made again, only when it changed: the card always sends it.)
        const std::vector<ModifierGroup> groupsWere = groups;
        std::erase_if(groups, [&](const ModifierGroup &g) { return g.id == onIt; });
        std::erase(item.modifierGroups, onIt);
        if (!ingredients.isEmpty()) {
            ModifierGroup g;
            g.id = onIt;
            g.name = ss(tr("What's on it"));
            g.min = 0;
            g.max = 0;
            g.askHow = true;
            for (const QString &i : ingredients) {
                ModifierOption o;
                o.name = ss(i);
                o.included = true;
                g.options.push_back(std::move(o));
            }
            groups.push_back(std::move(g));
            item.modifierGroups.insert(item.modifierGroups.begin(), onIt);
        }
        // Its size is still asked first.
        if (std::erase(item.modifierGroups, sizeGroupId(item.id)) > 0)
            item.modifierGroups.insert(item.modifierGroups.begin(), sizeGroupId(item.id));
        if (!(groups == groupsWere))
            settingsChanged();
    }

    slow.mark(u"check"_s);
    if (adding) {
        // After the last item of its category, so it shows at its end.
        auto at = menu.end();
        for (auto i = menu.begin(); i != menu.end(); ++i)
            if (i->family == family)
                at = i + 1;
        it = menu.insert(at, item);
        if (s_->sink)
            for (int i = int(it - menu.begin()); i < int(menu.size()); ++i)
                s_->sink->saveMenuItem(menu[i], i);
    } else {
        const MenuItem was = *it;
        *it = item;
        if (s_->sink)
            s_->sink->saveMenuItem(*it, int(it - menu.begin()));
        shareItemChange(was, item);   // a retail price or cost: to the stores that take their prices from here
    }
    slow.mark(u"store"_s);
    menuChanged();
    const bool hadSizes = s_->settings.modifierGroup(sizeGroupId(item.id)) != nullptr;
    if (card.contains(u"sizes"_s) && (sized || hadSizes) && !setItemSizes(qs(item.id), card.value(u"sizes"_s).toList()))
        return false;   // (checked above: not expected)
    emit notice(adding ? tr("%1 added").arg(name) : tr("Saved"));
    return true;
}

// Sizes…: [{name, price}] for an item (Small 3.00, Large 4.50): its own
// choice group, asked first; the item's price is the smallest, each size adds
// the rest. Empty: one size again.
std::optional<std::vector<std::pair<QString, qint64>>> PosService::sizeList(const QVariantList &sizes)
{
    std::vector<std::pair<QString, qint64>> list;
    for (const QVariant &v : sizes) {
        const QVariantMap m = v.toMap();
        const QString name = m.value(u"name"_s).toString().simplified();
        const qint64 cents = priceCents(m.value(u"price"_s).toString(), qs(s_->settings.currencySymbol));
        if (name.isEmpty() && m.value(u"price"_s).toString().trimmed().isEmpty())
            continue;   // a row left empty
        if (name.isEmpty()) {
            fail(tr("Each size needs a name."));
            return std::nullopt;
        }
        if (cents < 0) {
            fail(tr("Type %1's price, like 4.50.").arg(name));
            return std::nullopt;
        }
        if (std::ranges::any_of(list, [&](const auto &x) { return QString::compare(x.first, name, Qt::CaseInsensitive) == 0; })) {
            fail(tr("%1 is there twice.").arg(name));
            return std::nullopt;
        }
        list.emplace_back(name, cents);
    }
    if (list.size() == 1) {
        fail(tr("Two sizes or more (or none)."));
        return std::nullopt;
    }
    return list;
}

bool PosService::setItemSizes(const QString &itemId, const QVariantList &sizes)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const auto it = std::ranges::find_if(s_->menu, [&](const MenuItem &m) { return qs(m.id) == itemId; });
    if (it == s_->menu.end())
        return fail(tr("'%1' is not on the menu.").arg(itemId));
    if (!requirePriceBook([&] { return priceBookItem(*it); }))
        return false;
    const auto checked = sizeList(sizes);
    if (!checked)
        return false;
    const std::vector<std::pair<QString, qint64>> &list = *checked;
    const MenuStep step(this, tr("Sizes for %1").arg(qs(it->name)));
    const std::string id = sizeGroupId(it->id);
    auto &groups = s_->settings.modifierGroups;
    std::erase_if(groups, [&](const ModifierGroup &g) { return g.id == id; });
    std::erase(it->modifierGroups, id);
    if (!list.empty()) {
        const qint64 base = std::ranges::min(list | std::views::transform([](const auto &x) { return x.second; }));
        ModifierGroup g;
        g.id = id;
        g.name = ss(tr("Size"));
        g.min = 1;
        g.max = 1;
        for (const auto &[name, cents] : list) {
            ModifierOption o;
            o.name = ss(name);
            o.price = Money::fromCents(cents - base);
            g.options.push_back(std::move(o));
        }
        groups.push_back(std::move(g));
        it->modifierGroups.insert(it->modifierGroups.begin(), id);
        it->price = Money::fromCents(base);
    }
    if (s_->sink)
        s_->sink->saveMenuItem(*it, int(it - s_->menu.begin()));
    settingsChanged();
    menuChanged();
    emit notice(list.empty() ? tr("One size") : tr("Sizes saved"));
    return true;
}

// Many prices at once (Prices…): [{id, price, takeoutPrice?, deliveryPrice?,
// periodPrices?}], exactly as previewed; one Undo step.
// Whether a list of prices ([{id, price...}]) changes a price book item's.
static bool pricesTouchPriceBook(const std::vector<MenuItem> &menu, const QVariantList &prices,
                                 const std::map<std::string, std::string> &scopes)
{
    std::unordered_set<std::string> ids;
    for (const QVariant &v : prices)
        ids.insert(v.toMap().value(u"id"_s).toString().toStdString());
    return std::ranges::any_of(menu, [&](const MenuItem &m) { return ids.contains(m.id) && inPriceBook(m, scopes); });
}

bool PosService::setMenuPrices(const QVariantList &prices)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    if (!requirePriceBook([&] { return pricesTouchPriceBook(s_->menu, prices, scopesNow()); }))
        return false;
    return applyPrices(prices, {});
}

bool PosService::applyPrices(const QVariantList &prices, const QString &label)
{
    const QString symbol = qs(s_->settings.currencySymbol);
    const auto cents = [&](const QVariant &v) { return priceCents(v.toString(), symbol); };
    std::vector<std::pair<int, MenuItem>> changes;
    for (const QVariant &v : prices) {
        const QVariantMap p = v.toMap();
        const std::string id = ss(p.value(u"id"_s).toString());
        const auto it = std::ranges::find_if(s_->menu, [&](const MenuItem &m) { return m.id == id; });
        if (it == s_->menu.end())
            return fail(tr("That item is gone."));
        MenuItem m = *it;
        const qint64 price = cents(p.value(u"price"_s));
        if (price < 0)
            return fail(tr("Type the price, like 11.50."));
        m.price = Money::fromCents(price);
        for (const auto &[key, into] : {std::pair{u"takeoutPrice"_s, &m.takeoutPrice}, std::pair{u"deliveryPrice"_s, &m.deliveryPrice}}) {
            if (!p.contains(key))
                continue;
            const qint64 c = cents(p.value(key));
            if (c < 0)
                return fail(tr("Type the price, like 11.50."));
            *into = Money::fromCents(c);
        }
        const QVariantMap periods = p.value(u"periodPrices"_s).toMap();
        for (auto q = periods.begin(); q != periods.end(); ++q) {
            const auto at = m.periodPrices.find(ss(q.key()));
            const qint64 c = cents(q.value());
            if (at == m.periodPrices.end() || c < 0)
                return fail(tr("Type the price, like 11.50."));
            at->second = Money::fromCents(c);
        }
        if (!(m == *it))
            changes.emplace_back(int(it - s_->menu.begin()), std::move(m));
    }
    if (changes.empty())
        return true;
    const MenuStep step(this, label.isEmpty() ? tr("Change %n price(s)", "", int(changes.size())) : label);
    for (auto &[index, item] : changes) {
        s_->menu[index] = std::move(item);
        if (s_->sink)
            s_->sink->saveMenuItem(s_->menu[index], index);
    }
    menuChanged();
    emit notice(tr("%n price(s) changed", "", int(changes.size())));
    return true;
}

// Prices… → Later: checked now (every item there, every price a price), put
// on the menu at `at`.
bool PosService::schedulePrices(const QVariantList &prices, qint64 at, const QString &label)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    if (at <= now())
        return fail(tr("Choose a time still to come."));
    if (prices.isEmpty())
        return fail(tr("No prices to change."));
    if (!requirePriceBook([&] { return pricesTouchPriceBook(s_->menu, prices, scopesNow()); }))
        return false;
    const QString symbol = qs(s_->settings.currencySymbol);
    for (const QVariant &v : prices) {
        const QVariantMap p = v.toMap();
        if (!findItem(p.value(u"id"_s).toString()))
            return fail(tr("That item is gone."));
        if (priceCents(p.value(u"price"_s).toString(), symbol) < 0)
            return fail(tr("Type the price, like 11.50."));
    }
    auto &list = s_->settings.priceChanges;
    std::int64_t id = 1;
    for (const PosSettings::PriceChange &c : list)
        id = std::max(id, c.id + 1);
    list.push_back({id, at, ss(label.trimmed().isEmpty() ? tr("Price change") : label.trimmed()),
                    QJsonDocument(QJsonArray::fromVariantList(prices)).toJson(QJsonDocument::Compact).toStdString()});
    std::ranges::sort(list, {}, &PosSettings::PriceChange::at);
    settingsChanged();
    ++s_->adminRevision;
    emit s_->adminChanged();
    emit notice(tr("%n price(s) change %1", "", int(prices.size())).arg(dueText(at)));
    return true;
}

bool PosService::cancelPriceChange(qint64 id)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    if (!requirePriceBook([&] {
            for (const PosSettings::PriceChange &c : s_->settings.priceChanges)
                if (c.id == id)
                    return pricesTouchPriceBook(s_->menu,
                                                QJsonDocument::fromJson(QByteArray::fromStdString(c.prices)).array().toVariantList(),
                                                scopesNow());
            return false;
        }))
        return false;
    if (std::erase_if(s_->settings.priceChanges, [&](const PosSettings::PriceChange &c) { return c.id == id; }) == 0)
        return fail(tr("That price change is gone."));
    settingsChanged();
    ++s_->adminRevision;
    emit s_->adminChanged();
    emit notice(tr("Price change canceled"));
    return true;
}

void PosService::applyDuePriceChanges()
{
    auto &list = s_->settings.priceChanges;
    while (!list.empty() && list.front().at <= now()) {
        const PosSettings::PriceChange c = list.front();
        list.erase(list.begin());
        settingsChanged();
        const QVariantList prices = QJsonDocument::fromJson(QByteArray::fromStdString(c.prices)).array().toVariantList();
        // Items gone since: the rest still change.
        QVariantList here;
        for (const QVariant &p : prices)
            if (findItem(p.toMap().value(u"id"_s).toString()))
                here << p;
        applyPrices(here, qs(c.label));
        ++s_->adminRevision;
        emit s_->adminChanged();
    }
}

QVariantList PosService::priceChanges() const
{
    QVariantList out;
    for (const PosSettings::PriceChange &c : s_->settings.priceChanges)
        out.append(QVariantMap{{u"id"_s, qint64(c.id)}, {u"when"_s, dueText(c.at)}, {u"at"_s, qint64(c.at)},
                               {u"label"_s, qs(c.label)},
                               {u"count"_s, qint64(QJsonDocument::fromJson(QByteArray::fromStdString(c.prices)).array().size())}});
    return out;
}

bool PosService::duplicateMenuItem(const QString &id)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const MenuStep step(this, tr("Duplicate an item"));
    auto &menu = s_->menu;
    const auto it = std::ranges::find_if(menu, [&](const MenuItem &m) { return qs(m.id) == id; });
    if (it == menu.end())
        return fail(tr("'%1' is not on the menu.").arg(id));
    if (!requirePriceBook([&] { return priceBookItem(*it); }))
        return false;
    MenuItem copy = *it;
    // "Fish Tacos 2": a name of its own, to change.
    QString name;
    for (int n = 2;; ++n) {
        name = u"%1 %2"_s.arg(qs(it->name)).arg(n);
        if (std::ranges::none_of(menu, [&](const MenuItem &m) { return QString::compare(qs(m.name), name, Qt::CaseInsensitive) == 0; }))
            break;
    }
    copy.name = ss(name);
    copy.number.clear();   // numbers and barcodes are one item's
    copy.barcodes.clear();
    copy.breakBefore.clear();   // one space or new row is enough
    copy.ticketsSoldBefore = 0;
    copy.id = freeId(name, [&](const std::string &x) { return std::ranges::any_of(menu, [&](const MenuItem &m) { return m.id == x; }); });
    // Its own What's on it, copied too.
    const std::string oldOnIt = onItGroupId(it->id), newOnIt = onItGroupId(copy.id);
    for (std::string &g : copy.modifierGroups)
        if (g == oldOnIt)
            g = newOnIt;
    if (const ModifierGroup *g = s_->settings.modifierGroup(oldOnIt)) {
        ModifierGroup own = *g;
        own.id = newOnIt;
        s_->settings.modifierGroups.push_back(std::move(own));
        settingsChanged();
    }
    // And its sizes.
    for (std::string &g : copy.modifierGroups)
        if (g == sizeGroupId(it->id))
            g = sizeGroupId(copy.id);
    if (const ModifierGroup *g = s_->settings.modifierGroup(sizeGroupId(it->id))) {
        ModifierGroup own = *g;
        own.id = sizeGroupId(copy.id);
        s_->settings.modifierGroups.push_back(std::move(own));
        settingsChanged();
    }
    const int at = int(it - menu.begin()) + 1;
    menu.insert(menu.begin() + at, copy);
    if (s_->sink)
        for (int i = at; i < int(menu.size()); ++i)
            s_->sink->saveMenuItem(menu[i], i);
    menuChanged();
    emit notice(tr("%1 added: change its name and price").arg(name));
    return true;
}

// "Tacos: Carne Asada 3.50, Al Pastor 3.25" or one per line ("Horchata 2.75"):
// before a colon, the category (made if there's none); each item's price last.
int PosService::addMenuItemsFromText(const QString &categoryId, const QString &text)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return 0;
    const MenuStep step(this, tr("Add several"));
    static const QRegularExpression priced(uR"(^(.*?)[\s\-–:]*\$?\s*(\d+(?:[.,]\d{1,2})?)\s*$)"_s);
    QString category = categoryId;
    // New categories here take the kind of the one chosen (the Menu Builder mode it was typed in).
    std::string scope;
    {
        const auto cats = s_->categories();
        const auto scopes = categoryScopes(cats, s_->menu);
        if (const auto it = scopes.find(ss(categoryId)); it != scopes.end())
            scope = it->second;
    }
    if (!requirePriceBook([&] { return scope == kScopeRetail; }))
        return 0;
    const PriceBookGrant priceBookAsked(this);
    struct Entry { QString category, name; double price; };
    std::vector<Entry> entries;
    QStringList problems;
    for (QString line : text.split(u'\n')) {
        line = line.trimmed();
        if (line.isEmpty())
            continue;
        // "Tacos:" (or "Tacos: ..."): what follows goes in it.
        if (const qsizetype colon = line.indexOf(u':'); colon > 0 && !line.left(colon).contains(QRegularExpression(u"\\d"_s))) {
            const QString name = line.left(colon).trimmed();
            line = line.mid(colon + 1).trimmed();
            const auto cats = s_->categories();
            const auto c = std::ranges::find_if(cats, [&](const MenuCategory &x) {
                return QString::compare(qs(x.name), name, Qt::CaseInsensitive) == 0 || qs(x.id) == name;
            });
            if (c != cats.end()) {
                category = qs(c->id);
            } else {
                QVariantMap made{{u"name"_s, name}};
                if (!scope.empty())
                    made.insert(u"scope"_s, qs(scope));
                if (!saveCategory(made))
                    return 0;
                for (const MenuCategory &x : s_->categories())
                    if (qs(x.name) == name)
                        category = qs(x.id);
            }
            if (line.isEmpty())
                continue;
        }
        // Commas between items; "4,25" is a price (a comma then cents).
        static const QRegularExpression between(uR"(,(?!\d{1,2}\s*(?:,|$)))"_s);
        for (QString part : line.split(between, Qt::SkipEmptyParts)) {
            part = part.trimmed();
            if (part.isEmpty())
                continue;
            const auto m = priced.match(part);
            if (!m.hasMatch() || m.captured(1).trimmed().isEmpty()) {
                problems << part;
                continue;
            }
            entries.push_back({category, m.captured(1).trimmed(), m.captured(2).replace(u',', u'.').toDouble()});
        }
    }
    if (!problems.isEmpty()) {
        fail(tr("Give each its price, like \"Al Pastor 3.25\": %1").arg(problems.join(u", "_s)));
        return 0;
    }
    if (category.isEmpty() && !entries.empty() && entries.front().category.isEmpty()) {
        fail(tr("Choose a category first, or start with one: \"Tacos: Carne Asada 3.50, ...\"."));
        return 0;
    }
    int added = 0;
    QStringList skipped;
    for (const Entry &e : entries) {
        if (std::ranges::any_of(s_->menu, [&](const MenuItem &x) { return QString::compare(qs(x.name), e.name, Qt::CaseInsensitive) == 0; })) {
            skipped << e.name;
            continue;
        }
        if (!saveMenuItemCard({{u"name"_s, e.name}, {u"price"_s, QString::number(e.price, 'f', 2)}, {u"family"_s, e.category}}))
            return added;
        ++added;
    }
    emit notice(skipped.isEmpty() ? tr("Added %n item(s)", nullptr, added)
                                  : tr("Added %n item(s); already on the menu: %1", nullptr, added).arg(skipped.join(u", "_s)));
    return added;
}

// Rows read from a spreadsheet (LayoutController::readMenuFile): each in
// its category (made if new; none named: `categoryId`); an item already on
// the menu is skipped, or gets the new price with `updatePrices`.
namespace {
// A spreadsheet row's barcodes; an 11-digit one also as the 12-digit UPC-A (a spreadsheet that took the
// column for numbers dropped its leading 0: 016165009116 became 16165009116).
QString sheetBarcodes(const QVariantMap &r)
{
    QStringList out;
    for (const QString &c : PosService::barcodeList(r.value(u"barcodes"_s).toString())) {
        out << c;
        if (c.size() == 11 && std::ranges::all_of(c, [](QChar ch) { return ch.isDigit(); }))
            out << u'0' + c;
    }
    out.removeDuplicates();
    return out.join(u' ');
}

// The rest of a new item from the sheet: cost, number, tax, maker, groups, where it prints.
QVariantMap sheetExtras(const QVariantMap &r)
{
    QVariantMap card;
    if (const QString c = r.value(u"cost"_s).toString(); !c.isEmpty())
        card.insert(u"cost"_s, c);
    if (const QString n = r.value(u"number"_s).toString().trimmed(); !n.isEmpty())
        card.insert(u"number"_s, n);
    if (const QString t = r.value(u"tax"_s).toString().trimmed().toLower(); !t.isEmpty()) {
        const QString tax = t.startsWith(u"alc"_s) || t == u"liquor"_s || t == u"beer"_s || t == u"wine"_s ? u"alcohol"_s
                            : t.startsWith(u"merch"_s) || t.startsWith(u"retail"_s) || t == u"tobacco"_s ? u"merchandise"_s
                            : t == u"none"_s || t == u"no"_s || t.startsWith(u"exempt"_s) || t.startsWith(u"non"_s) ? u"none"_s
                                                                                                              : u"food"_s;
        card.insert(u"taxClass"_s, tax);
    }
    if (const QString m = r.value(u"maker"_s).toString().trimmed(); !m.isEmpty())
        card.insert(u"manufacturer"_s, m);
    if (const QString g = r.value(u"productGroup"_s).toString().trimmed(); !g.isEmpty())
        card.insert(u"productGroup"_s, g);
    if (const QString g = r.value(u"subGroup"_s).toString().trimmed(); !g.isEmpty())
        card.insert(u"subGroup"_s, g);
    if (r.contains(u"printer"_s))
        card.insert(u"printer"_s, r.value(u"printer"_s).toString().trimmed().toLower());
    for (const QString &k : {u"length"_s, u"ringGauge"_s, u"ringGauge2"_s, u"abv"_s, u"pourOz"_s})
        if (const QString v = r.value(k).toString().trimmed(); !v.isEmpty())
            card.insert(k, v);
    return card;
}
} // namespace

int PosService::importMenuRows(const QVariantList &rows, const QString &categoryId, bool updatePrices)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return 0;
    // A sheet for a Retail category (or with retail rows, or rows for items of the price book): an admin's.
    if (!requirePriceBook([&] {
            const auto scopes = scopesNow();
            const auto retail = [&](const QString &c) {
                for (const MenuCategory &x : s_->categories())
                    if (qs(x.id) == c || QString::compare(qs(x.name), c, Qt::CaseInsensitive) == 0) {
                        const auto sc = scopes.find(x.id);
                        return sc != scopes.end() && sc->second == kScopeRetail;
                    }
                return false;
            };
            if (retail(categoryId))
                return true;
            QSet<QString> names;
            for (const QVariant &v : rows) {
                const QVariantMap r = v.toMap();
                if (r.value(u"scope"_s).toString() == u"retail"_s || retail(r.value(u"category"_s).toString().trimmed()))
                    return true;
                names.insert(r.value(u"name"_s).toString().trimmed().toCaseFolded());
            }
            return std::ranges::any_of(s_->menu, [&](const MenuItem &m) {
                return names.contains(qs(m.name).toCaseFolded()) && inPriceBook(m, scopes);
            });
        }))
        return 0;
    const PriceBookGrant priceBookAsked(this);
    const MenuStep step(this, tr("Import"));
    int added = 0, updated = 0;
    QStringList skipped;
    for (const QVariant &v : rows) {
        const QVariantMap r = v.toMap();
        const QString name = r.value(u"name"_s).toString().trimmed();
        const double price = r.value(u"price"_s).toDouble();
        QString category = categoryId;
        if (const QString wanted = r.value(u"category"_s).toString().trimmed(); !wanted.isEmpty()) {
            const auto cats = s_->categories();
            const auto c = std::ranges::find_if(cats, [&](const MenuCategory &x) {
                return QString::compare(qs(x.name), wanted, Qt::CaseInsensitive) == 0 || qs(x.id) == wanted;
            });
            if (c == cats.end()) {
                // A new one: the kind of the Menu Builder mode it was imported in (none: worked out).
                QVariantMap made{{u"name"_s, wanted}};
                if (const QString scope = r.value(u"scope"_s).toString(); validScope(ss(scope)))
                    made.insert(u"scope"_s, scope);
                if (!saveCategory(made))
                    return added;
                for (const MenuCategory &x : s_->categories())
                    if (qs(x.name) == wanted)
                        category = qs(x.id);
            } else {
                category = qs(c->id);
            }
        }
        if (category.isEmpty()) {
            fail(tr("%1 has no category: choose one, or add a Category column.").arg(name));
            return added;
        }
        auto existing = std::ranges::find_if(s_->menu, [&](const MenuItem &m) {
            return !m.isModifier && QString::compare(qs(m.name), name, Qt::CaseInsensitive) == 0;
        });
        // Its photo, into the store's pictures.
        QString photo;
        if (const QString data = r.value(u"photoData"_s).toString(); !data.isEmpty())
            photo = putMenuPicture(r.value(u"photoName"_s).toString(), QByteArray::fromBase64(data.toLatin1()));
        if (existing != s_->menu.end()) {
            // One already on the menu: a photo if it has none; the price if asked.
            QVariantMap card{{u"id"_s, qs(existing->id)}, {u"name"_s, qs(existing->name)}};
            if (!photo.isEmpty() && existing->image.empty())
                card.insert(u"image"_s, photo);
            if (const QString b = sheetBarcodes(r); !b.isEmpty() && existing->barcodes.empty())
                card.insert(u"barcodes"_s, b);
            if (updatePrices) {
                card.insert(u"price"_s, QString::number(price, 'f', 2));
                // The sheet's cost too, keeping a pack's link to its box or carton.
                if (const QString cost = r.value(u"cost"_s).toString(); !cost.isEmpty()) {
                    card.insert(u"cost"_s, cost);
                    for (const RecipeLine &rl : existing->recipe)
                        if (rl.ingredientId.starts_with("__parent__:")) {
                            card.insert(u"parentUpc"_s, qs(rl.ingredientId.substr(11)));
                            card.insert(u"packSize"_s, QString::number(int(rl.quantity > 0 ? rl.quantity : 1)));
                        }
                }
            }
            // A maker or group it doesn't have yet.
            for (const auto &[from, to] : {std::pair{u"maker"_s, u"manufacturer"_s}, {u"productGroup"_s, u"productGroup"_s},
                                           {u"subGroup"_s, u"subGroup"_s}}) {
                const std::string &now = to == u"manufacturer"_s ? existing->manufacturer
                                         : to == u"productGroup"_s ? existing->productGroup : existing->subGroup;
                if (const QString v = r.value(from).toString().trimmed(); !v.isEmpty() && now.empty())
                    card.insert(to, v);
            }
            // A drink's ABV and pour it doesn't have yet.
            if (const QString v = r.value(u"abv"_s).toString().trimmed(); !v.isEmpty() && abvOf(*existing) <= 0)
                card.insert(u"abv"_s, v);
            if (const QString v = r.value(u"pourOz"_s).toString().trimmed(); !v.isEmpty() && pourOzOf(*existing) <= 0)
                card.insert(u"pourOz"_s, v);
            if (card.size() == 2) {
                skipped << name;
                continue;
            }
            if (!saveMenuItemCard(card))
                return added;
            ++updated;
            continue;
        }
        QVariantMap card{{u"name"_s, name}, {u"price"_s, QString::number(price, 'f', 2)}, {u"family"_s, category}};
        card.insert(sheetExtras(r));
        if (!photo.isEmpty())
            card.insert(u"image"_s, photo);
        if (const QString d = r.value(u"description"_s).toString().trimmed(); !d.isEmpty())
            card.insert(u"description"_s, d);
        if (const QString on = r.value(u"onIt"_s).toString().trimmed(); !on.isEmpty())
            card.insert(u"onIt"_s, on);
        if (const QString b = sheetBarcodes(r); !b.isEmpty())
            card.insert(u"barcodes"_s, b);
        if (!saveMenuItemCard(card))
            return added;
        ++added;
    }
    QString what = tr("Added %n item(s)", nullptr, added);
    if (updated)
        what += u"; "_s + tr("%n changed", nullptr, updated);
    if (!skipped.isEmpty())
        what += u"; "_s + tr("already on the menu: %1").arg(skipped.join(u", "_s));
    emit notice(what);
    return added + updated;
}

// --- a whole menu, to another store ---------------------------------------------------

// The menu as a file: categories, choice groups and items with every
// setting; what's this store's alone stays (sales so far, stock recipes,
// photos, today's 86).
QVariantMap PosService::menuExport()
{
    if (!require(perm::Manager, tr("Copying the menu")))
        return {};
    PosSettings only;
    only.menuCategories = s_->categories();
    // Each with its kind (retail, hospitality, event), chosen or worked out: the same at the other store.
    const std::map<std::string, std::string> scopes = categoryScopes(only.menuCategories, s_->menu);
    for (MenuCategory &c : only.menuCategories)
        c.scope = scopes.at(c.id);
    QJsonArray items;
    QVariantMap pictures;
    for (const MenuItem &m : s_->menu) {
        QJsonObject o = toJson(m);
        for (const char *k : {"ticketsSoldBefore", "autoSoldOut", "soldOutToday", "recipe"})
            o.remove(QLatin1String(k));
        // Its photo goes along (the store's pictures, by name); other kinds stay.
        if (!m.image.starts_with("store:") || !s_->images.contains(m.image.substr(6)))
            o.remove(u"image"_s);
        else
            pictures.insert(qs(m.image.substr(6)), QString::fromLatin1(s_->images.at(m.image.substr(6)).toBase64()));
        items.append(o);
    }
    return {{u"format"_s, u"viewtouch-menu"_s}, {u"version"_s, 1}, {u"store"_s, storeName()},
            {u"exported"_s, QDateTime::fromMSecsSinceEpoch(now()).toString(Qt::ISODate)},
            {u"categories"_s, toJson(only).value(u"menuCategories").toArray().toVariantList()},
            {u"choiceGroups"_s, modifierGroupsToJson(s_->settings.modifierGroups).toVariantList()},
            {u"items"_s, items.toVariantList()}, {u"pictures"_s, pictures}};
}

// Another store's menu file: what isn't here by name is added (categories,
// choice groups, items); nothing here changes. Returns the items added.
int PosService::importMenuFile(const QVariantMap &file)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return 0;
    const MenuStep step(this, tr("Import a menu"));
    if (file.value(u"format"_s).toString() != u"viewtouch-menu"_s) {
        fail(tr("That isn't a ViewTouch menu file."));
        return 0;
    }
    // A file with Retail categories or retail items in it: an admin's.
    if (!requirePriceBook([&] {
            const PosSettings cats = settingsFromJson(QJsonObject{
                {u"menuCategories"_s, QJsonArray::fromVariantList(file.value(u"categories"_s).toList())}});
            if (std::ranges::any_of(cats.menuCategories, [](const MenuCategory &c) { return categoryScope(c) == kScopeRetail; }))
                return true;
            for (const QVariant &v : file.value(u"items"_s).toList()) {
                const QVariantMap o = v.toMap();
                if (o.value(u"taxClass"_s).toString() == u"merchandise"_s)
                    return true;
            }
            return false;
        }))
        return 0;
    const PriceBookGrant priceBookAsked(this);
    const auto sameName = [](const std::string &a, const QString &b) { return QString::compare(qs(a), b, Qt::CaseInsensitive) == 0; };

    // Categories: the one by that name, or a new one.
    PosSettings read = settingsFromJson(QJsonObject{
        {u"menuCategories"_s, QJsonArray::fromVariantList(file.value(u"categories"_s).toList())},
        {u"modifierGroups"_s, QJsonArray::fromVariantList(file.value(u"choiceGroups"_s).toList())}});
    QHash<std::string, std::string> categoryOf;
    for (const MenuCategory &c : read.menuCategories) {
        const auto here = s_->categories();
        if (const auto it = std::ranges::find_if(here, [&](const MenuCategory &x) { return sameName(x.name, qs(c.name)); });
            it != here.end()) {
            categoryOf[c.id] = it->id;
            // Its department group, if it has none yet (the price book's, added after the first import).
            // A price book's department (it has a department group) is sold on the Retail screen only.
            if (it->group.empty() && !c.group.empty()
                && !saveCategory({{u"id"_s, qs(it->id)}, {u"name"_s, qs(it->name)}, {u"group"_s, qs(c.group)}, {u"retailOnly"_s, true}}))
                return 0;
            continue;
        }
        QStringList periods;   // the meal periods this store has (others: all day)
        for (const std::string &p : c.periods)
            if (std::ranges::any_of(s_->settings.mealPeriods, [&](const MealPeriod &m) { return m.id == p; }))
                periods << qs(p);
        if (!saveCategory({{u"name"_s, qs(c.name)}, {u"color"_s, qs(c.color)}, {u"periods"_s, periods},
                           {u"printer"_s, qs(c.printer)}, {u"station"_s, qs(c.station)}, {u"taxClass"_s, qs(c.taxClass)},
                           {u"buttonSize"_s, qs(c.buttonSize)}, {u"photos"_s, c.photos}, {u"hidePrice"_s, c.hidePrice}, {u"shades"_s, c.shades},
                           {u"group"_s, qs(c.group)}, {u"retailOnly"_s, c.retailOnly || !c.group.empty()},
                           // Its kind from the file (none in older files: worked out here).
                           {u"scope"_s, qs(c.scope)}}))
            return 0;
        for (const MenuCategory &x : s_->categories())
            if (sameName(x.name, qs(c.name)))
                categoryOf[c.id] = x.id;
    }

    // A price book's departments with ID-check items (ILSA's age flag): on Site Setup's ID-check list.
    for (const QVariant &v : file.value(u"categories"_s).toList()) {
        const QVariantMap c = v.toMap();
        if (!c.value(u"idCheck"_s).toBool())
            continue;
        const std::string here = categoryOf.value(ss(c.value(u"id"_s).toString()));
        auto &list = s_->settings.tobaccoCategories;
        if (!here.empty() && std::ranges::find(list, here) == list.end())
            list.push_back(here);
    }

    const QVariantMap pictures = file.value(u"pictures"_s).toMap();
    // Items: the one by that name here, or a new id.
    std::vector<MenuItem> items;
    for (const QVariant &v : file.value(u"items"_s).toList())
        items.push_back(menuItemFromJson(QJsonObject::fromVariantMap(v.toMap())));
    QHash<std::string, std::string> itemOf;
    QStringList skipped;
    std::vector<MenuItem *> adding;
    int filled = 0;
    // What's here by name and by first barcode, looked up at once: a price book is tens of thousands of
    // items, imported in parts into a menu that already has the earlier ones.
    QHash<QString, std::size_t> byName;
    std::unordered_map<std::string, std::size_t> byCode;
    for (std::size_t i = 0; i < s_->menu.size(); ++i) {
        if (const QString n = qs(s_->menu[i].name).toCaseFolded(); !byName.contains(n))
            byName.insert(n, i);   // the first by that name, as before
        if (!s_->menu[i].barcodes.empty())
            byCode.emplace(s_->menu[i].barcodes.front(), i);
    }
    std::unordered_set<std::string> ids;
    for (const MenuItem &x : s_->menu)
        ids.insert(x.id);
    for (MenuItem &m : items) {
        // The same item already here by its first UPC (a re-import whose name was spelled differently,
        // like a price book name that lost a ½ to a bad character the first time): that one, and its
        // name mended when it has the bad character and the file's doesn't.
        if (!m.barcodes.empty())
            if (const auto b = byCode.find(m.barcodes.front()); b != byCode.end()) {
                MenuItem &here = s_->menu[b->second];
                if (qs(here.name) != qs(m.name) && qs(here.name).contains(QChar::ReplacementCharacter)
                    && !qs(m.name).contains(QChar::ReplacementCharacter)) {
                    here.name = m.name;
                    if (s_->sink)
                        s_->sink->saveMenuItem(here, int(b->second));
                    ++filled;
                }
            }
        if (auto it = byName.constFind(qs(m.name).toCaseFolded()); it != byName.cend()
            || (!m.barcodes.empty() && byCode.contains(m.barcodes.front()))) {
            const std::size_t at = it != byName.cend() && (m.barcodes.empty() || !byCode.contains(m.barcodes.front()))
                                       ? *it : byCode.at(m.barcodes.front());
            itemOf[m.id] = s_->menu[at].id;
            skipped << qs(m.name);
            // Kept as it is, except what it doesn't have yet that the file knows: the price book's maker
            // and groups (added to ViewTouch after the first import). Found by its UPC when it has one,
            // so same-name items each get their own.
            auto here = s_->menu.begin() + std::ptrdiff_t(at);
            bool fill = false;
            for (auto field : {&MenuItem::manufacturer, &MenuItem::productGroup, &MenuItem::subGroup})
                if ((*here).*field != m.*field && ((*here).*field).empty()) {
                    (*here).*field = m.*field;
                    fill = true;
                }
            if (fill) {
                ++filled;
                if (s_->sink)
                    s_->sink->saveMenuItem(*here, int(here - s_->menu.begin()));
            }
            continue;
        }
        const std::string id = freeId(qs(m.name), [&](const std::string &x) { return ids.contains(x); });
        ids.insert(id);
        itemOf[m.id] = id;
        adding.push_back(&m);
    }

    // Choice groups: the one by that name here, or added; an item's own
    // (What's on it) goes with the item.
    QHash<std::string, std::string> groupOf;
    const auto withItems = [&](ModifierGroup g) {
        for (ModifierOption &o : g.options)
            if (!o.itemId.empty())
                o.itemId = itemOf.value(o.itemId, o.itemId);
        return g;
    };
    for (const ModifierGroup &g : read.modifierGroups) {
        if (isOwnGroup(g.id))
            continue;
        auto &list = s_->settings.modifierGroups;
        if (const auto it = std::ranges::find_if(list, [&](const ModifierGroup &x) {
                return !isOwnGroup(x.id) && sameName(x.name, qs(g.name)); });
            it != list.end()) {
            groupOf[g.id] = it->id;
            continue;
        }
        ModifierGroup copy = withItems(g);
        copy.id = freeId(qs(g.name), [&](const std::string &x) {
            return std::ranges::any_of(list, [&](const ModifierGroup &o) { return o.id == x; });
        });
        groupOf[g.id] = copy.id;
        list.push_back(std::move(copy));
    }

    for (MenuItem *m : adding) {
        MenuItem item = *m;
        const std::string oldId = item.id;
        item.id = itemOf.value(oldId);
        item.family = categoryOf.value(item.family, item.family);
        item.soldOutToday = false;
        // Its photo: into this store's pictures (by its name, or one of its own).
        if (item.image.starts_with("store:")) {
            const QString name = qs(item.image.substr(6));
            const QString data = pictures.value(name).toString();
            item.image = data.isEmpty() ? std::string() : ss(putMenuPicture(name, QByteArray::fromBase64(data.toLatin1())));
        } else {
            item.image.clear();
        }
        std::vector<std::string> groups;
        for (const std::string &g : item.modifierGroups) {
            if (g == onItGroupId(oldId) || g == sizeGroupId(oldId)) {
                const auto own = std::ranges::find_if(read.modifierGroups, [&](const ModifierGroup &x) { return x.id == g; });
                if (own == read.modifierGroups.end())
                    continue;
                ModifierGroup copy = withItems(*own);
                copy.id = g == sizeGroupId(oldId) ? sizeGroupId(item.id) : onItGroupId(item.id);
                std::erase_if(s_->settings.modifierGroups, [&](const ModifierGroup &x) { return x.id == copy.id; });
                groups.push_back(copy.id);
                s_->settings.modifierGroups.push_back(std::move(copy));
            } else if (groupOf.contains(g)) {
                groups.push_back(groupOf.value(g));
            }
        }
        item.modifierGroups = std::move(groups);
        s_->menu.push_back(std::move(item));
        if (s_->sink)
            s_->sink->saveMenuItem(s_->menu.back(), int(s_->menu.size()) - 1);
    }
    settingsChanged();
    menuChanged();
    const int added = int(adding.size());
    if (skipped.size() > 20) {   // a price book: thousands of names would fill the screen
        const qsizetype more = skipped.size() - 20;
        skipped = skipped.mid(0, 20);
        skipped << tr("and %n more", nullptr, int(more));
    }
    QString said = skipped.isEmpty() ? tr("Added %n item(s)", nullptr, added)
                                     : tr("Added %n item(s); already on the menu: %1", nullptr, added).arg(skipped.join(u", "_s));
    if (filled > 0)
        said += tr("; maker and groups filled in on %n item(s)", nullptr, filled);
    emit notice(said);
    return added;
}

// The ILSA price book's automatic sync (app/ilsa_sync.cpp, every 15 minutes on the Pi): the store's own
// job, so no one needs to be logged in. Owner's rules (2026-11-07): new ILSA items are added (into their
// department's category); an existing item's PRICE and COST follow ILSA (cost: ILSA's LAST_COST, "cost" in
// the file; an empty ILSA cost never clears one here), and ILSA's new barcodes for it are added;
// nothing else of an existing item changes (its name, sizes, category, tax...): differences are only
// reported, like items gone from ILSA. Matched by any of its barcodes, then by its "ilsa-<PLU>" id, never
// by name. Nothing merged or removed. Open checks keep their prices (each line has its own), and every
// sale line keeps the cost it had when it was rung (OrderLine::unitCost): a cost change never alters past sales.
namespace {
// An item's Menu Builder cost (recipe "__cost__", dollars) in cents; 0: none.
std::int64_t costCents(const MenuItem &m)
{
    for (const RecipeLine &rl : m.recipe)
        if (rl.ingredientId == "__cost__" && rl.quantity > 0.0)
            return std::llround(rl.quantity * 100.0);
    return 0;
}
void setCostCents(MenuItem &m, std::int64_t cents)
{
    std::erase_if(m.recipe, [](const RecipeLine &rl) { return rl.ingredientId == "__cost__"; });
    m.recipe.push_back({"__cost__", double(cents) / 100.0});
}
} // namespace

QVariantMap PosService::syncPriceBook(const QVariantMap &file)
{
    if (file.value(u"format"_s).toString() != u"viewtouch-menu"_s)
        return {{u"ok"_s, false}, {u"error"_s, tr("That isn't a ViewTouch menu file.")}};
    const PosSettings read = settingsFromJson(QJsonObject{
        {u"menuCategories"_s, QJsonArray::fromVariantList(file.value(u"categories"_s).toList())}});
    const QVariantList fileItems = file.value(u"items"_s).toList();
    const std::size_t had = s_->menu.size();

    // Everything looked up once (tens of thousands of items): codes and ids to items, category names.
    std::unordered_map<std::string, std::size_t> byCode, byId;
    std::unordered_set<std::string> ids, categoryIds;
    for (std::size_t i = 0; i < had; ++i) {
        const MenuItem &m = s_->menu[i];
        for (const std::string &b : m.barcodes)
            byCode.emplace(b, i);
        byId.emplace(m.id, i);
        ids.insert(m.id);
        categoryIds.insert(m.family);
    }
    std::vector<MenuCategory> here = s_->categories();
    QHash<std::string, QString> categoryName;   // id here -> name
    QHash<QString, std::string> categoryByName; // folded name -> id here
    for (const MenuCategory &c : here) {
        categoryName.insert(c.id, qs(c.name));
        categoryByName.insert(qs(c.name).toCaseFolded(), c.id);
        categoryIds.insert(c.id);
    }
    QHash<std::string, const MenuCategory *> fileCategory;   // the file's id -> its department
    QSet<QString> fileDepartments;                           // folded names
    for (const MenuCategory &c : read.menuCategories) {
        fileCategory.insert(c.id, &c);
        fileDepartments.insert(qs(c.name).toCaseFolded());
    }
    std::unordered_set<std::string> idCheck;   // the file's departments with ID-check items
    for (const QVariant &v : file.value(u"categories"_s).toList())
        if (v.toMap().value(u"idCheck"_s).toBool())
            idCheck.insert(ss(v.toMap().value(u"id"_s).toString()));

    QVariantList rows;
    const std::vector<core::scandata::FillRule> scanRules = core::scandata::parseRules(
        s_->scanData.fillRules.empty() ? core::scandata::defaultRulesText() : s_->scanData.fillRules);
    int links = 0;   // Parent UPC links from ILSA's purchase units (Inv_Info)
    // What ILSA's links were last time (IlsaSync keeps them: ~/ilsa-sync/links.json), and what they are now.
    const QVariantMap lastLinks = file.value(u"lastLinks"_s).toMap();
    QVariantMap ilsaLinks;
    int added = 0, prices = 0, costs = 0, barcodes = 0, names = 0, departments = 0, taxes = 0, gone = 0, conflicts = 0,
        skipped = 0;
    const auto row = [&](const QString &kind, const MenuItem &m, const QString &upc, const QString &before, const QString &after) {
        rows << QVariantMap{{u"kind"_s, kind}, {u"id"_s, qs(m.id)}, {u"item"_s, qs(m.name)}, {u"upc"_s, upc},
                            {u"before"_s, before}, {u"after"_s, after}};
    };
    const auto upcOf = [](const MenuItem &f) {
        return f.id.starts_with("ilsa-") ? qs(f.id.substr(5)) : f.barcodes.empty() ? QString() : qs(f.barcodes.front());
    };
    bool settingsDirty = false;
    // A department's category here: by name, or new (as Menu Builder > Import makes it).
    const auto categoryFor = [&](const std::string &fileId) -> std::string {
        const MenuCategory *c = fileCategory.value(fileId);
        if (!c)
            return fileId;
        const QString folded = qs(c->name).toCaseFolded();
        std::string id = categoryByName.value(folded);
        if (id.empty()) {
            MenuCategory made;
            made.name = c->name;
            made.taxClass = c->taxClass;
            made.group = c->group;
            made.retailOnly = c->retailOnly || !c->group.empty();
            made.id = freeId(qs(c->name), [&](const std::string &x) { return categoryIds.contains(x); });
            id = made.id;
            categoryIds.insert(id);
            categoryByName.insert(folded, id);
            categoryName.insert(id, qs(made.name));
            s_->settings.menuCategories.push_back(std::move(made));
            settingsDirty = true;
        }
        auto &list = s_->settings.tobaccoCategories;
        if (idCheck.contains(fileId) && std::ranges::find(list, id) == list.end()) {
            list.push_back(id);
            settingsDirty = true;
        }
        return id;
    };

    // Each ILSA item: the item here it is, or a new one.
    std::vector<MenuItem> fromFile;
    fromFile.reserve(std::size_t(fileItems.size()));
    std::vector<std::int64_t> fileCost;   // each ILSA item's cost in cents (0: none), beside fromFile
    fileCost.reserve(std::size_t(fileItems.size()));
    std::vector<std::vector<std::size_t>> filesFor(had);   // item here -> the ILSA items that are it
    for (const QVariant &v : fileItems) {
        MenuItem f = menuItemFromJson(QJsonObject::fromVariantMap(v.toMap()));
        fileCost.push_back(std::max<std::int64_t>(0, std::llround(v.toMap().value(u"cost"_s).toDouble() * 100.0)));
        const std::size_t at = fromFile.size();
        std::size_t match = SIZE_MAX;
        for (const std::string &b : f.barcodes)
            if (const auto it = byCode.find(b); it != byCode.end()) {
                match = it->second;
                break;
            }
        if (match == SIZE_MAX)
            if (const auto it = byId.find(f.id); it != byId.end())
                match = it->second;
        if (match != SIZE_MAX) {
            if (match < had)
                filesFor[match].push_back(at);
            fromFile.push_back(std::move(f));
            continue;
        }
        if (f.barcodes.empty()) {   // nothing to know it by next time: not added (no duplicates)
            ++skipped;
            row(u"skipped"_s, f, upcOf(f), QString(), tr("no barcode of its own"));
            fromFile.push_back(std::move(f));
            continue;
        }
        MenuItem item = f;
        item.id = !f.id.empty() && !ids.contains(f.id) ? f.id
                                                        : freeId(qs(f.name), [&](const std::string &x) { return ids.contains(x); });
        item.family = categoryFor(f.family);
        item.soldOutToday = false;
        item.image.clear();
        item.modifierGroups.clear();
        if (fileCost.back() > 0)   // ILSA's cost
            setCostCents(item, fileCost.back());
        // A new item's tobacco scan data maker and type, from the store's fill rules (UPC prefix, department).
        core::scandata::fillItem(item, scanRules, s_->settings.menuCategories);
        ids.insert(item.id);
        byId.emplace(item.id, s_->menu.size());
        for (const std::string &b : item.barcodes)
            byCode.emplace(b, s_->menu.size());
        ++added;
        row(u"added"_s, item, upcOf(f), QString(), format(item.price));
        s_->menu.push_back(std::move(item));
        if (s_->sink)
            s_->sink->saveMenuItem(s_->menu.back(), int(s_->menu.size()) - 1);
        fromFile.push_back(std::move(f));
    }

    // The items here that ILSA has: price and new barcodes; the rest only reported.
    QVariantList shareOut;   // the prices and costs changed, for the stores that take their prices from here
    const auto share = [&](const MenuItem &m, const char *field, std::int64_t before, std::int64_t after) {
        if (m.barcodes.empty() || !itemIsRetail(m))
            return;
        shareOut.append(QVariantMap{{u"upc"_s, qs(m.barcodes.front())}, {u"item"_s, qs(m.name)}, {u"field"_s, QString::fromLatin1(field)},
                                    {u"before"_s, before > 0 || QLatin1StringView(field) == u"price" ? qs(core::mass::centsText(before)) : QString()},
                                    {u"after"_s, qs(core::mass::centsText(after))}});
    };
    for (std::size_t i = 0; i < had; ++i) {
        MenuItem &m = s_->menu[i];
        const auto &hits = filesFor[i];
        if (hits.empty()) {
            // Gone from ILSA: one of its departments' items (with a barcode) no ILSA item is now.
            if (!m.isModifier && !m.barcodes.empty() && fileDepartments.contains(categoryName.value(m.family).toCaseFolded())) {
                ++gone;
                row(u"gone"_s, m, qs(m.barcodes.front()), QString(), QString());
            }
            continue;
        }
        const MenuItem &first = fromFile[hits.front()];
        const QString upc = upcOf(first);
        bool changed = false;
        // Several ILSA items on this one item (merged here): its price only when they agree.
        if (std::ranges::all_of(hits, [&](std::size_t h) { return fromFile[h].price == first.price; })) {
            if (m.price != first.price) {
                ++prices;
                row(u"price"_s, m, upc, format(m.price), format(first.price));
                share(m, "price", m.price.cents(), first.price.cents());
                m.price = first.price;
                changed = true;
            }
        } else {
            ++conflicts;
            QStringList each;
            for (std::size_t h : hits)
                each << upcOf(fromFile[h]) + u' ' + format(fromFile[h].price);
            row(u"conflict"_s, m, upc, format(m.price), each.join(u", "_s));
        }
        // Its cost follows ILSA's when ILSA has one (all its ILSA items agreeing); an empty ILSA cost
        // never clears the cost here. Past sales keep the cost they were rung at.
        if (const std::int64_t cost = fileCost[hits.front()];
            cost > 0 && std::ranges::all_of(hits, [&](std::size_t h) { return fileCost[h] == cost; })) {
            if (const std::int64_t was = costCents(m); was != cost) {
                ++costs;
                row(u"cost"_s, m, upc, was > 0 ? format(Money::fromCents(was)) : QString(), format(Money::fromCents(cost)));
                share(m, "cost", was, cost);
                setCostCents(m, cost);
                changed = true;
            }
        }
        for (std::size_t h : hits) {
            const MenuItem &f = fromFile[h];
            for (const std::string &b : f.barcodes) {
                const auto it = byCode.find(b);
                if (it != byCode.end())
                    continue;   // its own already, or another item's: left there
                m.barcodes.push_back(b);
                byCode.emplace(b, i);
                ++barcodes;
                row(u"barcode"_s, m, upcOf(f), QString(), qs(b));
                changed = true;
            }
            // Its purchase unit (owner 2026-11-30: no pack was linked to its carton): ILSA's, on an item with
            // no Parent UPC link yet. A link set here is never changed.
            const auto parentOf = [](const MenuItem &x) {
                return std::ranges::find_if(x.recipe, [](const RecipeLine &rl) { return rl.ingredientId.starts_with("__parent__:"); });
            };
            // ILSA's link later changed there (owner 2026-11-30: fixed in ILSA): followed when this item still has the
            // link ILSA sent last time (lastLinks, by ILSA's UPC); a link set or changed here is never touched.
            const auto linkText = [](const RecipeLine &rl) {
                return QString::number(rl.quantity) + u" in "_s + qs(rl.ingredientId.substr(11));
            };
            const QString key = upcOf(f);
            const auto fp = parentOf(f);
            const auto mp = std::ranges::find_if(m.recipe, [](const RecipeLine &rl) { return rl.ingredientId.starts_with("__parent__:"); });
            const QString was = lastLinks.value(key).toString();
            if (fp != f.recipe.end())
                ilsaLinks.insert(key, linkText(*fp));
            if (fp != f.recipe.end() && mp == m.recipe.end()) {
                m.recipe.push_back(*fp);
                ++links;
                row(u"link"_s, m, key, QString(), linkText(*fp));
                changed = true;
            } else if (mp != m.recipe.end() && !was.isEmpty() && linkText(*mp) == was
                       && (fp == f.recipe.end() || linkText(*fp) != was)) {
                const QString before = linkText(*mp);
                if (fp != f.recipe.end())
                    *mp = *fp;
                else
                    m.recipe.erase(mp);   // ILSA took its link off
                ++links;
                row(u"link"_s, m, key, before, fp != f.recipe.end() ? linkText(*fp) : tr("(none)"));
                changed = true;
            }
            if (qs(m.name) != qs(f.name)) {
                ++names;
                row(u"name"_s, m, upcOf(f), qs(m.name), qs(f.name));
            }
            const MenuCategory *dept = fileCategory.value(f.family);
            const QString deptName = dept ? qs(dept->name) : qs(f.family);
            if (categoryName.value(m.family).toCaseFolded() != deptName.toCaseFolded()) {
                ++departments;
                row(u"department"_s, m, upcOf(f), categoryName.value(m.family, qs(m.family)), deptName);
            }
            if (m.taxClass != f.taxClass) {
                ++taxes;
                row(u"tax"_s, m, upcOf(f), qs(toString(m.taxClass)), qs(toString(f.taxClass)));
            }
        }
        if (changed && s_->sink)
            s_->sink->saveMenuItem(m, int(i));
    }

    // The Changes report: by "ILSA sync" (the first 40, then how many more).
    int logged = 0;
    const auto change = [&](const QString &item, const QString &field, const QString &before, const QString &after) {
        Change c{++s_->lastChangeId, now(), s_->day.id, "ILSA sync", ss(tr("Menu")), ss(item), ss(field),
                 ss(before.left(300)), ss(after.left(300))};
        s_->changesToday.push_back(c);
        if (s_->sink)
            s_->sink->saveChange(c);
    };
    for (const QVariant &v : rows) {
        const QVariantMap r = v.toMap();
        const QString kind = r.value(u"kind"_s).toString();
        if (kind != u"added" && kind != u"price" && kind != u"cost" && kind != u"barcode")
            continue;
        if (++logged > 40)
            continue;
        if (kind == u"added")
            change(r.value(u"item"_s).toString(), QString(), QString(), tr("Added, %1").arg(r.value(u"after"_s).toString()));
        else if (kind == u"price")
            change(r.value(u"item"_s).toString(), tr("Price"), r.value(u"before"_s).toString(), r.value(u"after"_s).toString());
        else if (kind == u"cost")
            change(r.value(u"item"_s).toString(), tr("Cost"), r.value(u"before"_s).toString(), r.value(u"after"_s).toString());
        else
            change(r.value(u"item"_s).toString(), tr("Barcode"), QString(), tr("Added %1").arg(r.value(u"after"_s).toString()));
    }
    if (logged > 40)
        change(QString(), QString(), QString(), tr("ILSA sync (and %1 more changes)").arg(logged - 40));
    if (!shareOut.isEmpty())
        sendChangeSetToStores({{u"format"_s, u"viewtouch-change-set"_s}, {u"version"_s, 1},
                               {u"id"_s, QDateTime::fromMSecsSinceEpoch(now()).toString(u"yyyyMMdd-HHmmss-zzz"_s) + u"-ilsa"_s},
                               {u"label"_s, tr("ILSA price book sync")}, {u"who"_s, u"ILSA sync"_s}, {u"why"_s, QString()},
                               {u"at"_s, qint64(now())}, {u"undoOf"_s, QString()}, {u"changes"_s, shareOut}});

    // One save of what changed, one new menu for every screen.
    if (settingsDirty)
        settingsChanged();
    if (links)
        change(QString(), tr("Parent UPC"), QString(), tr("%1 items linked to their carton / box (ILSA)").arg(links));
    if (added || prices || costs || barcodes || links) {
        menuChanged();
        emit notice(tr("ILSA price book: %1 new items, %2 price changes.").arg(added).arg(prices));
    }
    return {{u"ok"_s, true}, {u"exported"_s, file.value(u"exported"_s)}, {u"items"_s, int(fileItems.size())},
            {u"added"_s, added}, {u"prices"_s, prices}, {u"costs"_s, costs}, {u"barcodes"_s, barcodes}, {u"names"_s, names},
            {u"departments"_s, departments}, {u"taxes"_s, taxes}, {u"gone"_s, gone}, {u"conflicts"_s, conflicts},
            {u"skipped"_s, skipped}, {u"links"_s, links}, {u"ilsaLinks"_s, ilsaLinks}, {u"rows"_s, rows}};
}

// Several items at once (the Menu Builder's Select): the same change to
// each ({family, buttonColor, available}), or removed; one Undo step.
bool PosService::changeMenuItems(const QStringList &ids, const QVariantMap &changes)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    for (const QString &id : ids)
        if (!findItem(id))
            return fail(tr("'%1' is not on the menu.").arg(id));
    // Sold Out / For Sale only: the store's daily business (a manager's). Anything else to a retail item, or
    // a move into a Retail category: the price book's.
    const bool onlyAvailable = changes.size() == 1 && changes.contains(u"available"_s);
    if (!onlyAvailable && !requirePriceBook([&] {
            if (changes.contains(u"family"_s) && priceBookCategory(ss(changes.value(u"family"_s).toString())))
                return true;
            const auto scopes = scopesNow();
            return std::ranges::any_of(ids, [&](const QString &id) { return inPriceBook(*findItem(id), scopes); });
        }))
        return false;
    const PriceBookGrant priceBookAsked(this);
    const MenuStep step(this, tr("Change %n item(s)", "", int(ids.size())));
    for (const QString &id : ids) {
        QVariantMap card = changes;
        card.insert(u"id"_s, id);
        card.insert(u"name"_s, qs(findItem(id)->name));
        if (!saveMenuItemCard(card))
            return false;
    }
    emit notice(tr("%n item(s) changed", "", int(ids.size())));
    return true;
}

bool PosService::removeMenuItems(const QStringList &ids)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    for (const QString &id : ids)
        if (!findItem(id))
            return fail(tr("'%1' is not on the menu.").arg(id));
    if (!requirePriceBook([&] {
            const auto scopes = scopesNow();
            return std::ranges::any_of(ids, [&](const QString &id) { return inPriceBook(*findItem(id), scopes); });
        }))
        return false;
    const PriceBookGrant priceBookAsked(this);
    const MenuStep step(this, tr("Remove %n item(s)", "", int(ids.size())));
    for (const QString &id : ids)
        if (!deleteMenuItemCard(id))
            return false;
    emit notice(tr("%n item(s) removed from the menu", "", int(ids.size())));
    return true;
}

bool PosService::deleteMenuItemCard(const QString &id)
{
    if (!require(perm::Manager, tr("Changing the menu")))
        return false;
    const MenuStep step(this, tr("Remove an item"));
    auto &menu = s_->menu;
    const auto it = std::ranges::find_if(menu, [&](const MenuItem &m) { return qs(m.id) == id; });
    if (it == menu.end())
        return fail(tr("'%1' is not on the menu.").arg(id));
    if (!requirePriceBook([&] { return priceBookItem(*it); }))
        return false;
    const QString name = qs(it->name);
    const std::string onIt = onItGroupId(it->id), sizes = sizeGroupId(it->id);
    menu.erase(it);
    if (s_->sink)
        s_->sink->deleteMenuItem(ss(id));
    if (std::erase_if(s_->settings.modifierGroups, [&](const ModifierGroup &g) { return g.id == onIt || g.id == sizes; }) > 0)
        settingsChanged();
    menuChanged();
    emit notice(tr("%1 removed from the menu").arg(name));
    return true;
}

} // namespace vt::app
