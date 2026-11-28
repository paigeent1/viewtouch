#include <catch2/catch_test_macros.hpp>

#include "pos_fixture.hh"
#include "qt_catch.hh"

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace vt;
using vt::app::PosService;

// Open the store (owner 2026-11-28): with Store Settings > Cash > Bank the drawer before the first
// sale, a terminal with a cash drawer that isn't open asks for the till and the change fund before
// anything rings; a manager may go on without a bank until signing out; a tablet waits for the
// register; the change fund is counted on its own when the drawer is counted.

namespace {

app::PosData openingData()
{
    app::PosData d = test::seedPosData();
    d.settings.bankBeforeSales = true;
    d.settings.openingTillCents = 10000;     // $100 in the till
    d.settings.openingChangeCents = 20000;   // $200 under the drawer
    return d;
}

QString ask(const PosService &pos) { return pos.openingInfo().value(u"ask"_s).toString(); }

} // namespace

TEST_CASE("Open the store: off by default, nothing asked")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK(ask(pos).isEmpty());
}

TEST_CASE("Open the store: the till and change fund, a manager's Not now, then banked")
{
    PosService pos(openingData(), nullptr);
    CHECK(ask(pos).isEmpty());   // nobody signed in

    REQUIRE(pos.loginWithPin(u"2222"_s));   // a cashier: asked, no Not now
    QVariantMap info = pos.openingInfo();
    CHECK(info.value(u"ask"_s) == u"bank"_s);
    CHECK(info.value(u"till"_s) == u"100"_s);
    CHECK(info.value(u"change"_s) == u"200"_s);
    CHECK_FALSE(info.value(u"manager"_s).toBool());
    CHECK(pos.drawerInfo().value(u"opening"_s).toMap().value(u"ask"_s) == u"bank"_s);
    pos.logout();

    REQUIRE(pos.loginWithPin(u"1234"_s));   // a manager goes on without a bank
    CHECK(pos.openingInfo().value(u"manager"_s).toBool());
    REQUIRE(pos.skipOpening());
    CHECK(ask(pos).isEmpty());
    CHECK(std::ranges::any_of(pos.shared()->problems, [](const auto &p) { return p.kind == "opening"; }));
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1234"_s));   // back after signing out
    CHECK(ask(pos) == u"bank"_s);

    REQUIRE(pos.startDay(u"100.00"_s, u"200"_s));
    CHECK(ask(pos).isEmpty());
    const core::DrawerSession *d = pos.shared()->openDrawerFor("Terminal");
    REQUIRE(d);
    CHECK(d->startingCash.cents() == 10000);
    CHECK(d->changeFund.cents() == 20000);
    CHECK_FALSE(pos.startDay(u"100"_s, u"200"_s));   // already open
    CHECK(pos.drawerInfo().value(u"changeFundCents"_s).toLongLong() == 20000);

    // Counting: the change fund is counted on its own.
    pos.entryKey(u"10000"_s);
    CHECK_FALSE(pos.countDrawer());
    pos.clearEntry();
    REQUIRE(pos.countDrawerPieces(0, {}, 19500));   // $5 short under the drawer
    const core::DrawerSession *last = nullptr;
    for (const core::DrawerSession &x : pos.shared()->drawers)
        last = &x;
    REQUIRE(last);
    CHECK_FALSE(last->open());
    CHECK(last->changeCounted.cents() == 19500);
    CHECK(pos.drawerInfo().value(u"changeOverShortCents"_s).toLongLong() == -500);

    // Counted out (a shift change): asked again.
    CHECK(ask(pos) == u"bank"_s);
}

TEST_CASE("Open the store: a tablet waits for the register's drawer")
{
    app::PosData data = openingData();
    data.settings.terminals.push_back({"Terminal", "receipt", "yes"});   // the register
    data.settings.terminals.push_back({"Tablet", "", "no"});
    PosService reg(std::move(data), nullptr);
    PosService tab(reg.shared(), u"Tablet"_s);
    REQUIRE(tab.loginWithPin(u"1111"_s));
    CHECK(tab.openingInfo().value(u"ask"_s) == u"wait"_s);
    CHECK_FALSE(tab.startDay(u"100"_s, u"200"_s));   // no drawer here

    REQUIRE(reg.loginWithPin(u"1234"_s));
    CHECK(ask(reg) == u"bank"_s);
    REQUIRE(reg.startDay(u"100"_s, u"200"_s));
    CHECK(tab.openingInfo().value(u"ask"_s).toString().isEmpty());
}
