#include <catch2/catch_test_macros.hpp>

#include "pos_fixture.hh"
#include "qt_catch.hh"
#include "core/report.hh"
#include "app/pos_json.hh"
#include "print/document.hh"
#include "print/tickets.hh"
#include "core/customer_sync.hh"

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

// How many of each bill and coin, in the order of the seed's list: $100 $50 $20 $10 $5 $1 25c 10c 5c 1c.
const QVariantList kTill{0, 0, 2, 4, 4};                      // $100
const QVariantList kChange{0, 0, 0, 0, 0, 100, 200, 500};     // $100 in ones, $50 in quarters, $50 in dimes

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
    CHECK(info.value(u"changeCents"_s).toLongLong() == 20000);
    CHECK(info.value(u"denominations"_s).toList().size() == 10);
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

    REQUIRE(pos.startDay(kTill, kChange));
    CHECK(ask(pos).isEmpty());
    const core::DrawerSession *d = pos.shared()->openDrawerFor("Terminal");
    REQUIRE(d);
    CHECK(d->startingCash.cents() == 10000);
    CHECK(d->changeFund.cents() == 20000);
    CHECK(d->tillPieces == std::vector<std::pair<std::int64_t, int>>{{2000, 2}, {1000, 4}, {500, 4}});
    CHECK(d->changePieces == std::vector<std::pair<std::int64_t, int>>{{100, 100}, {25, 200}, {10, 500}});
    {   // the opening slip
        const app::PosData data = openingData();
        const core::ReportContext ctx{data.settings, "Today", [](std::int64_t) { return std::string("9:00 AM"); }};
        const core::Report slip = core::openingReport(*d, ctx);
        CHECK(slip.title == "Drawer opened");
        CHECK(slip.find("Till (in the drawer) counted").at(1) == "$100.00");
        CHECK(slip.find("   200 x $0.25").at(1) == "$50.00");
        CHECK(slip.find("Total bank").at(1) == "$300.00");
        CHECK(slip.find("Short").empty());
    }
    CHECK_FALSE(pos.startDay(kTill, kChange));   // already open
    CHECK(pos.drawerInfo().value(u"changeFundCents"_s).toLongLong() == 20000);

    // Counting: the change fund is counted on its own.
    pos.entryKey(u"10000"_s);
    CHECK_FALSE(pos.countDrawer());
    pos.clearEntry();
    // A $45.50 check in the till, not rung as its own payment: Other, part of the count.
    REQUIRE(pos.countDrawerPieces(0, {}, QVariantList{0, 0, 0, 0, 0, 100, 200, 450}, 4550));   // $5 short in dimes
    const core::DrawerSession *last = nullptr;
    for (const core::DrawerSession &x : pos.shared()->drawers)
        last = &x;
    REQUIRE(last);
    CHECK_FALSE(last->open());
    CHECK(last->changeCounted.cents() == 19500);
    CHECK(last->counted.cents() == 4550);
    CHECK(last->countedOther.cents() == 4550);
    CHECK(last->changeCountedPieces == std::vector<std::pair<std::int64_t, int>>{{100, 100}, {25, 200}, {10, 450}});
    CHECK(pos.drawerInfo().value(u"changeOverShortCents"_s).toLongLong() == -500);

    // End of Day's exception pictures: the opening count and the drawer count, as slips.
    {
        const auto tickets = pos.exceptionTickets();
        const auto has = [&](const std::string &prefix) {
            return std::ranges::any_of(tickets, [&](const auto &t) { return t.file.rfind(prefix, 0) == 0 && t.slip; });
        };
        CHECK(has("opened-"));
        CHECK(has("count-"));
    }

    // Counted at close: the day is closing, not asked to open again (owner 2026-12-02); Close Day starts
    // a new day, which asks.
    CHECK(ask(pos).isEmpty());
    REQUIRE(pos.endOfDay());
    CHECK(ask(pos) == u"bank"_s);
}

TEST_CASE("Closing count: the till left in the drawer plus the deposit taken out", "[opening]")
{
    PosService pos(openingData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.startDay(kTill, kChange));
    // $100 back in the till, a $25.00 deposit typed, the change fund as it was: $25 over (no sales).
    REQUIRE(pos.countDrawerPieces(0, kTill, kChange, 0, false, -1, 2500));
    const core::DrawerSession *last = nullptr;
    for (const core::DrawerSession &x : pos.shared()->drawers)
        last = &x;
    REQUIRE(last);
    CHECK(last->counted.cents() == 12500);
    CHECK(last->countedDeposit.cents() == 2500);
    CHECK(last->overShort().cents() == 2500);
    const QVariantMap info = pos.drawerInfo();
    CHECK(info.value(u"depositCents"_s).toLongLong() == 2500);
    CHECK(info.value(u"tillLeft"_s).toString() == u"$100.00"_s);
    CHECK(info.value(u"expectedDeposit"_s).toString() == u"$0.00"_s);
    CHECK(ask(pos).isEmpty());
    // The slip for the next shift: the till left and the change fund, bill by bill (owner 2026-12-07).
    const core::ReportContext ctx{pos.shared()->settings, "Today", [](std::int64_t) { return std::string("7:04 PM"); }};
    const core::Report slip = core::nextShiftSlip(*last, ctx);
    std::string all;
    for (const auto &row : slip.rows)
        for (const auto &c : row.cells)
            all += c + "|";
    CHECK(all.find("Till left in the drawer|$100.00|") != std::string::npos);
    CHECK(all.find("Total left|") != std::string::npos);
}

TEST_CASE("Opening count: filled in from last night's, accepted, changed or counted new", "[opening]")
{
    PosService pos(openingData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK_FALSE(pos.openingInfo().contains(u"last"_s));   // the first ever: nothing to go by
    const auto night = [&](const QVariantList &till, const QVariantList &change) {
        REQUIRE(pos.countDrawerPieces(0, till, change, 0, false, -1, 2500));
        REQUIRE(pos.endOfDay());
        return pos.openingInfo().value(u"last"_s).toMap();
    };
    const auto text = [&](const core::DrawerSession &d) {
        const core::ReportContext ctx{pos.shared()->settings, "Today", [](std::int64_t) { return std::string("8:04 AM"); }};
        std::string all;
        for (const auto &row : core::openingReport(d, ctx).rows)
            for (const auto &c : row.cells)
                all += c + "|";
        return all;
    };
    REQUIRE(pos.startDay(kTill, kChange));
    CHECK(pos.shared()->openDrawerFor("Terminal")->openHow.empty());
    CHECK(pos.coverSheet().openingCount.empty());

    // Last night's: the till left (not the deposit) and the change fund, kept over End of Day and a restart.
    QVariantMap last = night(kTill, kChange);
    CHECK(last.value(u"till"_s).toList() == QVariantList{0, 0, 2, 4, 4, 0, 0, 0, 0, 0});
    CHECK(last.value(u"change"_s).toList() == QVariantList{0, 0, 0, 0, 0, 100, 200, 500, 0, 0});
    CHECK_FALSE(last.value(u"by"_s).toString().isEmpty());
    CHECK(app::settingsFromJson(app::toJson(pos.shared()->settings)).leftTills == pos.shared()->settings.leftTills);

    // Checked and accepted as it was.
    REQUIRE(pos.startDay(kTill, kChange, 0, true));
    {
        const core::DrawerSession d = *pos.shared()->openDrawerFor("Terminal");
        CHECK(d.openHow == "accepted");
        CHECK(d.leftTill.cents() == 10000);
        CHECK(d.leftChange.cents() == 20000);
        CHECK(text(d).find("Checked and accepted by") != std::string::npos);
        CHECK(text(d).find("last count|") == std::string::npos);
        CHECK(app::drawerFromJson(app::toJson(d)) == d);
        CHECK(pos.coverSheet().openingCount.ends_with("accepted"));
        CHECK(pos.shared()->settings.leftTills.empty());   // used
    }

    // The next morning a $5 is missing: that line fixed.
    last = night(kTill, kChange);
    REQUIRE(pos.startDay({0, 0, 2, 4, 3}, kChange, 0, true));
    {
        const core::DrawerSession &d = *pos.shared()->openDrawerFor("Terminal");
        CHECK(d.openHow == "changed");
        CHECK(d.startingCash.cents() == 9500);
        CHECK(text(d).find("Short of the last count|") != std::string::npos);
        CHECK(pos.coverSheet().openingCount.find("changed") != std::string::npos);
        CHECK(pos.coverSheet().openingCount.find("5.00") != std::string::npos);
    }

    // Counted new, all by hand: still compared.
    last = night(kTill, kChange);
    REQUIRE(pos.startDay(kTill, kChange));
    CHECK(pos.shared()->openDrawerFor("Terminal")->openHow == "counted");

    // A shift count carries the drawer on: no opening count is waiting from it.
    REQUIRE(pos.countDrawerPieces(0, kTill, kChange, 0, true));
    CHECK(pos.shared()->settings.leftTills.empty());
}

TEST_CASE("Left for next shift: printed at a close with no sales too, not at a shift count", "[opening][print]")
{
    struct Printer final : app::PosPrinter {
        int slips = 0;
        void printKitchen(const core::PosSettings &, const core::Check &, const std::vector<core::OrderLine> &, bool) override {}
        void printReceipt(const core::PosSettings &, const core::Check &, const std::string &) override {}
        void printReport(const core::PosSettings &, const core::Report &r, const std::string &) override { slips += r.id == "next-shift"; }
        void openDrawer(const core::PosSettings &, const std::string &) override {}
    } printer;
    PosService pos(openingData(), nullptr);
    pos.setPrinter(&printer);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.startDay(kTill, kChange));
    REQUIRE(pos.countDrawerPieces(0, kTill, kChange, 0, true));   // a shift count: the drawer carries on
    CHECK(printer.slips == 0);
    REQUIRE(pos.countDrawerPieces(0, kTill, kChange, 0, false, -1, 0));   // closed, nothing sold, no deposit
    CHECK(printer.slips == 1);
    REQUIRE(pos.endOfDay());
    REQUIRE(pos.startDay(kTill, kChange, 0, true));
    REQUIRE(pos.countDrawerPieces(0, kTill, kChange, 0, false, -1, 2500));   // a deposit: one slip, as before
    CHECK(printer.slips == 2);
}

TEST_CASE("Left for next shift: its amounts print in large type", "[opening][print]")
{
    core::PosSettings settings;
    core::DrawerSession d;
    d.name = "Register drawer";
    d.closedBy = "Mill";
    d.closedAt = 1;
    d.counted = Money::fromCents(12500);
    d.countedDeposit = Money::fromCents(2500);
    d.countedPieces = {{2000, 2}, {1000, 4}, {500, 4}};
    d.changeFund = d.changeCounted = Money::fromCents(20000);
    d.changeCountedPieces = {{100, 100}, {25, 200}, {10, 500}};
    const core::ReportContext ctx{settings, "Today", [](std::int64_t) { return std::string("7:04 PM"); }};
    print::TicketContext t{settings};
    t.dateTime = [](std::int64_t) { return std::string("Thu 7:04 PM"); };
    const print::Document doc = print::reportTicket(core::nextShiftSlip(d, ctx), t);
    int large = 0;
    for (const auto &l : doc.lines)
        large += l.kind == print::Document::Kind::Columns && l.big;
    CHECK(large == 9);   // three totals, six lines of bills and coins
    const std::string text = print::renderText(doc, 42);
    CHECK(text.find("100 x $1.00") != std::string::npos);
    CHECK(text.find("$300.00") != std::string::npos);
    INFO(text);
    // Another report's: as before.
    for (const auto &l : print::reportTicket(core::openingReport(d, ctx), t).lines)
        CHECK_FALSE((l.kind == print::Document::Kind::Columns && l.big));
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
    CHECK_FALSE(tab.startDay(kTill, kChange));   // no drawer here

    REQUIRE(reg.loginWithPin(u"1234"_s));
    CHECK(ask(reg) == u"bank"_s);
    REQUIRE(reg.startDay(kTill, {}, 2500));   // no change fund counted: fine; a $25 check in the till
    const core::DrawerSession *opened = reg.shared()->openDrawerFor("Terminal");
    REQUIRE(opened);
    CHECK(opened->startingCash.cents() == 12500);
    CHECK(opened->tillOther.cents() == 2500);
    CHECK(tab.openingInfo().value(u"ask"_s).toString().isEmpty());
}

TEST_CASE("Shift count: counted and printed, the drawer carries on with what was counted")
{
    PosService pos(openingData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.startDay(kTill, kChange));
    const std::int64_t first = pos.shared()->openDrawerFor("Terminal")->id;

    // Mid-day: $120 in twenties, a $30 check (Other), the change fund as it was.
    REQUIRE(pos.countDrawerPieces(0, {0, 0, 6}, kChange, 3000, true));
    const core::DrawerSession *next = pos.shared()->openDrawerFor("Terminal");
    REQUIRE(next);
    CHECK(next->id != first);
    CHECK(next->startingCash.cents() == 15000);
    CHECK(next->tillOther.cents() == 3000);
    CHECK(next->changeFund.cents() == 20000);
    CHECK(next->tillPieces == std::vector<std::pair<std::int64_t, int>>{{2000, 6}});
    CHECK(ask(pos).isEmpty());   // no new opening count
    const auto counted = std::ranges::find(pos.shared()->drawers, first, &core::DrawerSession::id);
    REQUIRE(counted != pos.shared()->drawers.end());
    CHECK_FALSE(counted->open());
    CHECK(counted->counted.cents() == 15000);
}

TEST_CASE("Card terminal total at a count: cards against the batch, netted with the cash")
{
    app::PosData data = test::seedPosData();
    data.settings.askCardTerminalTotal = true;
    PosService pos(std::move(data), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK(pos.drawerInfo().value(u"askCardTotal"_s).toBool());
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());

    // A soda ($3.19) paid by card on the terminal, rung as cash by mistake.
    pos.addItem(u"soda"_s);
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());

    // Shift count: $100 in the drawer (cash $3.19 short), the terminal's batch says $3.19 (cards $3.19 over).
    REQUIRE(pos.countDrawerPieces(0, {1}, {}, 0, true, 319));
    const core::DrawerSession *first = nullptr;
    for (const core::DrawerSession &d : pos.shared()->drawers)
        if (!d.open())
            first = &d;
    REQUIRE(first);
    CHECK(first->cardTerminalEntered);
    CHECK(first->cardsRung.cents() == 0);
    CHECK(first->overShort().cents() == -319);
    CHECK(first->cardDiffShift().cents() == 319);
    const app::PosData settings = test::seedPosData();
    const core::ReportContext ctx{settings.settings, "Today", [](std::int64_t) { return std::string("9:00 AM"); }};
    const core::Report slip = core::drawerReport({*first}, {}, ctx);
    CHECK(slip.find("Cash + cards balanced").at(1) == "$0.00");

    // Close drawer later: the batch still says $3.19 for the day; nothing new: this count's share is 0.
    REQUIRE(pos.countDrawerPieces(0, {1}, {}, 0, false, 319));
    const core::DrawerSession &last = pos.shared()->drawers.back();
    CHECK_FALSE(last.open());
    CHECK(last.cardDiffBefore.cents() == 319);
    CHECK(last.cardDiffShift().cents() == 0);
}

TEST_CASE("Cover sheet: the cards the terminal ran, not what was rung", "[opening][cover]")
{
    // Owner 2026-12-29: $1693.83 rung as credit, $1600.03 on the terminal; the sheet said $1693.83.
    app::PosData data = test::seedPosData();
    data.settings.askCardTerminalTotal = true;
    PosService pos(std::move(data), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    using Totals = std::vector<std::pair<std::string, std::string>>;

    // A soda ($3.19) rung as credit, paid in cash. Not counted yet: what was rung is all there is.
    pos.addItem(u"soda"_s);
    REQUIRE(pos.tender(u"credit"_s));
    REQUIRE(pos.closeCheck());
    CHECK(pos.coverSheet().totals[0] == Totals::value_type{"Credit Cards", "$3.19"});
    CHECK(pos.coverSheet().totals.size() == 7);

    // A shift count: $103.19 in the drawer, nothing on the terminal.
    REQUIRE(pos.countDrawerPieces(0, {1}, {}, 319, true, 0));
    Totals t = pos.coverSheet().totals;
    REQUIRE(t.size() == 9);
    CHECK(t[0] == Totals::value_type{"Credit Cards", "$0.00"});
    CHECK(t[6] == Totals::value_type{"Over/Short", "+$3.19"});
    CHECK(t[7] == Totals::value_type{"Cards Over/Short", "-$3.19"});
    CHECK(t[8] == Totals::value_type{"Cash + Cards", "$0.00"});

    // A card since that count: its total isn't the whole day's.
    pos.addItem(u"soda"_s);
    REQUIRE(pos.tender(u"credit"_s));
    REQUIRE(pos.closeCheck());
    t = pos.coverSheet().totals;
    CHECK(t.size() == 7);
    CHECK(t[0].second == "$6.38");
}

TEST_CASE("Cover sheet: a cash refund is not under Deliveries", "[opening][cover]")
{
    // Owner 2027-01-01: the first live day's refund was listed as a delivery from "Refund, Quick 839650".
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    pos.addItem(u"soda"_s);
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());
    const core::Check sold = pos.shared()->closedToday.back();
    REQUIRE(pos.refundPayment(sold.id, sold.payments.at(0).id, 100, u"Guest complaint"_s));
    CHECK(pos.coverSheet().deliveries.empty());
    // Money paid to a vendor still is.
    pos.setExpenseCategory(u"Ice"_s);
    pos.entryKey(u"500"_s);
    REQUIRE(pos.payout(core::CashMovement::Kind::Payout));
    CHECK(pos.coverSheet().deliveries.size() == 1);
}

TEST_CASE("A drawer that started without its change fund is counted for the store's change fund", "[opening]")
{
    PosService pos(openingData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.shared()->settings.bankBeforeSales = false;   // (on, Start Drawer counts the change fund too)
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());   // Start Drawer with a typed amount: no change fund on it
    const QVariantMap info = pos.drawerInfo();
    CHECK(info.value(u"changeFundCents"_s).toLongLong() == 20000);   // the count sheet asks for it
}

TEST_CASE("Open the store: the business day starts when the store opens, not at last night's End of Day")
{
    // Owner 2026-12-15: the day read "since 6:11 PM" (the night before); a store opens around 8 AM.
    app::PosData data = openingData();
    std::int64_t clock = 1'765'000'000'000;   // last night's End of Day made the new day here
    PosService pos(std::move(data), nullptr);
    pos.setClock([&clock] { return clock; });
    pos.shared()->day.openedAt = clock;
    clock += 14 * 3600 * 1000;               // 14 hours later, the morning
    REQUIRE(pos.loginWithPin(u"2222"_s));
    REQUIRE(pos.startDay(kTill, kChange));
    CHECK(pos.shared()->day.openedAt == clock);
}

TEST_CASE("Start Drawer brings up the opening count: no drawer starts uncounted", "[opening]")
{
    // Owner 2026-12-24: on 12-23 Not now, then Start Drawer, opened BHDAN's drawer at $0.00.
    PosService pos(openingData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK_FALSE(pos.openingInfo().contains(u"notStarted"_s));
    REQUIRE(pos.skipOpening());
    CHECK(ask(pos).isEmpty());
    CHECK(pos.openingInfo().value(u"notStarted"_s) == u"bank"_s);   // every page says so (owner 2026-12-24)
    pos.shared()->settings.humidors = "Danbury";
    CHECK(ask(pos).isEmpty());                    // the humidors don't stand in the way of office work
    pos.shared()->settings.humidors.clear();
    REQUIRE(pos.openDrawerSession());
    CHECK(pos.shared()->drawers.empty());
    CHECK_FALSE(pos.openingInfo().contains(u"notStarted"_s));
    CHECK(ask(pos) == u"bank"_s);
    REQUIRE(pos.startDay(kTill, kChange));
    CHECK(ask(pos).isEmpty());
    CHECK_FALSE(pos.openingInfo().contains(u"notStarted"_s));
    REQUIRE(pos.countDrawerPieces(0, kTill, kChange, 0));
    CHECK(ask(pos).isEmpty());                    // counted at close: not asked by itself
    REQUIRE(pos.openDrawerSession());             // Start Drawer again that day: counted too
    CHECK(ask(pos) == u"bank"_s);
    REQUIRE(pos.skipOpening());                   // a manager changes their mind
    CHECK(ask(pos).isEmpty());
    REQUIRE(pos.openDrawerSession());
    pos.logout();                                 // or signs out
    REQUIRE(pos.loginWithPin(u"2222"_s));
    CHECK(ask(pos).isEmpty());
}

// BHDAN 2026-12-23: the drawer wasn't started with Open the store, so the day's start stayed at Tuesday's End of
// Day, and Wednesday's cover sheet said Tue 12/22/2026. The same with something on it from the evening before.
TEST_CASE("The day is dated when the store opened, also with something on it from the evening before",
          "[opening][cover][eod]")
{
    app::PosData data = openingData();
    const auto at = [](int day, int hour) {
        return std::int64_t(QDateTime(QDate(2026, 12, day), QTime(hour, 5)).toMSecsSinceEpoch());
    };
    std::int64_t clock = at(22, 19);
    PosService pos(std::move(data), nullptr);
    pos.setClock([&clock] { return clock; });
    pos.shared()->day.openedAt = clock;
    core::Check late;
    late.id = 9001;
    late.status = core::CheckStatus::Closed;
    late.openedAt = late.closedAt = at(22, 20);
    pos.shared()->closedToday.push_back(late);
    clock = at(23, 8);
    REQUIRE(pos.loginWithPin(u"2222"_s));
    REQUIRE(pos.startDay(kTill, kChange));
    CHECK(pos.shared()->day.openedAt == at(22, 19));   // its sales since last night still count
    CHECK(pos.coverSheet().date == "Wed 12/23/2026");
    clock = at(24, 1);                                  // closed after midnight: still Wednesday's
    CHECK(pos.coverSheet().date == "Wed 12/23/2026");
}

TEST_CASE("The drawer screen keeps offering Close the Day once every drawer is counted")
{
    // Owner 2026-12-17: Mill counted the drawer, went to settle a forgotten check, came back: no Close the Day.
    app::PosData data = openingData();
    PosService pos(std::move(data), nullptr);
    REQUIRE(pos.loginWithPin(u"2222"_s));
    REQUIRE(pos.startDay(kTill, kChange));
    CHECK_FALSE(pos.drawerInfo().value(u"dayToClose"_s).toBool());   // a drawer is open
}

TEST_CASE("Opening tasks: today's weather and each humidor's Humidity and TDS, required before sales",
          "[opening][checklists][cover]")
{
    // Owner 2026-12-21: for the End of Day cover sheet.
    PosService pos(test::seedPosData(), nullptr);
    pos.shared()->settings.coverName = "DANBURY";
    pos.shared()->settings.humidors = "Danbury";
    pos.shared()->weatherNow = "45°F Partly Cloudy";
    REQUIRE(pos.loginWithPin(u"1234"_s));

    QVariantList opening = pos.checklists()[u"opening"_s].toList();
    REQUIRE(opening.size() >= 2);
    CHECK(opening[0].toMap()[u"kind"_s].toString() == u"weather"_s);
    CHECK(opening[0].toMap()[u"suggest"_s].toString() == u"45°F Partly Cloudy"_s);
    CHECK(opening[1].toMap()[u"kind"_s].toString() == u"humidor"_s);
    CHECK(opening[1].toMap()[u"humidor"_s].toString() == u"Danbury"_s);

    // Not typed in yet: asked before the first sale.
    QVariantMap ask = pos.openingInfo();
    CHECK(ask[u"ask"_s].toString() == u"humidor"_s);
    CHECK(ask[u"humidors"_s].toStringList() == QStringList{u"Danbury"_s});
    CHECK_FALSE(pos.tickChecklist(u"opening"_s, 1));   // a value task: typed in, not just touched
    CHECK_FALSE(pos.saveHumidorReadings({QVariantMap{{u"humidor"_s, u"Danbury"_s}, {u"humidity"_s, u"69"_s}}}));   // no TDS
    // Saved: the screen hears of it, and nobody is signed out (owner 2026-12-28).
    int heard = 0;
    QObject::connect(&pos, &PosService::drawerChanged, [&] { ++heard; });
    REQUIRE(pos.saveHumidorReadings(
        {QVariantMap{{u"humidor"_s, u"Danbury"_s}, {u"humidity"_s, u"69%"_s}, {u"tds"_s, u"245"_s}}}));
    CHECK(heard > 0);
    CHECK(pos.loggedIn());
    CHECK(pos.openingInfo()[u"ask"_s].toString().isEmpty());
    opening = pos.checklists()[u"opening"_s].toList();
    CHECK(opening[1].toMap()[u"done"_s].toBool());
    CHECK(opening[1].toMap()[u"humidity"_s].toString() == u"69"_s);
    CHECK(opening[1].toMap()[u"tds"_s].toString() == u"245"_s);

    // The weather: confirmed as the internet has it, or changed.
    REQUIRE(pos.tickChecklistValue(u"opening"_s, 0, u"45°F Partly Cloudy, windy"_s));
    CHECK(pos.checklists()[u"opening"_s].toList()[0].toMap()[u"value"_s].toString() == u"45°F Partly Cloudy, windy"_s);
    REQUIRE(pos.tickChecklistValue(u"opening"_s, 0, QString()));   // cleared: not done
    CHECK_FALSE(pos.checklists()[u"opening"_s].toList()[0].toMap()[u"done"_s].toBool());
    CHECK_FALSE(pos.tickChecklistValue(u"opening"_s, 1, u"wet|"_s));   // not a reading
    CHECK_FALSE(pos.tickChecklistValue(u"opening"_s, 1, u"69|1.003"_s));   // TDS: 3 whole digits
    CHECK_FALSE(pos.tickChecklistValue(u"opening"_s, 1, u"69|45"_s));
    CHECK_FALSE(pos.tickChecklistValue(u"opening"_s, 1, u"69|1200"_s));
    CHECK(pos.tickChecklistValue(u"opening"_s, 1, u"69|085"_s));   // 000 to 999: leading zeros count
    CHECK(pos.tickChecklistValue(u"opening"_s, 1, u"69|000"_s));
    REQUIRE(pos.tickChecklistValue(u"opening"_s, 1, u"69|245"_s));  // back as before

    // Kept with the settings (the ticks, their values, the cover page's settings).
    const core::PosSettings back = app::settingsFromJson(app::toJson(pos.shared()->settings));
    CHECK(back.coverName == "DANBURY");
    CHECK(back.humidors == "Danbury");
    REQUIRE_FALSE(back.checklistTicks.empty());
    CHECK(back.checklistTicks.back().value == "69|245");
}

TEST_CASE("Separate deposits: a manager writes down house payments and cig promos for the cover sheet",
          "[cover][deposits]")
{
    // Owner 2026-12-21: banked apart from the day's cash, with their own total on the End of Day cover sheet.
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    CHECK_FALSE(pos.addSeparateDeposit(u"other"_s, u"Smith"_s, u"1042"_s, u"120"_s));   // not a kind
    CHECK_FALSE(pos.addSeparateDeposit(u"house"_s, u" "_s, u"1042"_s, u"120"_s));      // from no one
    CHECK_FALSE(pos.addSeparateDeposit(u"house"_s, u"Smith"_s, u"1042"_s, u"abc"_s));  // not an amount
    REQUIRE(pos.addSeparateDeposit(u"house"_s, u"Smith"_s, u"1042"_s, u"$120.00"_s));
    REQUIRE(pos.addSeparateDeposit(u"promo"_s, u"Altria"_s, u"88213"_s, u"214.50"_s));
    QVariantList list = pos.dayInfo()[u"separateDeposits"_s].toList();
    REQUIRE(list.size() == 2);
    CHECK(list[0].toMap()[u"from"_s].toString() == u"Smith"_s);
    CHECK(list[1].toMap()[u"type"_s].toString() == u"promo"_s);
    CHECK(pos.shared()->settings.separateDeposits[1].amount.cents() == 21450);

    REQUIRE(pos.removeSeparateDeposit(list[0].toMap()[u"id"_s].toLongLong()));
    CHECK(pos.dayInfo()[u"separateDeposits"_s].toList().size() == 1);
    CHECK_FALSE(pos.removeSeparateDeposit(999));

    const core::PosSettings back = app::settingsFromJson(app::toJson(pos.shared()->settings));
    REQUIRE(back.separateDeposits.size() == 1);
    CHECK(back.separateDeposits[0].from == "Altria");
    CHECK(back.separateDeposits[0].amount.cents() == 21450);
}

TEST_CASE("Log Delivery: on the cover sheet; paid in cash it comes out of the drawer, once", "[cover][deliveries]")
{
    // Owner 2026-12-22: deliveries are logged at Cashier Duty when they come; cash paid outs affect today's cash
    // and are on the delivery list too.
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    CHECK_FALSE(pos.logDelivery(u" "_s, u"1"_s, u"10"_s, QString()));
    CHECK_FALSE(pos.logDelivery(u"Core-Mark"_s, u"1"_s, u"abc"_s, QString()));
    CHECK_FALSE(pos.logDelivery(u"Core-Mark"_s, u"1"_s, QString(), u"cash"_s));   // cash: how much
    CHECK_FALSE(pos.logDelivery(u"Core-Mark"_s, u"1"_s, u"10"_s, u"card"_s));
    REQUIRE(pos.logDelivery(u"Core-Mark"_s, u"88-1"_s, u"$1,204.50"_s, QString()));
    CHECK_FALSE(pos.logDelivery(u"core-mark"_s, u"88-1"_s, u"1204.50"_s, QString()));   // the same one again
    REQUIRE(pos.logDelivery(u"Ice Man"_s, QString(), u"24"_s, u"cash"_s));
    REQUIRE(pos.logDelivery(u"General Cigar"_s, u"G7"_s, QString(), u"check"_s));      // no total on the slip

    const auto &moves = pos.shared()->drawers.back().movements;
    REQUIRE(moves.size() == 1);
    CHECK(moves[0].kind == core::CashMovement::Kind::Payout);
    CHECK(moves[0].amount.cents() == 2400);
    CHECK(moves[0].reason == "Ice Man");

    core::CoverSheet c = pos.coverSheet();
    REQUIRE(c.deliveries.size() == 3);   // the cash one once: not as a pay out too
    CHECK(c.deliveries[0].cells[0] == "Core-Mark");
    CHECK(c.deliveries[0].cells[1] == "88-1");
    CHECK(c.deliveries[0].cells[2] == "$1204.50");
    CHECK(c.deliveries[0].cells[3].empty());
    CHECK(c.deliveries[1].cells[3] == "Cash");
    CHECK(c.deliveries[2].cells[2].empty());
    CHECK(c.deliveries[2].cells[3] == "Check");

    // Kept with the settings.
    const core::PosSettings back = app::settingsFromJson(app::toJson(pos.shared()->settings));
    CHECK(back.deliveries == pos.shared()->settings.deliveries);
    CHECK(back.deliveryDayId == pos.shared()->settings.deliveryDayId);

    // Taken off: the cash goes back in the drawer, and it's gone from the sheet.
    const QVariantList list = pos.dayInfo()[u"deliveries"_s].toList();
    REQUIRE(list.size() == 3);
    REQUIRE(pos.removeDelivery(list[1].toMap()[u"id"_s].toLongLong()));
    REQUIRE(moves.size() == 2);
    CHECK(moves[1].kind == core::CashMovement::Kind::PaidIn);
    CHECK(moves[1].amount.cents() == 2400);
    c = pos.coverSheet();
    CHECK(c.deliveries.size() == 2);
    CHECK_FALSE(pos.removeDelivery(list[1].toMap()[u"id"_s].toLongLong()));

    // A cashier logs one, and a deposit; paying cash out needs a manager.
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1111"_s));
    CHECK(pos.logDelivery(u"Swisher"_s, u"S1"_s, u"80"_s, QString()));
    CHECK(pos.addSeparateDeposit(u"house"_s, u"Smith"_s, u"1042"_s, u"120"_s));
    CHECK_FALSE(pos.logDelivery(u"Milk Man"_s, u"M1"_s, u"15"_s, u"cash"_s));
    CHECK(moves.size() == 2);
    CHECK(pos.dayInfo()[u"deliveries"_s].toList().size() == 3);

    // The store lets a cashier pay out alone (owner 2026-12-22: "if only cashier on duty").
    CHECK(app::settingsFromJson(QJsonObject{}).payoutNeedsManager);   // until the store says so
    pos.shared()->settings.payoutNeedsManager = false;
    CHECK_FALSE(app::settingsFromJson(app::toJson(pos.shared()->settings)).payoutNeedsManager);
    REQUIRE(pos.logDelivery(u"Milk Man"_s, u"M1"_s, u"15"_s, u"cash"_s));
    REQUIRE(moves.size() == 3);
    CHECK(moves[2].by == pos.userName().toStdString());
    CHECK(pos.drawerInfo()[u"payoutOpen"_s].toBool());
    CHECK_FALSE(pos.payout(core::CashMovement::Kind::PaidIn));   // money in: a manager, as before
}

TEST_CASE("The End of Day cover sheet: today's totals, deposits, the morning's humidity and the weather",
          "[cover][eod]")
{
    PosService pos(test::seedPosData(), nullptr);
    pos.shared()->settings.coverName = "DANBURY";
    pos.shared()->settings.humidors = "Danbury";
    pos.shared()->weatherNow = "45°F Partly Cloudy";
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveHumidorReadings(
        {QVariantMap{{u"humidor"_s, u"Danbury"_s}, {u"humidity"_s, u"69"_s}, {u"tds"_s, u"245"_s}}}));
    REQUIRE(pos.addSeparateDeposit(u"promo"_s, u"Altria"_s, u"88213"_s, u"214.50"_s));

    const core::CoverSheet c = pos.coverSheet();
    CHECK(c.store == "DANBURY");
    CHECK(c.weather == "45°F Partly Cloudy");   // not confirmed yet: the internet's
    CHECK(c.humidity.find("Danbury  69% / 245") != std::string::npos);
    REQUIRE(c.totals.size() == 7);
    CHECK(c.totals[0].first == "Credit Cards");
    CHECK(c.totals[1].first == "Cash Deposit");
    CHECK(c.totals[6].first == "Over/Short");
    REQUIRE(c.deposits.size() == 1);
    CHECK(c.deposits[0].cells[0].find("Altria #88213") != std::string::npos);
    CHECK(c.depositsTotal.find("214.50") != std::string::npos);
    CHECK_FALSE(c.closedBy.empty());

    REQUIRE(pos.tickChecklistValue(u"opening"_s, 0, u"45°F Partly Cloudy, windy"_s));
    CHECK(pos.coverSheet().weather == "45°F Partly Cloudy, windy");   // as the cashier confirmed it
}

TEST_CASE("A customer marked Employee: kept, synced to the other stores, a manager's to change",
          "[cover][customers]")
{
    // Owner 2026-12-21: their purchases are Employee sales on the End of Day cover sheet.
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.saveCustomer(QVariantMap{{u"name"_s, u"Mill Reynolds"_s}, {u"phone"_s, u"2035550100"_s},
                                         {u"employee"_s, true}}));
    const auto it = std::ranges::find_if(pos.shared()->customers, [](const auto &c) { return c.name == "Mill Reynolds"; });
    REQUIRE(it != pos.shared()->customers.end());
    CHECK(it->employee);
    CHECK(app::customerFromJson(app::toJson(*it)).employee);
    CHECK(core::csync::valueOf(*it, "employee") == "1");
    core::CustomerRecord other;
    core::csync::setValue(other, "employee", "1");
    CHECK(other.employee);
}

TEST_CASE("A pay button may name its payment type", "[tender]")
{
    // The Retail checkout pay screen's BH COUPON and MFR COUPON buttons name the store's payment types.
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.addItem(u"draft-beer"_s));
    CHECK_FALSE(pos.tender(u"no such type"_s));
    CHECK(pos.tender(u"CASH"_s));   // by its name, not its id ("cash")
}
