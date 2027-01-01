#include <catch2/catch_test_macros.hpp>

#include "pos_fixture.hh"
#include "app/pos_json.hh"
#include "storage/pos_store.hh"
#include "qt_catch.hh"
#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include <random>

using namespace Qt::StringLiterals;
using namespace vt;
using vt::app::PosService;

// The Menu Builder: categories, an item's card, what's on it.

namespace {

QVariantMap category(PosService &pos, const QString &id)
{
    for (const QVariant &c : pos.menuCategories())
        if (c.toMap()[u"id"_s] == id)
            return c.toMap();
    return {};
}

QVariantMap item(PosService &pos, const QString &name)
{
    for (const QVariant &m : pos.menuItems())
        if (m.toMap()[u"name"_s] == name)
            return m.toMap();
    return {};
}

} // namespace

TEST_CASE("Menu Builder: a category, then an item in it with what's on it", "[menubuilder]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveCategory({{u"name"_s, u"Tacos"_s}, {u"color"_s, u"#b83232"_s},
                              {u"periods"_s, QStringList{u"lunch"_s, u"dinner"_s}},
                              {u"printer"_s, u"kitchen"_s}, {u"station"_s, u"grill"_s}}));
    QVariantMap tacos = category(pos, u"tacos"_s);
    REQUIRE_FALSE(tacos.isEmpty());
    CHECK(tacos[u"color"_s] == u"#b83232"_s);
    CHECK(tacos[u"periods"_s].toStringList() == QStringList{u"lunch"_s, u"dinner"_s});
    CHECK_FALSE(pos.saveCategory({{u"name"_s, u"tacos"_s}}));   // already one

    // Every meal: all day.
    REQUIRE(pos.saveCategory({{u"id"_s, u"tacos"_s}, {u"name"_s, u"Tacos"_s},
                              {u"periods"_s, QStringList{u"breakfast"_s, u"lunch"_s, u"dinner"_s}}}));
    CHECK(category(pos, u"tacos"_s)[u"periods"_s].toStringList().isEmpty());

    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Carne Asada"_s}, {u"price"_s, u"3.50"_s}, {u"family"_s, u"tacos"_s},
                                  {u"onIt"_s, u"Cilantro, Onion, Salsa Verde"_s}, {u"groups"_s, QStringList{u"salad-protein"_s}}}));
    const QVariantMap asada = item(pos, u"Carne Asada"_s);
    REQUIRE_FALSE(asada.isEmpty());
    CHECK(asada[u"price"_s] == u"$3.50"_s);
    CHECK(asada[u"station"_s] == u"grill"_s);                    // its category's
    CHECK(asada[u"onIt"_s].toStringList() == QStringList{u"Cilantro"_s, u"Onion"_s, u"Salsa Verde"_s});
    CHECK(asada[u"groups"_s].toStringList() == QStringList{u"salad-protein"_s});
    CHECK_FALSE(pos.saveMenuItemCard({{u"name"_s, u"carne asada"_s}, {u"price"_s, 4}, {u"family"_s, u"tacos"_s}}));
    CHECK_FALSE(pos.saveMenuItemCard({{u"name"_s, u"Al Pastor"_s}, {u"price"_s, u"abc"_s}, {u"family"_s, u"tacos"_s}}));
    CHECK_FALSE(pos.saveMenuItemCard({{u"name"_s, u"Al Pastor"_s}, {u"price"_s, 3}}));   // which category?

    // Ordered: what's on it can be had No / Lite / Extra / on the Side.
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    REQUIRE(pos.addItem(asada[u"id"_s].toString()));
    const QVariantList groups = pos.choosingInfo()[u"groups"_s].toList();
    REQUIRE(groups.size() == 2);
    const QVariantMap onIt = groups[0].toMap();
    CHECK(onIt[u"included"_s].toBool());
    REQUIRE(pos.setChoice(onIt[u"id"_s].toString(), 1, u"no"_s));   // no onion
    REQUIRE(pos.finishChoosing());
    CHECK(pos.lines()[0].toMap()[u"modifiers"_s].toList().size() == 1);
    pos.releaseCheck();

    // Changing what's on it; the category can't go while it has items.
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, asada[u"id"_s]}, {u"name"_s, u"Carne Asada"_s}, {u"onIt"_s, QStringList{u"Cilantro"_s}}}));
    CHECK(item(pos, u"Carne Asada"_s)[u"onIt"_s].toStringList() == QStringList{u"Cilantro"_s});
    CHECK_FALSE(pos.deleteCategory(u"tacos"_s));
    REQUIRE(pos.deleteMenuItemCard(asada[u"id"_s].toString()));
    CHECK(item(pos, u"Carne Asada"_s).isEmpty());
    CHECK_FALSE(pos.shared()->settings.modifierGroup("on-" + asada[u"id"_s].toString().toStdString()));
    REQUIRE(pos.deleteCategory(u"tacos"_s));
    CHECK(category(pos, u"tacos"_s).isEmpty());
}

TEST_CASE("Menu Builder: categories in order; moving an item takes its kitchen along", "[menubuilder]")
{
    PosService pos(test::seedPosData(true), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const auto order = [&] {
        QStringList ids;
        for (const QVariant &c : pos.menuCategories())
            ids << c.toMap()[u"id"_s].toString();
        return ids;
    };
    const int burgers = int(order().indexOf(u"burgers"_s));
    REQUIRE(pos.moveCategory(u"burgers"_s, -1));
    CHECK(order().indexOf(u"burgers"_s) == burgers - 1);

    // Coffee (drinks: the bar) moved to Breakfast Plates (the kitchen).
    const QVariantMap coffee = item(pos, u"Coffee"_s);
    REQUIRE(coffee[u"printer"_s] == u"bar"_s);
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, coffee[u"id"_s]}, {u"name"_s, u"Coffee"_s}, {u"family"_s, u"breakfast"_s}}));
    CHECK(item(pos, u"Coffee"_s)[u"printer"_s] == u"kitchen"_s);
    CHECK(item(pos, u"Coffee"_s)[u"family"_s] == u"breakfast"_s);

    // Choice groups list who uses them.
    for (const QVariant &g : pos.choiceGroups())
        if (g.toMap()[u"id"_s] == u"temperature"_s) {
            CHECK(g.toMap()[u"rule"_s] == u"Pick 1"_s);
            CHECK(g.toMap()[u"usedBy"_s].toStringList().contains(u"Classic Burger"_s));
        }

    // Not a manager: no.
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1111"_s));
    CHECK_FALSE(pos.saveCategory({{u"name"_s, u"Pies"_s}}));
}

TEST_CASE("Menu Builder: a choice group made, used, changed, removed", "[menubuilder][choices]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const auto group = [&](const QString &name) {
        for (const QVariant &g : pos.choiceGroups())
            if (g.toMap()[u"name"_s] == name)
                return g.toMap();
        return QVariantMap{};
    };
    const QVariantList options{QVariantMap{{u"name"_s, u"Pico de gallo"_s}, {u"price"_s, u""_s}},
                               QVariantMap{{u"name"_s, u"Salsa Verde"_s}, {u"price"_s, u"0.50"_s}},
                               QVariantMap{{u"name"_s, u""_s}},   // a row left empty
                               QVariantMap{{u"name"_s, u"Onion"_s}, {u"included"_s, true}}};
    REQUIRE(pos.saveChoiceGroup({{u"name"_s, u"Salsa"_s}, {u"min"_s, 1}, {u"max"_s, 1}, {u"askHow"_s, true},
                                 {u"options"_s, options}}));
    QVariantMap salsa = group(u"Salsa"_s);
    REQUIRE_FALSE(salsa.isEmpty());
    CHECK(salsa[u"rule"_s] == u"Pick 1"_s);
    CHECK(salsa[u"options"_s].toList().size() == 3);
    CHECK(salsa[u"options"_s].toList()[1].toMap()[u"price"_s].toDouble() == 0.5);
    CHECK(salsa[u"options"_s].toList()[2].toMap()[u"included"_s].toBool());
    CHECK_FALSE(pos.saveChoiceGroup({{u"name"_s, u"Bad"_s}, {u"options"_s, QVariantList{QVariantMap{{u"name"_s, u"A"_s}, {u"price"_s, u"x"_s}}}}}));
    CHECK_FALSE(pos.saveChoiceGroup({{u"name"_s, u"Empty"_s}, {u"options"_s, QVariantList{}}}));
    CHECK_FALSE(pos.saveChoiceGroup({{u"name"_s, u"Twice"_s},
                                     {u"options"_s, QVariantList{QVariantMap{{u"name"_s, u"A"_s}}, QVariantMap{{u"name"_s, u"a"_s}}}}}));

    // On an item's card; changed to "up to 2"; removed: the item stops asking.
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, u"classic-burger"_s}, {u"name"_s, u"Classic Burger"_s},
                                  {u"groups"_s, QStringList{u"temperature"_s, salsa[u"id"_s].toString()}}}));
    CHECK(group(u"Salsa"_s)[u"usedBy"_s].toStringList() == QStringList{u"Classic Burger"_s});
    REQUIRE(pos.saveChoiceGroup({{u"id"_s, salsa[u"id"_s]}, {u"name"_s, u"Salsa"_s}, {u"min"_s, 0}, {u"max"_s, 2},
                                 {u"options"_s, options}}));
    CHECK(group(u"Salsa"_s)[u"rule"_s] == u"Up to 2"_s);
    REQUIRE(pos.deleteChoiceGroup(salsa[u"id"_s].toString()));
    CHECK(group(u"Salsa"_s).isEmpty());
    for (const core::MenuItem &m : pos.shared()->menu)
        if (m.id == "classic-burger")
            CHECK(std::ranges::find(m.modifierGroups, salsa[u"id"_s].toString().toStdString()) == m.modifierGroups.end());
}

TEST_CASE("Menu Builder: many items typed at once, in any of the usual ways", "[menubuilder][fast]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    // A new category, then items several ways; another category's line.
    const int added = pos.addMenuItemsFromText(u"burgers"_s,
        u"Tacos: Carne Asada 3.50, Al Pastor $3.25, Pollo - 3\n"
        u"Lengua 4,25\n"
        u"\n"
        u"Drinks: Horchata 2.75\n"
        u"Agua Fresca 2.50"_s);
    CHECK(added == 6);
    const auto priceOf = [&](const QString &name) {
        for (const QVariant &m : pos.menuItems())
            if (m.toMap()[u"name"_s] == name)
                return m.toMap()[u"family"_s].toString() + u' ' + m.toMap()[u"price"_s].toString();
        return QString();
    };
    CHECK(priceOf(u"Carne Asada"_s) == u"tacos $3.50"_s);
    CHECK(priceOf(u"Al Pastor"_s) == u"tacos $3.25"_s);
    CHECK(priceOf(u"Pollo"_s) == u"tacos $3.00"_s);
    CHECK(priceOf(u"Lengua"_s) == u"tacos $4.25"_s);   // a comma for the cents
    CHECK(priceOf(u"Horchata"_s) == u"drinks $2.75"_s);
    CHECK(priceOf(u"Agua Fresca"_s) == u"drinks $2.50"_s);

    // In the category chosen; one without a price says which; already there: skipped.
    CHECK(pos.addMenuItemsFromText(u"tacos"_s, u"Barbacoa 3.75\nCarne Asada 3.50"_s) == 1);
    CHECK(pos.addMenuItemsFromText(u"tacos"_s, u"Suadero\nChorizo 3"_s) == 0);   // nothing added: Suadero has no price
    CHECK(priceOf(u"Chorizo"_s).isEmpty());
    CHECK(pos.addMenuItemsFromText({}, u"Mole 9"_s) == 0);                        // which category?
}

TEST_CASE("Menu Builder: Duplicate copies an item with its choices and what's on it", "[menubuilder][fast]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Fish Tacos"_s}, {u"price"_s, u"13.50"_s}, {u"family"_s, u"plates"_s},
                                  {u"onIt"_s, u"cabbage, crema"_s}, {u"groups"_s, QStringList{u"dressing"_s}}}));
    QString id;
    for (const QVariant &m : pos.menuItems())
        if (m.toMap()[u"name"_s] == u"Fish Tacos"_s)
            id = m.toMap()[u"id"_s].toString();
    REQUIRE(pos.duplicateMenuItem(id));
    QVariantMap copy;
    for (const QVariant &m : pos.menuItems())
        if (m.toMap()[u"name"_s] == u"Fish Tacos 2"_s)
            copy = m.toMap();
    REQUIRE_FALSE(copy.isEmpty());
    CHECK(copy[u"price"_s] == u"$13.50"_s);
    CHECK(copy[u"onIt"_s].toStringList() == QStringList{u"cabbage"_s, u"crema"_s});
    CHECK(copy[u"groups"_s].toStringList() == QStringList{u"dressing"_s});
    // Its own What's on it: changing it doesn't change the original's.
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, copy[u"id"_s]}, {u"name"_s, u"Shrimp Tacos"_s}, {u"onIt"_s, u"slaw"_s}}));
    for (const QVariant &m : pos.menuItems())
        if (m.toMap()[u"name"_s] == u"Fish Tacos"_s)
            CHECK(m.toMap()[u"onIt"_s].toStringList() == QStringList{u"cabbage"_s, u"crema"_s});
}

TEST_CASE("Menu Builder: an item or a category moved to an exact place", "[menubuilder][drag]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const auto burgers = [&] {
        QStringList ids;
        for (const QVariant &m : pos.menuItems())
            if (m.toMap()[u"family"_s] == u"burgers"_s && !m.toMap()[u"modifier"_s].toBool())
                ids << m.toMap()[u"id"_s].toString();
        return ids;
    };
    const QStringList before = burgers();
    REQUIRE(before.first() == u"classic-burger"_s);
    REQUIRE(pos.moveMenuItemTo(u"classic-burger"_s, 3));
    QStringList expected = before;
    expected.move(0, 3);
    CHECK(burgers() == expected);
    REQUIRE(pos.moveMenuItemTo(u"classic-burger"_s, 0));
    CHECK(burgers() == before);
    // The other categories' items keep their places.
    CHECK(pos.shared()->menu.front().id == "classic-burger");

    const auto order = [&] {
        QStringList ids;
        for (const QVariant &c : pos.menuCategories())
            ids << c.toMap()[u"id"_s].toString();
        return ids;
    };
    REQUIRE(pos.moveCategoryTo(u"drinks"_s, 0));
    CHECK(order().first() == u"drinks"_s);
}

#include "app/menu_import.hh"
#include "layoutcontroller.hh"
#include "layout_fixture.hh"

#include <QTemporaryDir>

TEST_CASE("Menu import: the usual spreadsheet shapes", "[menubuilder][import]")
{
    using app::readMenuCsv;
    // A header in any order, quotes, a $ and a thousands comma.
    auto r = readMenuCsv(u"Category,Item,Price,Description\n"
                         u"Tacos,Carne Asada,$3.50,\"Steak, onion, cilantro\"\n"
                         u"Platters,\"Family Pack \"\"Big\"\"\",\"1,250.00\",\n"
                         u",,,\n"
                         u"Tacos,Nachos,,\n"_s);
    REQUIRE(r.items.size() == 2);
    CHECK(r.items[0].name == u"Carne Asada"_s);
    CHECK(r.items[0].price == 3.5);
    CHECK(r.items[0].category == u"Tacos"_s);
    CHECK(r.items[0].description == u"Steak, onion, cilantro"_s);
    CHECK(r.items[1].name == u"Family Pack \"Big\""_s);
    CHECK(r.items[1].price == 1250.0);
    CHECK(r.problems == QStringList{u"Row 5: no price for Nachos"_s});

    // No header: name, price, category. Semicolons and a comma for the cents.
    r = readMenuCsv(u"Horchata;2,75;Bebidas\r\nAgua de Jamaica;2,50;Bebidas\r\n"_s);
    REQUIRE(r.items.size() == 2);
    CHECK(r.items[0].price == 2.75);
    CHECK(r.items[1].category == u"Bebidas"_s);

    // Tabs; Spanish headers; what's on it.
    r = readMenuCsv(u"Nombre\tPrecio\tCategoría\tIngredientes\nTorta\t9.00\tTortas\tfrijol, aguacate\n"_s);
    REQUIRE(r.items.size() == 1);
    CHECK(r.items[0].category == u"Tortas"_s);
    CHECK(r.items[0].onIt == u"frijol, aguacate"_s);
    CHECK(r.columns.contains(u"onIt"_s));
}

TEST_CASE("Menu import: the store's item sheet (cost, UPCs, item #, tax, maker, groups, prints to)", "[menubuilder][import]")
{
    // The template sent to the owner: Cost before Price must never become the price.
    const app::MenuImport r = app::readMenuCsv(
        u"Name,Cost,Price,Category,UPC,More UPCs,Item #,Tax,Maker,Product group,Sub group,Prints to,Notes\n"
        "EXAMPLE BOURBON 1.5OZ,2.40,11.00,Whiskey,,,310,Alcohol,Example Distillery,Bourbon,,Bar,a note\n"
        "EXAMPLE SODA 12OZ,0.95,3.50,Beverages,16165009116,036000291452,,Food,Example Soda Co,Soda,Root Beer,Bar,\n"
        "EXAMPLE CIGAR,6.10,12.50,Premium Cigars,036000291469,,,Merchandise,Example Cigars,Robusto,Maduro,,\n"_s);
    REQUIRE(r.problems.isEmpty());
    REQUIRE(r.items.size() == 3);
    CHECK(r.items[0].price == 11.0);
    CHECK(r.items[0].cost == u"2.40"_s);
    CHECK(r.items[0].number == u"310"_s);
    CHECK(r.items[1].moreBarcodes == u"036000291452"_s);
    CHECK(r.items[2].printer.isEmpty());

    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    QVariantList rows;
    for (const app::ImportedItem &i : r.items) {
        QVariantMap row{{u"name"_s, i.name}, {u"price"_s, i.price}, {u"category"_s, i.category},
                        {u"barcodes"_s, (i.barcode + u' ' + i.moreBarcodes).trimmed()}, {u"cost"_s, i.cost},
                        {u"number"_s, i.number}, {u"tax"_s, i.tax}, {u"maker"_s, i.maker},
                        {u"productGroup"_s, i.productGroup}, {u"subGroup"_s, i.subGroup}, {u"printer"_s, i.printer}};
        rows << row;
    }
    CHECK(pos.importMenuRows(rows, QString(), false) == 3);
    const auto item = [&](const QString &name) {
        for (const core::MenuItem &m : pos.shared()->menu)
            if (QString::fromStdString(m.name) == name)
                return m;
        return core::MenuItem{};
    };
    const core::MenuItem bourbon = item(u"EXAMPLE BOURBON 1.5OZ"_s);
    CHECK(bourbon.price.cents() == 1100);
    CHECK(bourbon.taxClass == core::TaxClass::Alcohol);
    CHECK(bourbon.number == "310");
    CHECK(bourbon.printer == "bar");
    CHECK(bourbon.manufacturer == "Example Distillery");
    CHECK(bourbon.productGroup == "Bourbon");
    CHECK(std::ranges::any_of(bourbon.recipe, [](const core::RecipeLine &l) { return l.ingredientId == "__cost__" && l.quantity == 2.4; }));
    const core::MenuItem soda = item(u"EXAMPLE SODA 12OZ"_s);   // its UPC lost its 0 in the sheet: both forms
    CHECK(soda.barcodes == std::vector<std::string>{"16165009116", "016165009116", "036000291452"});
    CHECK(soda.subGroup == "Root Beer");
    const core::MenuItem cigar = item(u"EXAMPLE CIGAR"_s);
    CHECK(cigar.taxClass == core::TaxClass::Merchandise);
    CHECK(cigar.printer.empty());                                // Prints to blank: no ticket
}

TEST_CASE("Cigar size: length as typed (6 1/8, 6.125, 6⅛, 6+), ring gauges, saved and shown", "[menubuilder][cigar]")
{
    CHECK(app::cigarLengthFrom(u"6 1/8"_s) == 6.125);
    CHECK(app::cigarLengthFrom(u"6-1/8"_s) == 6.125);
    CHECK(app::cigarLengthFrom(u"6.125"_s) == 6.125);
    CHECK(app::cigarLengthFrom(u"6\u215B"_s) == 6.125);
    CHECK(app::cigarLengthFrom(u"6+"_s) == 6.125);           // the ILSA names' eighth
    CHECK(app::cigarLengthFrom(u"5\u00BD"_s) == 5.5);
    CHECK(app::cigarLengthFrom(u"7"_s) == 7.0);
    CHECK(app::cigarLengthFrom(u""_s) == 0.0);
    CHECK(app::cigarLengthFrom(u"long"_s) < 0);
    CHECK(app::cigarLengthText(6.125) == u"6 1/8"_s);
    CHECK(app::cigarLengthText(4.5) == u"4 1/2"_s);
    CHECK(app::cigarLengthText(7) == u"7"_s);
    CHECK(app::cigarLengthText(0).isEmpty());

    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"EXAMPLE DIADEMA"_s}, {u"price"_s, u"14.00"_s}, {u"family"_s, u"burgers"_s},
                                  {u"length"_s, u"6 1/8"_s}, {u"ringGauge"_s, u"52"_s}, {u"ringGauge2"_s, u"60"_s}}));
    const auto it = std::ranges::find_if(pos.shared()->menu, [](const core::MenuItem &m) { return m.name == "EXAMPLE DIADEMA"; });
    REQUIRE(it != pos.shared()->menu.end());
    CHECK(it->length == 6.125);
    CHECK(it->ringGauge == 52);
    CHECK(it->ringGauge2 == 60);
    const core::MenuItem back = app::menuItemFromJson(app::toJson(*it));   // kept as saved
    CHECK(back.length == 6.125);
    CHECK(back.ringGauge2 == 60);
    for (const QVariant &v : pos.menuItems())
        if (v.toMap()[u"name"_s] == u"EXAMPLE DIADEMA"_s) {
            CHECK(v.toMap()[u"length"_s] == u"6 1/8"_s);
            CHECK(v.toMap()[u"ringGauge2"_s] == u"60"_s);
        }
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, QString::fromStdString(it->id)}, {u"name"_s, u"EXAMPLE DIADEMA"_s},
                                      {u"length"_s, u"long"_s}}));
}

TEST_CASE("Menu import: into the menu, categories made, prices updated if asked", "[menubuilder][import]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QVariantList rows{
        QVariantMap{{u"name"_s, u"Carne Asada"_s}, {u"price"_s, 3.5}, {u"category"_s, u"Tacos"_s}, {u"onIt"_s, u"onion, cilantro"_s}},
        QVariantMap{{u"name"_s, u"Al Pastor"_s}, {u"price"_s, 3.25}, {u"category"_s, u"tacos"_s}},
        QVariantMap{{u"name"_s, u"Classic Burger"_s}, {u"price"_s, 12.0}},   // already on the menu
        QVariantMap{{u"name"_s, u"Garden Burger"_s}, {u"price"_s, 11.0}}};   // no category: the one chosen
    CHECK(pos.importMenuRows(rows, u"burgers"_s, false) == 3);
    const auto item = [&](const QString &name) {
        for (const QVariant &m : pos.menuItems())
            if (m.toMap()[u"name"_s] == name)
                return m.toMap();
        return QVariantMap{};
    };
    CHECK(item(u"Carne Asada"_s)[u"family"_s] == u"tacos"_s);
    CHECK(item(u"Al Pastor"_s)[u"family"_s] == u"tacos"_s);              // the same category, any case
    CHECK(item(u"Carne Asada"_s)[u"onIt"_s].toStringList() == QStringList{u"onion"_s, u"cilantro"_s});
    CHECK(item(u"Garden Burger"_s)[u"family"_s] == u"burgers"_s);
    CHECK(item(u"Classic Burger"_s)[u"price"_s] == u"$11.50"_s);         // left as it was
    CHECK(pos.importMenuRows({rows[2]}, u"burgers"_s, true) == 1);       // the new price, asked for
    CHECK(item(u"Classic Burger"_s)[u"price"_s] == u"$12.00"_s);
}

TEST_CASE("Menu import: reading the file on this device", "[menubuilder][import]")
{
    QTemporaryDir dir;
    QFile csv(dir.filePath(u"menu.csv"_s));
    REQUIRE(csv.open(QIODevice::WriteOnly));
    csv.write("Item,Price,Category\nCaf\xe9 de Olla,2.50,Drinks\n");   // Latin-1, as older spreadsheets save
    csv.close();
    auto l = test::loadTestLayout();
    REQUIRE(l);
    LayoutController c(*l);
    QVariantMap read = c.readMenuFile(QUrl::fromLocalFile(csv.fileName()));
    REQUIRE(read[u"items"_s].toList().size() == 1);
    CHECK(read[u"items"_s].toList()[0].toMap()[u"name"_s] == u"Café de Olla"_s);
    QFile xlsx(dir.filePath(u"menu.xlsx"_s));
    REQUIRE(xlsx.open(QIODevice::WriteOnly));
    xlsx.write("PK\x03\x04 a spreadsheet");
    xlsx.close();
    read = c.readMenuFile(QUrl::fromLocalFile(xlsx.fileName()));
    CHECK(read[u"error"_s].toString().contains(u"CSV"_s));
}

TEST_CASE("Starter menus: added alongside, ready to order", "[menubuilder][templates]")
{
    PosService pos(test::seedPosData(true), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QVariantList templates = pos.menuTemplates();
    REQUIRE(templates.size() == 4);
    const int before = int(pos.menuItems().size());
    for (const QVariant &t : templates) {
        INFO(t.toMap()[u"id"_s].toString().toStdString());
        REQUIRE(pos.applyMenuTemplate(t.toMap()[u"id"_s].toString()));
    }
    CHECK(pos.menuItems().size() > before + 30);   // those already on the menu (Classic Burger, Fries...) skipped
    QVariantMap taco, latte;
    for (const QVariant &m : pos.menuItems()) {
        if (m.toMap()[u"name"_s] == u"Carne Asada Taco"_s)
            taco = m.toMap();
        if (m.toMap()[u"name"_s] == u"Latte"_s)
            latte = m.toMap();
    }
    REQUIRE_FALSE(taco.isEmpty());
    CHECK(taco[u"price"_s] == u"$3.50"_s);
    CHECK(taco[u"onIt"_s].toStringList() == QStringList{u"onion"_s, u"cilantro"_s});
    CHECK(taco[u"station"_s] == u"grill"_s);
    CHECK(latte[u"printer"_s] == u"bar"_s);
    // Applied again: nothing doubled.
    const auto count = pos.menuItems().size();
    REQUIRE(pos.applyMenuTemplate(u"taqueria"_s));
    CHECK(pos.menuItems().size() == count);
    // A taco orders, asks its salsa and tortilla, and can be had No onion.
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    REQUIRE(pos.addItem(taco[u"id"_s].toString()));
    QStringList asked;
    for (const QVariant &g : pos.choosingInfo()[u"groups"_s].toList())
        asked << g.toMap()[u"name"_s].toString();
    CHECK(asked.contains(u"Salsa"_s));
    CHECK(asked.contains(u"Tortilla"_s));
    CHECK_FALSE(pos.finishChoosing());   // salsa and tortilla are required
}

TEST_CASE("Ready to go: the starter menu is; mistakes are caught", "[menubuilder][check]")
{
    PosService pos(test::seedPosData(true), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const auto problems = [&](bool seriousOnly) {
        QStringList out;
        for (const QVariant &p : pos.menuProblems())
            if (!seriousOnly || p.toMap()[u"serious"_s].toBool())
                out << p.toMap()[u"text"_s].toString();
        return out;
    };
    INFO(problems(false).join(u"\n"_s).toStdString());
    CHECK(problems(true).isEmpty());

    // Mistakes.
    auto &menu = pos.shared()->menu;
    menu[0].printer = "pizza-oven";
    menu[1].modifierGroups.push_back("gone");
    menu[2].name = menu[3].name;
    pos.shared()->settings.modifierGroups.push_back({"empty", "Salsa", 1, 1, {}, false, false});
    REQUIRE(pos.saveCategory({{u"name"_s, u"Desserts"_s}}));
    const QStringList found = problems(false);
    INFO(found.join(u"\n"_s).toStdString());
    CHECK(found.filter(u"pizza-oven"_s).size() == 1);
    CHECK(found.filter(u"choice group that's gone"_s).size() == 1);
    CHECK(found.filter(u"There are two"_s).size() == 1);
    CHECK(found.filter(u"Salsa has no options"_s).size() == 1);
    CHECK(found.filter(u"Desserts has no items yet"_s).size() == 1);
    CHECK(problems(true).size() == 3);   // an empty category is a note; the kitchen prints pizza-oven's
    CHECK(problems(true).filter(u"pizza-oven"_s).isEmpty());

    // No kitchen printer to take them: they print nowhere.
    auto &printers = pos.shared()->settings.printers;
    std::erase_if(printers, [](const core::PrinterConfig &p) { return p.id == "kitchen"; });
    REQUIRE_FALSE(printers.empty());
    CHECK(problems(true).filter(u"pizza-oven"_s).size() == 1);
    // A store with no printers at all (kitchen screens): nothing to say.
    printers.clear();
    CHECK(problems(false).filter(u"printer"_s).isEmpty());
}

TEST_CASE("Menu Builder: prices typed with a comma", "[menubuilder]")
{
    PosService pos(test::seedPosData(true), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const auto priceOf = [&](const QString &name) {
        for (const auto &m : pos.shared()->menu)
            if (QString::fromStdString(m.name) == name)
                return m.price.cents();
        return decltype(pos.shared()->menu.front().price.cents())(-1);
    };
    const QString family = QString::fromStdString(pos.shared()->menu.front().family);
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Churros"_s}, {u"price"_s, u"3,50"_s}, {u"family"_s, family}}));
    CHECK(priceOf(u"Churros"_s) == 350);
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Party Tray"_s}, {u"price"_s, u"$1,250.00"_s}, {u"family"_s, family}}));
    CHECK(priceOf(u"Party Tray"_s) == 125000);
    CHECK_FALSE(pos.saveMenuItemCard({{u"name"_s, u"Flan"_s}, {u"price"_s, u"cheap"_s}, {u"family"_s, family}}));
}

// Prints what the check finds in a store's database: VTM_PROBLEMS_DB=<file>.
TEST_CASE("Ready to go: a store's database", "[.][problemsdb]")
{
    const QByteArray path = qgetenv("VTM_PROBLEMS_DB");
    REQUIRE_FALSE(path.isEmpty());
    vt::storage::PosStore store(QString::fromLocal8Bit(path));
    QString error;
    REQUIRE(store.open(&error));
    QStringList errors;
    auto data = store.load(&errors);
    REQUIRE(data);
    PosService pos(std::move(*data), nullptr);
    for (const QVariant &p : pos.menuProblems())
        WARN((p.toMap()[u"serious"_s].toBool() ? "SERIOUS " : "note ") << p.toMap()[u"text"_s].toString().toStdString());
}

TEST_CASE("Printers: what was learned about one is kept, until its address changes", "[print][learned]")
{
    PosService pos(test::seedPosData(true), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    auto &printers = pos.shared()->settings.printers;
    REQUIRE_FALSE(printers.empty());
    const int at = 0;
    printers[at].type = "network";
    printers[at].host = "192.168.1.101";
    printers[at].reportsStatus = true;
    CHECK(app::settingsFromJson(app::toJson(pos.shared()->settings)).printers[at].reportsStatus);   // stored
    QVariantMap record = app::toJson(printers[at]).toVariantMap();
    record.remove(u"reportsStatus"_s);                    // the form doesn't have it
    record[u"name"_s] = u"Kitchen Epson"_s;
    REQUIRE(pos.adminSave(u"printers"_s, at, record));
    CHECK(printers[at].reportsStatus);                    // renamed: the same printer
    record[u"host"_s] = u"192.168.88.40"_s;
    REQUIRE(pos.adminSave(u"printers"_s, at, record));
    CHECK_FALSE(printers[at].reportsStatus);              // another address: maybe another printer
}

TEST_CASE("Sent by a screen: reports and settings only for managers", "[security][managersonly]")
{
    PosService pos(test::seedPosData(true), nullptr);
    const auto ask = [&](const QString &m, const QVariantList &a) {
        QVariant out;
        pos.invoke(m, a, [&](const QVariant &v) { out = v; });
        return out;
    };
    REQUIRE(pos.loginWithPin(u"2222"_s));   // a server
    CHECK(ask(u"adminRecords"_s, {u"employees"_s}).toList().isEmpty());
    CHECK(ask(u"adminFields"_s, {u"store"_s}).toList().isEmpty());
    CHECK(ask(u"adminNewRecord"_s, {u"employees"_s}).toMap().isEmpty());
    CHECK(ask(u"report"_s, {u"sales"_s, 0}).toMap().value(u"rows"_s).toList().isEmpty());
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1234"_s));   // a manager
    CHECK_FALSE(ask(u"adminRecords"_s, {u"employees"_s}).toList().isEmpty());
    CHECK_FALSE(ask(u"report"_s, {u"sales"_s, 0}).toMap().value(u"title"_s).toString().contains(u"managers"_s));
}

TEST_CASE("Menu Builder: undo, a change at a time; not over a change made elsewhere", "[menubuilder][menuundo]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(true), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const auto menu0 = pos.shared()->menu;
    const auto groups0 = pos.shared()->settings.modifierGroups;
    CHECK(pos.menuUndoText().isEmpty());

    // A starter menu: many saves, one step.
    REQUIRE(pos.applyMenuTemplate(u"pizza"_s));
    CHECK(pos.menuUndoText() == u"Starter menu"_s);
    REQUIRE(pos.deleteMenuItemCard(u"classic-burger"_s));
    CHECK(pos.menuUndoText() == u"Remove an item"_s);
    // A save that changes nothing: no step.
    const QString name = QString::fromStdString(pos.shared()->menu.front().name);
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, QString::fromStdString(pos.shared()->menu.front().id)}, {u"name"_s, name}}));
    CHECK(pos.menuUndoText() == u"Remove an item"_s);

    REQUIRE(pos.undoMenuChange());
    CHECK(pos.findItem(u"classic-burger"_s));          // back, and stored again
    CHECK(sink.savedMenuIds().contains(u"classic-burger"_s));
    CHECK(pos.menuUndoText() == u"Starter menu"_s);
    REQUIRE(pos.undoMenuChange());
    CHECK(pos.shared()->menu == menu0);                 // as it was, choice groups too
    CHECK(pos.shared()->settings.modifierGroups == groups0);
    CHECK_FALSE(pos.undoMenuChange());                  // nothing more

    // Changed elsewhere since (Manager -> Menu): not undone over it.
    REQUIRE(pos.saveCategory({{u"name"_s, u"Desserts"_s}}));
    pos.shared()->menu.front().price = vt::Money::fromCents(1);   // as another editor would
    CHECK_FALSE(pos.undoMenuChange());
    CHECK(pos.menuUndoText().isEmpty());
    CHECK(pos.shared()->menu.front().price.cents() == 1);

    // Only managers.
    REQUIRE(pos.saveCategory({{u"name"_s, u"Sides"_s}}));
    pos.logout();
    REQUIRE(pos.loginWithPin(u"2222"_s));
    CHECK_FALSE(pos.undoMenuChange());
}

TEST_CASE("Menu Builder: the card's More settings; many prices at once", "[menubuilder][cardmore]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QString id = u"classic-burger"_s;
    const QString name = item(pos, u"Classic Burger"_s)[u"name"_s].toString();
    REQUIRE(name == u"Classic Burger"_s);

    REQUIRE(pos.saveMenuItemCard({{u"id"_s, id}, {u"name"_s, name}, {u"kitchenName"_s, u" CLASSIC "_s},
                                  {u"number"_s, u"904"_s}, {u"prepMinutes"_s, u"12"_s}, {u"takeoutPrice"_s, u"$13.25"_s},
                                  {u"periodPrices"_s, QVariantMap{{u"dinner"_s, u"14.50"_s}, {u"lunch"_s, u""_s}}},
                                  {u"buttonColor"_s, u"#b83232"_s}, {u"taxClass"_s, u"alcohol"_s},
                                  {u"description"_s, u"Two patties"_s}}));
    const core::MenuItem *m = pos.findItem(id);
    REQUIRE(m);
    CHECK(m->kitchenName == "CLASSIC");
    CHECK(m->number == "904");
    CHECK(m->prepMinutes == 12);
    CHECK(m->takeoutPrice.cents() == 1325);
    CHECK(m->periodPrices.size() == 1);
    CHECK(m->periodPrices.at("dinner").cents() == 1450);
    CHECK(m->buttonColor == "#b83232");
    CHECK(m->taxClass == core::TaxClass::Alcohol);
    CHECK(m->description == "Two patties");
    CHECK(sink.savedMenuIds().contains(id));
    // Read back the way the card shows it.
    const QVariantMap shown = item(pos, name);
    CHECK(shown[u"kitchenName"_s] == u"CLASSIC"_s);
    CHECK(shown[u"prepMinutes"_s].toInt() == 12);
    CHECK(shown[u"takeoutPrice"_s] == u"13.25"_s);
    CHECK(shown[u"periodPrices"_s].toMap() == QVariantMap{{u"dinner"_s, u"14.50"_s}});

    // Mistakes are refused, nothing changed.
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, u"cheeseburger"_s}, {u"name"_s, u"Cheeseburger"_s}, {u"number"_s, u"904"_s}}));
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, id}, {u"name"_s, name}, {u"number"_s, u"1a"_s}}));
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, id}, {u"name"_s, name}, {u"prepMinutes"_s, u"soon"_s}}));
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, id}, {u"name"_s, name}, {u"periodPrices"_s, QVariantMap{{u"brunch"_s, u"9"_s}}}}));
    CHECK(pos.findItem(id)->number == "904");
    // Emptied: back to the regular price, learned kitchen time, no number.
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, id}, {u"name"_s, name}, {u"number"_s, u""_s}, {u"prepMinutes"_s, u""_s},
                                  {u"takeoutPrice"_s, u""_s}, {u"periodPrices"_s, QVariantMap{{u"dinner"_s, u""_s}}}}));
    CHECK(pos.findItem(id)->number.empty());
    CHECK(pos.findItem(id)->prepMinutes == 0);
    CHECK(pos.findItem(id)->takeoutPrice.cents() == 0);
    CHECK(pos.findItem(id)->periodPrices.empty());

    // Prices…: as previewed, its other prices too; one Undo step.
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, u"cheeseburger"_s}, {u"name"_s, u"Cheeseburger"_s}, {u"takeoutPrice"_s, u"9.00"_s},
                                  {u"periodPrices"_s, QVariantMap{{u"lunch"_s, u"10.00"_s}}}}));
    const qint64 classic = pos.findItem(id)->price.cents(), cheese = pos.findItem(u"cheeseburger"_s)->price.cents();
    REQUIRE(pos.setMenuPrices({QVariantMap{{u"id"_s, id}, {u"price"_s, u"20.00"_s}},
                               QVariantMap{{u"id"_s, u"cheeseburger"_s}, {u"price"_s, u"21.05"_s}, {u"takeoutPrice"_s, u"9.90"_s},
                                           {u"periodPrices"_s, QVariantMap{{u"lunch"_s, u"11.00"_s}}}}}));
    CHECK(pos.findItem(id)->price.cents() == 2000);
    CHECK(pos.findItem(u"cheeseburger"_s)->price.cents() == 2105);
    CHECK(pos.findItem(u"cheeseburger"_s)->takeoutPrice.cents() == 990);
    CHECK(pos.findItem(u"cheeseburger"_s)->periodPrices.at("lunch").cents() == 1100);
    CHECK(pos.menuUndoText() == u"Change 2 prices"_s);
    REQUIRE(pos.undoMenuChange());
    CHECK(pos.findItem(id)->price.cents() == classic);
    CHECK(pos.findItem(u"cheeseburger"_s)->price.cents() == cheese);
    CHECK(pos.findItem(u"cheeseburger"_s)->periodPrices.at("lunch").cents() == 1000);
    // One gone or a bad price: nothing changes.
    CHECK_FALSE(pos.setMenuPrices({QVariantMap{{u"id"_s, id}, {u"price"_s, u"1.00"_s}},
                                   QVariantMap{{u"id"_s, u"no-such"_s}, {u"price"_s, u"2.00"_s}}}));
    CHECK_FALSE(pos.setMenuPrices({QVariantMap{{u"id"_s, id}, {u"price"_s, u"cheap"_s}}}));
    CHECK_FALSE(pos.setMenuPrices({QVariantMap{{u"id"_s, id}, {u"price"_s, u"1.00"_s},
                                               {u"periodPrices"_s, QVariantMap{{u"dinner"_s, u"2.00"_s}}}}}));   // it has none
    CHECK(pos.findItem(id)->price.cents() == classic);
    // Only managers.
    pos.logout();
    REQUIRE(pos.loginWithPin(u"2222"_s));
    CHECK_FALSE(pos.setMenuPrices({QVariantMap{{u"id"_s, id}, {u"price"_s, u"1.00"_s}}}));
}

TEST_CASE("Colors the store mixed: newest first, a dozen kept, stored", "[menubuilder][colors]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK_FALSE(pos.addCustomColor(u"blue"_s));
    REQUIRE(pos.addCustomColor(u"#ABCDEF"_s));
    REQUIRE(pos.addCustomColor(u"#123456"_s));
    REQUIRE(pos.addCustomColor(u"#abcdef"_s));             // again: first, once
    CHECK(pos.customColors() == QStringList{u"#abcdef"_s, u"#123456"_s});
    for (int i = 0; i < 20; ++i)
        REQUIRE(pos.addCustomColor(u"#0000%1"_s.arg(i, 2, 10, QChar(u'0'))));
    CHECK(pos.customColors().size() == 12);
    CHECK(pos.customColors().front() == u"#000019"_s);
    // With the store's settings.
    const auto back = app::settingsFromJson(app::toJson(pos.shared()->settings));
    CHECK(back.customColors == pos.shared()->settings.customColors);
    pos.logout();
    REQUIRE(pos.loginWithPin(u"2222"_s));
    CHECK_FALSE(pos.addCustomColor(u"#ffffff"_s));
}

TEST_CASE("Menu Builder: a category's buttons: their size, photos, prices", "[menubuilder][categorylook]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveCategory({{u"id"_s, u"burgers"_s}, {u"name"_s, u"Burgers"_s}, {u"buttonSize"_s, u"large"_s},
                              {u"photos"_s, true}, {u"hidePrice"_s, true}}));
    const QVariantMap c = category(pos, u"burgers"_s);
    CHECK(c[u"buttonSize"_s] == u"large"_s);
    CHECK(c[u"photos"_s].toBool());
    CHECK(c[u"hidePrice"_s].toBool());
    CHECK_FALSE(pos.saveCategory({{u"id"_s, u"burgers"_s}, {u"name"_s, u"Burgers"_s}, {u"buttonSize"_s, u"huge"_s}}));
    // Kept with the store's settings, and in a menu file for another store.
    const auto back = app::settingsFromJson(app::toJson(pos.shared()->settings));
    const auto it = std::ranges::find_if(back.menuCategories, [](const core::MenuCategory &x) { return x.id == "burgers"; });
    REQUIRE(it != back.menuCategories.end());
    CHECK(it->buttonSize == "large");
    CHECK(it->photos);
    CHECK(it->hidePrice);
    bool exported = false;
    for (const QVariant &x : pos.menuExport()[u"categories"_s].toList())
        if (x.toMap()[u"id"_s] == u"burgers"_s)
            exported = x.toMap()[u"buttonSize"_s] == u"large"_s && x.toMap()[u"hidePrice"_s].toBool();
    CHECK(exported);
    // Back to fitting.
    REQUIRE(pos.saveCategory({{u"id"_s, u"burgers"_s}, {u"name"_s, u"Burgers"_s}, {u"buttonSize"_s, u""_s}}));
    CHECK(category(pos, u"burgers"_s)[u"buttonSize"_s] == u""_s);
}

TEST_CASE("Menu Builder: several items changed or removed at once, one Undo", "[menubuilder][several]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QStringList two{u"classic-burger"_s, u"cheeseburger"_s};
    REQUIRE(pos.changeMenuItems(two, {{u"family"_s, u"salads"_s}, {u"buttonColor"_s, u"#123456"_s}}));
    for (const QString &id : two) {
        CHECK(pos.findItem(id)->family == "salads");
        CHECK(pos.findItem(id)->buttonColor == "#123456");
    }
    CHECK(pos.menuUndoText() == u"Change 2 items"_s);
    REQUIRE(pos.changeMenuItems(two, {{u"available"_s, false}}));
    CHECK_FALSE(pos.findItem(u"cheeseburger"_s)->available);
    REQUIRE(pos.undoMenuChange());
    REQUIRE(pos.undoMenuChange());
    CHECK(pos.findItem(u"cheeseburger"_s)->family == "burgers");
    CHECK(pos.findItem(u"cheeseburger"_s)->buttonColor.empty());
    // One not there: nothing changes.
    CHECK_FALSE(pos.changeMenuItems({u"classic-burger"_s, u"no-such"_s}, {{u"family"_s, u"salads"_s}}));
    CHECK(pos.findItem(u"classic-burger"_s)->family == "burgers");
    CHECK_FALSE(pos.removeMenuItems({u"classic-burger"_s, u"no-such"_s}));
    CHECK(pos.findItem(u"classic-burger"_s));

    REQUIRE(pos.removeMenuItems(two));
    CHECK_FALSE(pos.findItem(u"classic-burger"_s));
    CHECK_FALSE(pos.findItem(u"cheeseburger"_s));
    CHECK(pos.menuUndoText() == u"Remove 2 items"_s);
    REQUIRE(pos.undoMenuChange());
    CHECK(pos.findItem(u"classic-burger"_s));
    CHECK(pos.findItem(u"cheeseburger"_s));
}

TEST_CASE("Menu Builder: an item's section and what comes before it", "[menubuilder][sections]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, u"veggie-burger"_s}, {u"name"_s, u"Veggie Burger"_s},
                                  {u"section"_s, u"  Meatless  "_s}, {u"breakBefore"_s, u"row"_s}}));
    CHECK(pos.findItem(u"veggie-burger"_s)->section == "Meatless");
    CHECK(pos.findItem(u"veggie-burger"_s)->breakBefore == "row");
    CHECK(item(pos, u"Veggie Burger"_s)[u"section"_s] == u"Meatless"_s);
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, u"veggie-burger"_s}, {u"name"_s, u"Veggie Burger"_s}, {u"breakBefore"_s, u"page"_s}}));
    const core::MenuItem back = app::menuItemFromJson(app::toJson(*pos.findItem(u"veggie-burger"_s)));
    CHECK(back.section == "Meatless");
    CHECK(back.breakBefore == "row");
    // A copy: its section, not the space before.
    REQUIRE(pos.duplicateMenuItem(u"veggie-burger"_s));
    for (const core::MenuItem &m : pos.shared()->menu)
        if (m.name == "Veggie Burger 2") {
            CHECK(m.section == "Meatless");
            CHECK(m.breakBefore.empty());
        }
    REQUIRE(pos.saveCategory({{u"id"_s, u"burgers"_s}, {u"name"_s, u"Burgers"_s}, {u"shades"_s, true}}));
    CHECK(category(pos, u"burgers"_s)[u"shades"_s].toBool());
}

TEST_CASE("Colors…: every category's color at once, one Undo", "[menubuilder][themes]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QString before = category(pos, u"salads"_s)[u"color"_s].toString();
    REQUIRE(pos.setCategoryColors({{u"burgers"_s, u"#E53935"_s}, {u"salads"_s, u"#43a047"_s}}));
    CHECK(category(pos, u"burgers"_s)[u"color"_s] == u"#e53935"_s);
    CHECK(category(pos, u"salads"_s)[u"color"_s] == u"#43a047"_s);
    CHECK(pos.menuUndoText() == u"Category colors"_s);
    CHECK_FALSE(pos.setCategoryColors({{u"burgers"_s, u"red"_s}}));
    CHECK_FALSE(pos.setCategoryColors({{u"nope"_s, u"#000000"_s}}));
    REQUIRE(pos.undoMenuChange());
    CHECK(category(pos, u"salads"_s)[u"color"_s] == before);
}

TEST_CASE("Menu Builder: sizes in one step, asked when it's ordered", "[menubuilder][sizes]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    // An item that asks for nothing yet.
    QString id;
    for (const core::MenuItem &m : pos.shared()->menu)
        if (!m.isModifier && m.modifierGroups.empty() && m.available && !m.byWeight && m.ticketCapacity == 0) {
            id = QString::fromStdString(m.id);
            break;
        }
    REQUIRE_FALSE(id.isEmpty());
    const QString name = QString::fromStdString(pos.findItem(id)->name);
    CHECK_FALSE(pos.setItemSizes(id, {QVariantMap{{u"name"_s, u"Large"_s}, {u"price"_s, u"4"_s}}}));   // one isn't sizes
    CHECK_FALSE(pos.setItemSizes(id, {QVariantMap{{u"name"_s, u"Large"_s}, {u"price"_s, u"4"_s}},
                                      QVariantMap{{u"name"_s, u"large"_s}, {u"price"_s, u"5"_s}}}));
    REQUIRE(pos.setItemSizes(id, {QVariantMap{{u"name"_s, u"Small"_s}, {u"price"_s, u"3.00"_s}},
                                  QVariantMap{{u"name"_s, u"Large"_s}, {u"price"_s, u"4.50"_s}},
                                  QVariantMap{{u"name"_s, u""_s}, {u"price"_s, u""_s}}}));   // an empty row: left out
    const core::MenuItem *m = pos.findItem(id);
    CHECK(m->price.cents() == 300);
    REQUIRE(m->modifierGroups.size() == 1);
    CHECK(m->modifierGroups.front() == "size-" + m->id);
    const QVariantMap shown = item(pos, name);
    CHECK(shown[u"groups"_s].toStringList().isEmpty());                      // not one of the shared ones
    REQUIRE(shown[u"sizes"_s].toList().size() == 2);
    CHECK(shown[u"sizes"_s].toList()[1].toMap()[u"price"_s] == u"4.50"_s);
    for (const QVariant &g : pos.choiceGroups())
        if (g.toMap()[u"id"_s] == u"size-"_s + id)
            CHECK(g.toMap()[u"own"_s].toBool());
    // Its card saved with other choices: the size is still asked first.
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, id}, {u"name"_s, name}, {u"onIt"_s, u"ice"_s}}));
    CHECK(pos.findItem(id)->modifierGroups.front() == "size-" + id.toStdString());

    // Ordered: the size asked; Large is 4.50.
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(id);
    pos.chooseOption(u"size-"_s + id, 1);
    pos.finishChoosing();
    REQUIRE(pos.lines().size() == 1);
    CHECK(pos.totals()[u"subtotal"_s].toString() == u"$4.50"_s);
    pos.releaseCheck();

    // Copied: its own sizes; removed: they go too.
    REQUIRE(pos.duplicateMenuItem(id));
    const core::MenuItem *copy = pos.findItem(name + u" 2"_s);
    REQUIRE(copy);
    CHECK(copy->modifierGroups.front() == "size-" + copy->id);
    CHECK(pos.shared()->settings.modifierGroup("size-" + copy->id));
    const std::string copyId = copy->id;
    REQUIRE(pos.deleteMenuItemCard(QString::fromStdString(copyId)));
    CHECK_FALSE(pos.shared()->settings.modifierGroup("size-" + copyId));
    // None again: one size.
    REQUIRE(pos.setItemSizes(id, {}));
    CHECK_FALSE(pos.shared()->settings.modifierGroup("size-" + id.toStdString()));
    CHECK(pos.findItem(id)->price.cents() == 300);
}

TEST_CASE("Prices set for later: put on the menu when they're due", "[menubuilder][scheduledprices]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    qint64 clock = QDateTime(QDate::currentDate(), QTime(15, 0)).toMSecsSinceEpoch();
    pos.shared()->setClock([&] { return clock; });
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const qint64 classic = pos.findItem(u"classic-burger"_s)->price.cents();
    const qint64 monday = clock + 3 * 86'400'000;
    const QVariantList up{QVariantMap{{u"id"_s, u"classic-burger"_s}, {u"price"_s, u"20.00"_s}},
                          QVariantMap{{u"id"_s, u"cheeseburger"_s}, {u"price"_s, u"21.00"_s}}};
    CHECK_FALSE(pos.schedulePrices(up, clock - 1, u"Too late"_s));
    CHECK_FALSE(pos.schedulePrices({QVariantMap{{u"id"_s, u"nope"_s}, {u"price"_s, u"1"_s}}}, monday, u"x"_s));
    REQUIRE(pos.schedulePrices(up, monday, u"Burgers +10%"_s));
    REQUIRE(pos.priceChanges().size() == 1);
    CHECK(pos.priceChanges()[0].toMap()[u"label"_s] == u"Burgers +10%"_s);
    CHECK(pos.priceChanges()[0].toMap()[u"count"_s].toInt() == 2);
    // Kept with the store's settings.
    CHECK(app::settingsFromJson(app::toJson(pos.shared()->settings)).priceChanges == pos.shared()->settings.priceChanges);

    pos.applyDuePriceChanges();                                    // not yet
    CHECK(pos.findItem(u"classic-burger"_s)->price.cents() == classic);
    // A second one, canceled.
    REQUIRE(pos.schedulePrices(up, monday + 1000, u"Oops"_s));
    REQUIRE(pos.cancelPriceChange(pos.priceChanges()[1].toMap()[u"id"_s].toLongLong()));
    CHECK(pos.priceChanges().size() == 1);
    // Cheeseburger taken off the menu meanwhile: the rest still change.
    REQUIRE(pos.deleteMenuItemCard(u"cheeseburger"_s));

    clock = monday + 5000;
    pos.logout();                                                  // nobody needs to be there
    pos.applyDuePriceChanges();
    CHECK(pos.findItem(u"classic-burger"_s)->price.cents() == 2000);
    CHECK(pos.priceChanges().isEmpty());
    CHECK(sink.savedMenuIds().contains(u"classic-burger"_s));
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK(pos.menuUndoText() == u"Burgers +10%"_s);                 // and taken back like any change
    // Only managers set them.
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1111"_s));
    CHECK_FALSE(pos.schedulePrices(up, clock + 86'400'000, u"x"_s));
}

TEST_CASE("Choices priced by size: extra cheese costs more on a Large", "[menubuilder][sizeprices]")
{
    test::RecordingSink sink;
    PosService pos(test::seedPosData(), &sink);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    QString id;
    for (const core::MenuItem &m : pos.shared()->menu)
        if (!m.isModifier && m.modifierGroups.empty() && m.available && !m.byWeight && m.ticketCapacity == 0) {
            id = QString::fromStdString(m.id);
            break;
        }
    REQUIRE_FALSE(id.isEmpty());
    const QString name = QString::fromStdString(pos.findItem(id)->name);
    REQUIRE(pos.setItemSizes(id, {QVariantMap{{u"name"_s, u"Small"_s}, {u"price"_s, u"8.00"_s}},
                                  QVariantMap{{u"name"_s, u"Large"_s}, {u"price"_s, u"10.00"_s}}}));
    CHECK_FALSE(pos.saveChoiceGroup({{u"name"_s, u"Add"_s}, {u"min"_s, 0}, {u"max"_s, 0},
                                     {u"options"_s, QVariantList{QVariantMap{{u"name"_s, u"Cheese"_s}, {u"price"_s, u"1"_s},
                                                                             {u"sizePrices"_s, QVariantMap{{u"Large"_s, u"lots"_s}}}}}}}));
    REQUIRE(pos.saveChoiceGroup({{u"name"_s, u"Add"_s}, {u"min"_s, 0}, {u"max"_s, 0},
                                 {u"options"_s, QVariantList{QVariantMap{{u"name"_s, u"Cheese"_s}, {u"price"_s, u"1.00"_s},
                                                                         {u"sizePrices"_s, QVariantMap{{u"Large"_s, u"1.50"_s}, {u"Small"_s, u""_s}}}},
                                                             QVariantMap{{u"name"_s, u"Bacon"_s}, {u"price"_s, u"2.00"_s}}}}}));
    QString add;
    for (const QVariant &g : pos.choiceGroups())
        if (g.toMap()[u"name"_s] == u"Add"_s) {
            add = g.toMap()[u"id"_s].toString();
            CHECK(g.toMap()[u"options"_s].toList()[0].toMap()[u"sizePrices"_s].toMap() == QVariantMap{{u"large"_s, u"1.50"_s}});
        }
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, id}, {u"name"_s, name}, {u"groups"_s, QStringList{add}}}));
    // Kept with the store's settings.
    const auto back = app::settingsFromJson(app::toJson(pos.shared()->settings));
    CHECK(back.modifierGroup(add.toStdString())->options[0].sizePrices.at("large").cents() == 150);

    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(id);
    const QString size = u"size-"_s + id;
    pos.chooseOption(add, 0);                                     // cheese before the size: $1.00
    CHECK(pos.totals()[u"subtotal"_s].toString() == u"$9.00"_s);
    pos.chooseOption(size, 1);                                    // Large: $10 + cheese $1.50
    CHECK(pos.totals()[u"subtotal"_s].toString() == u"$11.50"_s);
    pos.chooseOption(add, 1);                                     // bacon: the same on every size
    CHECK(pos.totals()[u"subtotal"_s].toString() == u"$13.50"_s);
    pos.chooseOption(size, 0);                                    // back to Small: cheese $1.00
    CHECK(pos.totals()[u"subtotal"_s].toString() == u"$11.00"_s);
    // The choices screen shows the price for the size chosen.
    pos.chooseOption(size, 1);
    for (const QVariant &g : pos.choosingInfo()[u"groups"_s].toList())
        if (g.toMap()[u"id"_s] == add)
            CHECK(g.toMap()[u"options"_s].toList()[0].toMap()[u"price"_s] == u"$1.50"_s);
    REQUIRE(pos.finishChoosing());
}

TEST_CASE("Barcodes: on an item's card, one item's each; scanned: an item, a coupon, a gift card", "[menubuilder][barcode]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    // Scanned into the card's field: several, commas or spaces between.
    QVariantMap card{{u"id"_s, u"draft-beer"_s}, {u"name"_s, u"Draft Beer"_s}, {u"barcodes"_s, u"012345678905, 4006381333931"_s}};
    REQUIRE(pos.saveMenuItemCard(card));
    CHECK(pos.findItem(u"draft-beer"_s)->barcodes == std::vector<std::string>{"012345678905", "4006381333931"});
    CHECK(item(pos, u"Draft Beer"_s)[u"barcodes"_s] == u"012345678905, 4006381333931"_s);
    CHECK(pos.findItem(u"4006381333931"_s)->id == "draft-beer");
    // Another item can't have it; a barcode is letters and digits.
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, u"cobb"_s}, {u"name"_s, u"Cobb Salad"_s}, {u"barcodes"_s, u"012345678905"_s}}));
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, u"cobb"_s}, {u"name"_s, u"Cobb Salad"_s}, {u"barcodes"_s, u"12"_s}}));
    // Manager -> Menu has them too.
    int index = 0;
    const QVariantList records = pos.adminRecords(u"menu"_s);
    for (int i = 0; i < records.size(); ++i)
        if (records[i].toMap()[u"id"_s] == u"cobb"_s)
            index = i;
    QVariantMap r = records[index].toMap();
    r[u"upc"_s] = u"012345678905"_s;   // (the form's own fields: UPC, and the others under Alt UPC)
    CHECK_FALSE(pos.adminSave(u"menu"_s, index, r));
    r[u"upc"_s] = u"BOX-77"_s;
    r[u"altupc"_s] = u"BOX-78"_s;
    REQUIRE(pos.adminSave(u"menu"_s, index, r));
    CHECK(pos.findItem(u"cobb"_s)->barcodes == std::vector<std::string>{"BOX-77", "BOX-78"});
    CHECK(pos.adminRecords(u"menu"_s)[index].toMap()[u"barcodes"_s] == u"BOX-77, BOX-78"_s);
    // Kept with the menu, not copied by Duplicate.
    const core::MenuItem &beer = *pos.findItem(u"draft-beer"_s);
    CHECK(app::menuItemFromJson(app::toJson(beer)).barcodes == beer.barcodes);
    REQUIRE(pos.duplicateMenuItem(u"draft-beer"_s));
    CHECK(pos.findItem(u"Draft Beer 2"_s)->barcodes.empty());

    // Other codes: a coupon goes on the open check; a gift card is looked up.
    core::PosSettings::Promotion coupon;
    coupon.id = "five-off";
    coupon.name = "Five Off";
    coupon.code = "SAVE5";
    coupon.amount = Money::fromCents(500);
    pos.shared()->settings.promotions.push_back(coupon);
    pos.shared()->giftCards.push_back({"6006491234567890", Money::fromCents(2500), 0, {}});
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    pos.addItem(u"cobb"_s);
    CHECK(pos.scanCode(u"save5"_s) == u"coupon"_s);
    CHECK(pos.totals()[u"hasDiscount"_s] == true);
    CHECK(pos.scanCode(u"6006491234567890"_s) == u"giftCard"_s);
    CHECK(pos.giftCardInfo()[u"found"_s] == true);
    CHECK(pos.scanCode(u"99999999"_s) == u"unrecognized"_s);   // the screen says so, or offers to add it

    // A spreadsheet's Barcode (UPC) column.
    const auto read = app::readMenuCsv(u"Item,Price,Category,UPC\nChips,1.50,Snacks,028400090858\n"_s);
    REQUIRE(read.items.size() == 1);
    CHECK(read.items[0].barcode == u"028400090858"_s);
    QStringList said;
    QObject::connect(&pos, &PosService::notice, [&](const QString &m) { said << m; });
    const int imported = pos.importMenuRows({QVariantMap{{u"name"_s, u"Chips"_s}, {u"price"_s, 1.5}, {u"barcodes"_s, u"028400090858"_s}}},
                             u"burgers"_s, false);
    INFO(said.join(u" | "_s).toStdString());
    CHECK(imported == 1);
    REQUIRE(pos.findItem(u"028400090858"_s));
    CHECK(pos.findItem(u"028400090858"_s)->name == "Chips");
}

TEST_CASE("Menu import: prices that aren't amounts (NaN, infinity, 1e999) aren't read as prices", "[menubuilder][import][fuzz]")
{
    // Typed on a card: the same ("inf" was read as infinity, and rounded to cents: undefined).
    for (const char *typed : {"inf", "-inf", "nan", "1e300", "1e999", "99999999999999"})
        CHECK(app::priceCents(QString::fromLatin1(typed), u"$"_s) == -1);
    CHECK(app::priceCents(u"$11.50"_s, u"$"_s) == 1150);
    CHECK(app::priceCents(u"3,50"_s, u"$"_s) == 350);
    for (const char *price : {"NaN", "nan", "inf", "-inf", "Infinity", "1e999", "-1e999", "99999999999999", "1e308", "0x10"}) {
        INFO(price);
        const app::MenuImport csv = app::readMenuCsv(u"Item,Price\nCobb,%1\n"_s.arg(QString::fromLatin1(price)));
        for (const app::ImportedItem &i : csv.items) {
            CHECK(std::isfinite(i.price));
            CHECK(std::abs(i.price) < 1e9);
        }
    }
}

// --- a category's kind: Retail, Hospitality or Event (owner, 2026-11-23: each Menu Builder mode
// shows its own categories only) ---

namespace {

QStringList idsOfScope(PosService &pos, const QString &scope)
{
    QStringList out;
    for (const QVariant &v : pos.menuCategories())
        if (v.toMap()[u"scope"_s] == scope)
            out << v.toMap()[u"id"_s].toString();
    return out;
}

bool markedRetail(PosService &pos, const QString &name) { return item(pos, name)[u"isRetail"_s].toBool(); }
bool markedEvent(PosService &pos, const QString &name) { return item(pos, name)[u"isEvent"_s].toBool(); }

} // namespace

TEST_CASE("Category kinds: worked out for categories that don't have one yet", "[menubuilder][scope]")
{
    using core::MenuCategory;
    const auto cat = [](std::string id, std::string name, bool retailOnly = false, std::string group = {}) {
        MenuCategory c;
        c.id = std::move(id);
        c.name = std::move(name);
        c.retailOnly = retailOnly;
        c.group = std::move(group);
        return c;
    };
    // Retail: sold on the Retail screen only, or a price book department.
    CHECK(core::categoryScope(cat("premium-cigars", "PREMIUM CIGARS", true)) == "retail");
    CHECK(core::categoryScope(cat("cigarettes", "CIGARETTES", false, "CIGARETTES")) == "retail");
    // Event: a word of its name or id starting with "event" (BH's EVENT TICKETS too, though Retail-only)...
    CHECK(core::categoryScope(cat("event-tickets", "EVENT TICKETS", true)) == "event");
    CHECK(core::categoryScope(cat("events", "Events")) == "event");
    CHECK(core::categoryScope(cat("prevention", "PREVENTION", true)) == "retail");   // not a word starting with it
    // ...or most of its items are tickets.
    CHECK(core::categoryScope(cat("specials", "Specials"), 3, 2) == "event");
    CHECK(core::categoryScope(cat("specials", "Specials"), 4, 2) == "hospitality");
    // Hospitality: the rest (food and drink).
    CHECK(core::categoryScope(cat("burgers", "Burgers")) == "hospitality");
    CHECK(core::categoryScope(cat("bourbon", "Bourbon")) == "hospitality");
    // One chosen wins.
    MenuCategory chosen = cat("events", "Events");
    chosen.scope = "hospitality";
    CHECK(core::categoryScope(chosen) == "hospitality");
    chosen.scope = "nonsense";
    CHECK(core::categoryScope(chosen) == "event");

    // The categories of one kind, in the menu's order.
    std::vector<MenuCategory> list{cat("a", "Drinks"), cat("b", "PREMIUM CIGARS", true), cat("c", "Burgers"),
                                   cat("d", "EVENT TICKETS", true)};
    const auto ids = [](const std::vector<MenuCategory> &l) {
        std::vector<std::string> out;
        for (const MenuCategory &c : l)
            out.push_back(c.id);
        return out;
    };
    CHECK(ids(core::categoriesOfScope(list, {}, "hospitality")) == std::vector<std::string>{"a", "c"});
    CHECK(ids(core::categoriesOfScope(list, {}, "retail")) == std::vector<std::string>{"b"});
    CHECK(ids(core::categoriesOfScope(list, {}, "event")) == std::vector<std::string>{"d"});
}

TEST_CASE("Category kinds: kept in the settings, Retail always Retail-screen-only", "[menubuilder][scope]")
{
    core::PosSettings s;
    core::MenuCategory a;
    a.id = "drinks";
    a.name = "Drinks";
    a.scope = "event";
    core::MenuCategory b;
    b.id = "cigars";
    b.name = "Cigars";
    b.scope = "retail";   // (and Retail-only, even if a file says otherwise)
    core::MenuCategory c;
    c.id = "burgers";
    c.name = "Burgers";   // none chosen: none written
    s.menuCategories = {a, b, c};
    QJsonObject json = app::toJson(s);
    QJsonArray cats = json[u"menuCategories"_s].toArray();
    CHECK(cats[0].toObject()[u"scope"_s].toString() == u"event"_s);
    CHECK_FALSE(cats[2].toObject().contains(u"scope"_s));
    const core::PosSettings back = app::settingsFromJson(json);
    REQUIRE(back.menuCategories.size() == 3);
    CHECK(back.menuCategories[0].scope == "event");
    CHECK(back.menuCategories[1].scope == "retail");
    CHECK(back.menuCategories[1].retailOnly);
    CHECK(back.menuCategories[2].scope.empty());
    // Older settings: none, so worked out.
    QJsonObject old = cats[1].toObject();
    old.remove(u"scope"_s);
    old.insert(u"retailOnly"_s, true);
    cats[1] = old;
    json[u"menuCategories"_s] = cats;
    const core::PosSettings older = app::settingsFromJson(json);
    CHECK(older.menuCategories[1].scope.empty());
    CHECK(core::categoryScope(older.menuCategories[1]) == "retail");
}

TEST_CASE("Category kinds: each Menu Builder mode's categories, and moving one", "[menubuilder][scope]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QStringList hospitalityBefore = idsOfScope(pos, u"hospitality"_s);
    CHECK_FALSE(hospitalityBefore.isEmpty());   // the seed menu: food and drink
    CHECK(idsOfScope(pos, u"retail"_s).isEmpty());
    CHECK(idsOfScope(pos, u"event"_s) == QStringList{u"events"_s});   // the seed's Events (a ticket)

    // Made in a mode: that kind. Retail is Retail-screen-only.
    REQUIRE(pos.saveCategory({{u"name"_s, u"PREMIUM CIGARS"_s}, {u"scope"_s, u"retail"_s}}));
    REQUIRE(pos.saveCategory({{u"name"_s, u"Wine Dinners"_s}, {u"scope"_s, u"event"_s}}));
    REQUIRE(pos.saveCategory({{u"name"_s, u"EVENT TICKETS"_s}, {u"retailOnly"_s, true}}));   // none chosen: by its name
    CHECK_FALSE(pos.saveCategory({{u"name"_s, u"Odd"_s}, {u"scope"_s, u"sideways"_s}}));
    CHECK(idsOfScope(pos, u"retail"_s) == QStringList{u"premium-cigars"_s});
    CHECK(category(pos, u"premium-cigars"_s)[u"retailOnly"_s].toBool());
    CHECK(idsOfScope(pos, u"event"_s) == QStringList({u"events"_s, u"wine-dinners"_s, u"event-tickets"_s}));
    CHECK(category(pos, u"event-tickets"_s)[u"retailOnly"_s].toBool());   // still sold at the Retail counter
    CHECK(idsOfScope(pos, u"hospitality"_s) == hospitalityBefore);

    // A ticket at BH's Retail counter: found by its barcode and rung, as before.
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Cigar Night Ticket"_s}, {u"price"_s, u"40.00"_s}, {u"family"_s, u"event-tickets"_s},
                                  {u"barcodes"_s, u"200000000017"_s}, {u"isRetail"_s, true}}));
    CHECK(pos.itemForCode(u"200000000017"_s).value(u"name"_s) == u"Cigar Night Ticket"_s);
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    REQUIRE(pos.addItem(item(pos, u"Cigar Night Ticket"_s)[u"id"_s].toString()));
    REQUIRE(pos.currentCheck());
    CHECK(pos.currentCheck()->lines.size() == 1);
    const core::OrderLine &rung = pos.currentCheck()->lines.back();
    CHECK((rung.kitchenHide || (!rung.printer.empty() && rung.printer != "kitchen")));   // never the kitchen's ticket

    // Moved to another kind: its items' marks go with it; the order screens follow (Retail: off them).
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Robusto"_s}, {u"price"_s, u"12.00"_s}, {u"family"_s, u"wine-dinners"_s}}));
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Toro"_s}, {u"price"_s, u"14.00"_s}, {u"family"_s, u"wine-dinners"_s}}));
    REQUIRE(pos.saveCategory({{u"id"_s, u"wine-dinners"_s}, {u"name"_s, u"Wine Dinners"_s}, {u"scope"_s, u"retail"_s}}));
    CHECK(idsOfScope(pos, u"retail"_s).contains(u"wine-dinners"_s));
    CHECK(category(pos, u"wine-dinners"_s)[u"retailOnly"_s].toBool());
    CHECK(markedRetail(pos, u"Robusto"_s));
    CHECK_FALSE(markedEvent(pos, u"Toro"_s));
    // To Event: tickets, still retail (a ticket rung at the Retail counter stays out of the kitchen).
    REQUIRE(pos.saveCategory({{u"id"_s, u"wine-dinners"_s}, {u"name"_s, u"Wine Dinners"_s}, {u"scope"_s, u"event"_s}}));
    CHECK(markedEvent(pos, u"Robusto"_s));
    CHECK(markedRetail(pos, u"Robusto"_s));
    // To Hospitality: neither, and on the menus.
    REQUIRE(pos.saveCategory({{u"id"_s, u"wine-dinners"_s}, {u"name"_s, u"Wine Dinners"_s}, {u"scope"_s, u"hospitality"_s}}));
    CHECK_FALSE(markedEvent(pos, u"Toro"_s));
    CHECK_FALSE(markedRetail(pos, u"Toro"_s));
    CHECK_FALSE(category(pos, u"wine-dinners"_s)[u"retailOnly"_s].toBool());
    // One step: Undo puts the category and its items back.
    REQUIRE(pos.undoMenuChange());
    CHECK(markedEvent(pos, u"Toro"_s));
    CHECK(idsOfScope(pos, u"event"_s).contains(u"wine-dinners"_s));
    // Saved again in the same kind: its items stay as they are.
    REQUIRE(pos.saveCategory({{u"id"_s, u"event-tickets"_s}, {u"name"_s, u"EVENT TICKETS"_s}, {u"scope"_s, u"event"_s}}));
    CHECK_FALSE(markedEvent(pos, u"Cigar Night Ticket"_s));   // (it was never marked a ticket)
    CHECK(markedRetail(pos, u"Cigar Night Ticket"_s));
    // The old Retail-only switch on a chosen kind: the kind follows it.
    REQUIRE(pos.saveCategory({{u"id"_s, u"premium-cigars"_s}, {u"name"_s, u"PREMIUM CIGARS"_s}, {u"retailOnly"_s, false}}));
    CHECK(category(pos, u"premium-cigars"_s)[u"scope"_s] == u"hospitality"_s);
}

TEST_CASE("Category kinds: imported categories", "[menubuilder][scope]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    // A spreadsheet imported in a mode: the categories it makes are that mode's.
    REQUIRE(pos.importMenuRows({QVariantMap{{u"name"_s, u"Zen Tube"_s}, {u"price"_s, 8.99}, {u"category"_s, u"Accessories"_s},
                                            {u"scope"_s, u"retail"_s}}},
                               {}, false) == 1);
    CHECK(idsOfScope(pos, u"retail"_s) == QStringList{u"accessories"_s});
    // None given: worked out.
    REQUIRE(pos.importMenuRows({QVariantMap{{u"name"_s, u"Gala Ticket"_s}, {u"price"_s, 50.0}, {u"category"_s, u"Gala Events"_s}}},
                               {}, false) == 1);
    CHECK(idsOfScope(pos, u"event"_s) == QStringList({u"events"_s, u"gala-events"_s}));
    // A menu file carries each category's kind to the other store.
    const QVariantMap file = pos.menuExport();
    bool allKinds = true;
    for (const QVariant &c : file[u"categories"_s].toList())
        allKinds = allKinds && core::validScope(c.toMap()[u"scope"_s].toString().toStdString());
    CHECK(allKinds);
    PosService other(test::seedPosData(), nullptr);
    REQUIRE(other.loginWithPin(u"1234"_s));
    other.importMenuFile(file);
    CHECK(idsOfScope(other, u"retail"_s) == QStringList{u"accessories"_s});
    CHECK(idsOfScope(other, u"event"_s) == QStringList({u"events"_s, u"gala-events"_s}));
}

// --- a big price book department opens as a tree (owner, 2026-11-23: "pressing premium cigars on the
// menu builder is taking forever": 21,585 items were sent to the screen at once) ---

namespace {

// 20,000 items in one Retail department over four brands: ALPHA (9,000, in two product groups), BRAVO
// (9,000), CHARLIE (1,880) and DELTA (120).
app::PosData bigDepartment()
{
    app::PosData data = test::seedPosData();
    core::MenuCategory dept;
    dept.id = "big-dept";
    dept.name = "BIG DEPARTMENT";
    dept.retailOnly = true;
    dept.scope = "retail";
    data.settings.menuCategories.push_back(dept);
    for (int i = 0; i < 20000; ++i) {
        core::MenuItem m;
        m.id = "pb-" + std::to_string(i);
        const char *brand = i < 9000 ? "ALPHA" : i < 18000 ? "BRAVO" : i < 19880 ? "CHARLIE" : "DELTA";
        m.manufacturer = brand;
        m.name = std::string(brand) + " STICK " + std::to_string(i);
        m.family = "big-dept";
        m.taxClass = core::TaxClass::Merchandise;
        if (i < 9000)
            m.productGroup = i % 2 ? "TORO" : "ROBUSTO";
        m.barcodes = {std::to_string(800000000000LL + i)};
        m.price = Money::fromCents(1000);
        data.menu.push_back(m);
    }
    return data;
}

QVariantMap treeView(const QStringList &path, bool showItems, const QString &scope = u"retail"_s)
{
    return {{u"path"_s, path}, {u"showItems"_s, showItems}, {u"scope"_s, scope}};
}

QVariantList inFamily(const QVariantList &items, const QString &family)
{
    QVariantList out;
    for (const QVariant &v : items)
        if (v.toMap()[u"family"_s] == family)
            out << v;
    return out;
}

QStringList names(const QVariantList &items)
{
    QStringList out;
    for (const QVariant &v : items)
        out << v.toMap()[u"name"_s].toString();
    return out;
}

bool allNamed(const QVariantList &items, const QString &start)
{
    return std::ranges::all_of(items, [&](const QVariant &v) { return v.toMap()[u"name"_s].toString().startsWith(start); });
}

} // namespace

TEST_CASE("Menu Builder: a big department opens as a tree, and sends one level at a time", "[menubuilder][buildertree]")
{
    PosService pos(bigDepartment(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QString dept = u"big-dept"_s;
    // Closed: none of its items.
    CHECK(inFamily(pos.builderItems(), dept).isEmpty());

    // Opened: its brands with how many items each, no items yet.
    const QString before = pos.builderRevision();
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString(), treeView({}, false)));
    QVariantMap tree = pos.builderTree();
    CHECK(tree[u"tree"_s].toBool());
    CHECK(tree[u"category"_s] == dept);
    CHECK(tree[u"count"_s].toInt() == 20000);
    QVariantList children = tree[u"children"_s].toList();
    REQUIRE(children.size() == 4);
    CHECK(children[0].toMap()[u"name"_s] == u"ALPHA"_s);
    CHECK(children[0].toMap()[u"count"_s].toInt() == 9000);
    CHECK(children[3].toMap()[u"name"_s] == u"DELTA"_s);
    CHECK(children[3].toMap()[u"count"_s].toInt() == 120);
    CHECK_FALSE(tree[u"showingItems"_s].toBool());
    CHECK(inFamily(pos.builderItems(), dept).isEmpty());

    // Show Items on the whole department: at most 300, and a plain word about the rest.
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString(), treeView({}, true)));
    CHECK(pos.builderRevision() != before);
    tree = pos.builderTree();
    CHECK(tree[u"showingItems"_s].toBool());
    CHECK(inFamily(pos.builderItems(), dept).size() == PosService::kBuilderShowCap);
    CHECK(tree[u"shownIds"_s].toStringList().size() == PosService::kBuilderShowCap);
    CHECK(tree[u"note"_s].toString().contains(u"300"_s));
    CHECK(tree[u"note"_s].toString().contains(u"brand"_s));

    // A small brand: all of its items, only its, straight away (the bottom of the tree).
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString(), treeView({u"DELTA"_s}, false)));
    tree = pos.builderTree();
    QVariantList shown = inFamily(pos.builderItems(), dept);
    CHECK(shown.size() == 120);
    CHECK(allNamed(shown, u"DELTA "_s));
    CHECK(tree[u"showingItems"_s].toBool());
    CHECK(tree[u"note"_s].toString().isEmpty());
    // A big brand with no more levels: its first 300, only its.
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString(), treeView({u"BRAVO"_s}, false)));
    shown = inFamily(pos.builderItems(), dept);
    CHECK(shown.size() == PosService::kBuilderShowCap);
    CHECK(allNamed(shown, u"BRAVO "_s));
    // A brand with product groups: those next, then a product group's items.
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString(), treeView({u"ALPHA"_s}, false)));
    tree = pos.builderTree();
    CHECK(tree[u"children"_s].toList().size() == 2);
    CHECK(tree[u"levelTitle"_s] == u"Product groups"_s);
    CHECK(inFamily(pos.builderItems(), dept).isEmpty());
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString(), treeView({u"ALPHA"_s, u"TORO"_s}, false)));
    shown = inFamily(pos.builderItems(), dept);
    CHECK(shown.size() == PosService::kBuilderShowCap);
    CHECK(allNamed(shown, u"ALPHA "_s));
    // A level that's gone: as much of it as is there.
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString(), treeView({u"ALPHA"_s, u"GONE"_s}, false)));
    tree = pos.builderTree();
    CHECK(tree[u"path"_s].toStringList() == QStringList{u"ALPHA"_s});
    CHECK(tree[u"asked"_s].toStringList() == QStringList({u"ALPHA"_s, u"GONE"_s}));

    // The item on the card comes along, wherever it is.
    REQUIRE(pos.setBuilderView(dept, QString(), u"pb-5"_s, QString(), treeView({u"DELTA"_s}, false)));
    CHECK(names(inFamily(pos.builderItems(), dept)).contains(u"ALPHA STICK 5"_s));
    CHECK_FALSE(pos.builderTree()[u"shownIds"_s].toStringList().contains(u"pb-5"_s));   // (not shown among DELTA's)
}

TEST_CASE("Menu Builder: the search uses the index - a UPC exactly, names capped, this mode only", "[menubuilder][buildertree]")
{
    PosService pos(bigDepartment(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QString dept = u"big-dept"_s;
    // A UPC: the one item.
    REQUIRE(pos.setBuilderView(QString(), u"800000012345"_s, QString(), QString(), treeView({}, false)));
    QVariantMap tree = pos.builderTree();
    CHECK(tree[u"found"_s].toStringList() == QStringList{u"pb-12345"_s});
    CHECK(names(inFamily(pos.builderItems(), dept)) == QStringList{u"BRAVO STICK 12345"_s});
    // (as an EAN-13, a 0 in front)
    REQUIRE(pos.setBuilderView(QString(), u"0800000012345"_s, QString(), QString(), treeView({}, false)));
    CHECK(pos.builderTree()[u"found"_s].toStringList() == QStringList{u"pb-12345"_s});
    // A name: the first 200, and a word to type more.
    REQUIRE(pos.setBuilderView(QString(), u"stick"_s, QString(), QString(), treeView({}, false)));
    tree = pos.builderTree();
    CHECK(tree[u"found"_s].toStringList().size() == PosService::kBuilderFindCap);
    CHECK(tree[u"foundMore"_s].toBool());
    CHECK_FALSE(tree[u"foundNote"_s].toString().isEmpty());
    CHECK(inFamily(pos.builderItems(), dept).size() == PosService::kBuilderFindCap);
    REQUIRE(pos.setBuilderView(QString(), u"delta stick 1999"_s, QString(), QString(), treeView({}, false)));
    CHECK(pos.builderTree()[u"found"_s].toStringList().size() == 10);   // 19990..19999
    CHECK_FALSE(pos.builderTree()[u"foundMore"_s].toBool());
    // In Hospitality: the department isn't looked in.
    REQUIRE(pos.setBuilderView(QString(), u"800000012345"_s, QString(), QString(), treeView({}, false, u"hospitality"_s)));
    CHECK(pos.builderTree()[u"found"_s].toStringList().isEmpty());
    CHECK(inFamily(pos.builderItems(), dept).isEmpty());
}

TEST_CASE("Menu Builder: small and hospitality categories as before; an older screen still gets a big one's first items", "[menubuilder][buildertree]")
{
    PosService pos(bigDepartment(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    const QString dept = u"big-dept"_s;
    // A hospitality category: all its items straight away, no tree.
    const QString food = idsOfScope(pos, u"hospitality"_s).value(0);
    REQUIRE_FALSE(food.isEmpty());
    REQUIRE(pos.setBuilderView(food, QString(), QString(), QString(), treeView({}, false, u"hospitality"_s)));
    CHECK(inFamily(pos.builderItems(), food).size() == inFamily(pos.menuItems(), food).size());
    CHECK_FALSE(pos.builderTree()[u"tree"_s].toBool());
    CHECK_FALSE(pos.builderTree()[u"partial"_s].toBool());
    // The whole menu less the department: every other item still there.
    CHECK(pos.builderItems().size() == pos.menuItems().size() - 20000);
    // A small Retail category: all of it, no tree.
    REQUIRE(pos.saveCategory({{u"name"_s, u"LIGHTERS"_s}, {u"scope"_s, u"retail"_s}}));
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Zippo"_s}, {u"price"_s, u"22.50"_s}, {u"family"_s, u"lighters"_s}}));
    REQUIRE(pos.setBuilderView(u"lighters"_s, QString(), QString(), QString(), treeView({}, false)));
    CHECK(names(inFamily(pos.builderItems(), u"lighters"_s)) == QStringList{u"Zippo"_s});
    CHECK_FALSE(pos.builderTree()[u"tree"_s].toBool());
    // An older screen (no tree): the big department's first 300, and its search as before.
    REQUIRE(pos.setBuilderView(dept, QString(), QString(), QString()));
    CHECK(inFamily(pos.builderItems(), dept).size() == PosService::kBuilderShowCap);
    CHECK_FALSE(pos.builderTree()[u"tree"_s].toBool());
    REQUIRE(pos.setBuilderView(QString(), u"800000012345"_s, QString(), QString()));
    CHECK(names(inFamily(pos.builderItems(), dept)) == QStringList{u"BRAVO STICK 12345"_s});
}

// --- the retail price book: an admin's (perm "pricebook", owner 2026-11-24) ----------------------------

namespace {

// The starter store with Morgan (manager) as the role has it (no price book) and Alex, an admin (PIN 246810).
app::PosData priceBookStore()
{
    app::PosData d = test::seedPosData();
    for (core::Employee &e : d.employees)
        e.allow.erase(core::perm::PriceBook);
    core::Employee admin;
    admin.id = "admin-test";
    admin.name = "Alex";
    admin.role = "admin";
    admin.pinSalt = app::newSalt();
    admin.pinHash = app::hashPin(u"246810"_s, admin.pinSalt);
    d.employees.push_back(admin);
    return d;
}

} // namespace

TEST_CASE("Price book: the permission is an admin's, not a manager's", "[menubuilder][pricebook]")
{
    CHECK(core::permissionsForRole("admin").contains(core::perm::PriceBook));
    CHECK_FALSE(core::permissionsForRole("manager").contains(core::perm::PriceBook));
    CHECK(std::ranges::any_of(core::AllPermissions, [](const char *p) { return std::string_view(p) == "pricebook"; }));
}

TEST_CASE("Price book: a manager can't change a retail item's price; an admin can; food is a manager's", "[menubuilder][pricebook]")
{
    PosService pos(priceBookStore(), nullptr);
    REQUIRE(pos.loginWithPin(u"246810"_s));   // the admin sets up the price book
    REQUIRE(pos.saveCategory({{u"name"_s, u"PREMIUM CIGARS"_s}, {u"scope"_s, u"retail"_s}}));
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Robusto"_s}, {u"price"_s, u"12.00"_s}, {u"family"_s, u"premium-cigars"_s},
                                  {u"isRetail"_s, true}, {u"upc"_s, u"036000291452"_s}}));
    const QString robusto = item(pos, u"Robusto"_s)[u"id"_s].toString();
    REQUIRE_FALSE(robusto.isEmpty());
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, robusto}, {u"name"_s, u"Robusto"_s}, {u"price"_s, u"13.00"_s}}));
    CHECK(pos.findItem(robusto)->price.cents() == 1300);
    pos.logout();

    // Morgan (a manager) on her own: refused, in plain words.
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK_FALSE(pos.can(u"pricebook"_s));
    QStringList said;
    QObject::connect(&pos, &PosService::notice, [&](const QString &m) { said << m; });
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, robusto}, {u"name"_s, u"Robusto"_s}, {u"price"_s, u"9.00"_s}}));
    REQUIRE_FALSE(said.isEmpty());
    CHECK(said.last() == u"Price book changes need an admin."_s);
    CHECK(pos.findItem(robusto)->price.cents() == 1300);
    CHECK_FALSE(pos.setMenuPrices({QVariantMap{{u"id"_s, robusto}, {u"price"_s, u"9.00"_s}}}));
    CHECK_FALSE(pos.changeMenuItems({robusto}, {{u"buttonColor"_s, u"#2b62b0"_s}}));
    CHECK_FALSE(pos.removeMenuItems({robusto}));
    CHECK_FALSE(pos.deleteMenuItemCard(robusto));
    CHECK_FALSE(pos.duplicateMenuItem(robusto));
    CHECK_FALSE(pos.saveCategory({{u"name"_s, u"LIGHTERS"_s}, {u"scope"_s, u"retail"_s}}));
    CHECK(pos.addMenuItemsFromText(u"premium-cigars"_s, u"Toro 14.00"_s) == 0);
    CHECK(pos.findItem(robusto)->price.cents() == 1300);
    CHECK(pos.findItem(robusto));

    // Sold Out / For Sale stays hers: the store's daily business.
    REQUIRE(pos.changeMenuItems({robusto}, {{u"available"_s, false}}));
    CHECK_FALSE(pos.findItem(robusto)->available);
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, robusto}, {u"name"_s, u"Robusto"_s}, {u"available"_s, true}}));
    CHECK(pos.findItem(robusto)->available);

    // Food and drink: hers, as before.
    REQUIRE(pos.saveMenuItemCard({{u"id"_s, u"classic-burger"_s}, {u"name"_s, u"Classic Burger"_s}, {u"price"_s, u"11.75"_s}}));
    CHECK(pos.findItem(u"classic-burger"_s)->price.cents() == 1175);
    REQUIRE(pos.setMenuPrices({QVariantMap{{u"id"_s, u"classic-burger"_s}, {u"price"_s, u"11.95"_s}}}));
    CHECK(pos.findItem(u"classic-burger"_s)->price.cents() == 1195);

    // On a screen, an admin's PIN lets her change go through, once.
    pos.invoke(u"saveMenuItemCard"_s, {QVariantMap{{u"id"_s, robusto}, {u"name"_s, u"Robusto"_s}, {u"price"_s, u"12.50"_s}}});
    REQUIRE(pos.approvalInfo()[u"needed"_s].toBool());
    CHECK(pos.approvalInfo()[u"permission"_s] == u"pricebook"_s);
    CHECK_FALSE(pos.approve(u"1234"_s));   // a manager's PIN doesn't do
    REQUIRE(pos.approve(u"246810"_s));
    CHECK(pos.findItem(robusto)->price.cents() == 1250);
    CHECK_FALSE(pos.saveMenuItemCard({{u"id"_s, robusto}, {u"name"_s, u"Robusto"_s}, {u"price"_s, u"8.00"_s}}));   // once
    // Select's change to several retail items: one admin PIN for all of them.
    pos.invoke(u"changeMenuItems"_s, {QStringList{robusto}, QVariantMap{{u"buttonColor"_s, u"#2b62b0"_s}}});
    REQUIRE(pos.approvalInfo()[u"needed"_s].toBool());
    REQUIRE(pos.approve(u"246810"_s));
    CHECK(pos.findItem(robusto)->buttonColor == "#2b62b0");
}

TEST_CASE("Price book: the price book sync (a script) still works with nobody logged in", "[menubuilder][pricebook]")
{
    PosService pos(priceBookStore(), nullptr);
    const QVariantMap file{
        {u"format"_s, u"viewtouch-menu"_s}, {u"version"_s, 1}, {u"store"_s, u"price book"_s}, {u"exported"_s, u"2026-11-24 10:00"_s},
        {u"categories"_s, QVariantList{QVariantMap{{u"id"_s, u"ilsa-cigars"_s}, {u"name"_s, u"CIGARS"_s},
                                                   {u"taxClass"_s, u"merchandise"_s}, {u"group"_s, u"CIGARS"_s}}}},
        {u"choiceGroups"_s, QVariantList{}}, {u"pictures"_s, QVariantMap{}},
        {u"items"_s, QVariantList{QVariantMap{{u"id"_s, u"ilsa-1"_s}, {u"name"_s, u"CORONA"_s}, {u"price"_s, 7.5},
                                              {u"taxClass"_s, u"merchandise"_s}, {u"family"_s, u"ilsa-cigars"_s},
                                              {u"barcodes"_s, QStringList{u"012345678905"_s}}}}}};
    const QVariantMap r = pos.syncPriceBook(file);
    CHECK(r[u"ok"_s].toBool());
    CHECK(r[u"added"_s].toInt() == 1);
    CHECK(pos.findItem(u"CORONA"_s));
}

TEST_CASE("Single in a box: its box must be an item, and how many come in it", "[menubuilder][pricebook][parentchild]")
{
    PosService pos(test::seedPosData(), nullptr);
    QStringList said;
    QObject::connect(&pos, &PosService::notice, [&](const QString &m) { said << m; });
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveCategory({{u"name"_s, u"PREMIUM CIGARS"_s}, {u"scope"_s, u"retail"_s}}));
    const auto card = [](const QString &name, const QString &parent, const QString &count) {
        return QVariantMap{{u"name"_s, name}, {u"price"_s, u"9.00"_s}, {u"family"_s, u"premium-cigars"_s}, {u"isRetail"_s, true},
                           {u"child"_s, true}, {u"upc"_s, QString()}, {u"parentUpc"_s, parent}, {u"packSize"_s, count}, {u"cost"_s, QString()}};
    };
    CHECK_FALSE(pos.saveMenuItemCard(card(u"Robusto Single"_s, QString(), u"20"_s)));          // no box
    CHECK_FALSE(pos.saveMenuItemCard(card(u"Robusto Single"_s, u"036000291452"_s, u"20"_s)));  // no such box yet
    REQUIRE_FALSE(said.isEmpty());
    CHECK(said.last().contains(u"Add the box first"_s));
    REQUIRE(pos.saveMenuItemCard({{u"name"_s, u"Robusto Box of 20"_s}, {u"price"_s, u"180.00"_s}, {u"family"_s, u"premium-cigars"_s},
                                  {u"isRetail"_s, true}, {u"upc"_s, u"036000291452"_s}, {u"cost"_s, u"120.00"_s}}));
    CHECK_FALSE(pos.saveMenuItemCard(card(u"Robusto Single"_s, u"036000291452"_s, u"0"_s)));   // none in the box
    CHECK_FALSE(pos.saveMenuItemCard(card(u"Robusto Single"_s, u"036000291452"_s, QString())));
    REQUIRE(pos.saveMenuItemCard(card(u"Robusto Single"_s, u"036000291452"_s, u"20"_s)));
    const QVariantMap single = item(pos, u"Robusto Single"_s);
    CHECK(single[u"parentUpc"_s] == u"036000291452"_s);
    CHECK(single[u"packSize"_s] == u"20"_s);
    CHECK(single[u"cost"_s] == u"6.00"_s);   // the box's 120.00 / 20
}
