#include <catch2/catch_test_macros.hpp>

#include "app/pos_json.hh"
#include "core/mfr_coupon.hh"
#include "print/document.hh"
#include "print/tickets.hh"
#include "pos_fixture.hh"
#include "qt_catch.hh"

using namespace Qt::StringLiterals;
using namespace vt;
using vt::app::PosService;
using vt::app::PosShared;

// Managing checks: transfer, move, merge, reopen, and their history.

namespace {

QString idOf(const PosService &pos, const QString &name)
{
    for (const QVariant &v : pos.staff()) {
        if (v.toMap()[u"name"_s].toString().startsWith(name))
            return v.toMap()[u"id"_s].toString();
    }
    return {};
}

qint64 openTable(PosService &pos, const QString &table, const char *item = "coffee")
{
    REQUIRE(pos.selectTable(table) == PosService::TableNeedsGuests);
    REQUIRE(pos.startCheck(core::CheckType::DineIn));
    pos.addItem(QString::fromLatin1(item));
    return pos.checkInfo()[u"id"_s].toLongLong();
}

QStringList history(const PosService &pos)
{
    QStringList out;
    for (const QVariant &v : pos.checkHistory())
        out << v.toMap()[u"what"_s].toString();
    return out;
}

} // namespace

TEST_CASE("Transfer a check to another server", "[checks]")
{
    PosShared shared(test::seedPosData(), nullptr);
    PosService front(&shared, u"Front"_s);
    PosService bar(&shared, u"Bar"_s);
    REQUIRE(front.loginWithPin(u"1111"_s));              // Sam
    const qint64 id = openTable(front, u"T1"_s);
    CHECK(front.staff().size() >= 3);
    const QString morgan = idOf(front, u"Morgan"_s);
    REQUIRE_FALSE(morgan.isEmpty());

    CHECK_FALSE(front.transferCheck(u"nobody"_s));
    REQUIRE(front.transferCheck(morgan));                // Sam hands over his own check
    CHECK(front.checkInfo()[u"server"_s].toString().startsWith(u"Morgan"_s));
    CHECK(history(front).last().contains(u"Transferred from Sam to Morgan"_s));
    front.releaseCheck();

    // Now it's Morgan's: another server can't take it.
    REQUIRE(bar.loginWithPin(u"2222"_s));
    REQUIRE(bar.openCheck(id));
    CHECK_FALSE(bar.transferCheck(idOf(bar, u"Sam"_s)));
    bar.releaseCheck();
    bar.logout();
    REQUIRE(bar.loginWithPin(u"1234"_s));                // a manager can
    REQUIRE(bar.openCheck(id));
    REQUIRE(bar.transferCheck(idOf(bar, u"Sam"_s)));
}

TEST_CASE("Move a check to another table", "[checks]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1111"_s));
    openTable(pos, u"T1"_s);
    CHECK_FALSE(pos.moveCheck(u"T1"_s));
    CHECK_FALSE(pos.moveCheck(u"  "_s));
    REQUIRE(pos.moveCheck(u"T5"_s));
    CHECK(pos.checkInfo()[u"label"_s] == u"T5"_s);
    CHECK(pos.tableStatus(u"T5"_s)[u"open"_s].toBool());
    CHECK_FALSE(pos.tableStatus(u"T1"_s)[u"open"_s].toBool());
    CHECK(history(pos).last() == u"Moved from T1 to T5"_s);

    pos.releaseCheck();
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(u"coffee"_s);
    CHECK_FALSE(pos.moveCheck(u"T2"_s));                  // only table checks
}

TEST_CASE("Merge a check into the current one", "[checks]")
{
    test::RecordingSink sink;
    PosShared shared(test::seedPosData(), &sink);
    PosService front(&shared, u"Front"_s);
    PosService bar(&shared, u"Bar"_s);
    REQUIRE(front.loginWithPin(u"1111"_s));
    const qint64 a = openTable(front, u"T1"_s, "coffee");
    front.releaseCheck();
    const qint64 b = openTable(front, u"T2"_s, "cobb");
    REQUIRE(front.tender(u"cash"_s, 500));
    front.releaseCheck();

    // Not while the other check is open elsewhere.
    REQUIRE(bar.loginWithPin(u"1234"_s));
    REQUIRE(bar.openCheck(b));
    REQUIRE(front.openCheck(a));
    CHECK_FALSE(front.mergeCheck(b));
    bar.releaseCheck();

    CHECK_FALSE(front.mergeCheck(a));                     // not into itself
    REQUIRE(front.mergeCheck(b));
    CHECK(front.lines().size() == 2);
    CHECK(front.payments().size() == 1);
    CHECK(front.checkInfo()[u"guests"_s].toInt() == 2);
    CHECK(history(front).last().contains(u"merged into T1"_s));
    CHECK_FALSE(shared.open.contains(b));
    CHECK(sink.checks.at(b).status == core::CheckStatus::Merged);
    CHECK(sink.checks.at(b).lines.empty());
}

TEST_CASE("Reopen a closed check; its cash leaves the drawer until it closes again", "[checks]")
{
    PosService pos(test::seedPosData(), nullptr);   // drawer per terminal
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    pos.logout();

    REQUIRE(pos.loginWithPin(u"1111"_s));
    const qint64 id = openTable(pos, u"T3"_s, "cobb");   // $13.53
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());
    CHECK(pos.drawerInfo()[u"expected"_s].toString() == u"$113.53"_s);
    CHECK(pos.closedChecks().isEmpty());                  // servers don't see the list
    CHECK_FALSE(pos.reopenCheck(id));
    pos.logout();

    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.closedChecks().size() == 1);
    CHECK(pos.closedChecks().first().toMap()[u"label"_s] == u"T3"_s);
    CHECK_FALSE(pos.reopenCheck(9999));
    REQUIRE(pos.reopenCheck(id));
    CHECK(pos.hasCheck());
    CHECK(pos.checkInfo()[u"id"_s].toLongLong() == id);
    CHECK(pos.closedChecks().isEmpty());
    CHECK(pos.drawerInfo()[u"expected"_s].toString() == u"$100.00"_s);
    CHECK(history(pos).last() == u"Reopened"_s);

    // A refund: take the item off, give the cash back, close again.
    REQUIRE(pos.voidItem());                              // sent: voided by a manager
    pos.selectPayment(pos.payments().first().toMap()[u"id"_s].toLongLong());
    REQUIRE(pos.removePayment());
    REQUIRE(pos.closeCheck());
    CHECK(pos.drawerInfo()[u"expected"_s].toString() == u"$100.00"_s);
    REQUIRE(pos.closedChecks().size() == 1);
}

TEST_CASE("Check history: kept with the check, voids and discounts included", "[checks]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    openTable(pos, u"T4"_s, "cobb");
    REQUIRE(pos.sendOrder());
    REQUIRE(pos.voidItem());
    pos.addItem(u"coffee"_s);
    REQUIRE(pos.tender(u"discount"_s));
    const QStringList h = history(pos);
    REQUIRE(h.size() == 2);
    CHECK(h[0].startsWith(u"Voided"_s));
    CHECK(h[1].startsWith(u"Discount"_s));
    CHECK(pos.checkHistory().first().toMap()[u"who"_s].toString().startsWith(u"Morgan"_s));

    const core::Check &c = pos.shared()->open.begin()->second;
    const auto back = app::checkFromJson(app::toJson(c));
    REQUIRE(back);
    CHECK(back->events == c.events);
}

TEST_CASE("Seats and courses: later courses wait until they are fired", "[checks][courses]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1111"_s));
    REQUIRE(pos.selectTable(u"T2"_s) == PosService::TableNeedsGuests);
    REQUIRE(pos.startCheck(core::CheckType::DineIn));
    REQUIRE(pos.setSeat(1));
    pos.addItem(u"cobb"_s);
    REQUIRE(pos.setSeat(2));
    pos.addItem(u"coffee"_s);
    REQUIRE(pos.setCourse(2));
    pos.addItem(u"cobb"_s);                                // seat 2, second course

    QVariantList lines = pos.lines();
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].toMap()[u"seat"_s] == 1);
    CHECK(lines[1].toMap()[u"seat"_s] == 2);
    CHECK(lines[2].toMap()[u"course"_s] == 2);
    CHECK(lines[2].toMap()[u"held"_s].toBool());
    CHECK(pos.checkInfo()[u"heldCount"_s] == 1);

    // Send: the first course goes, the second waits.
    REQUIRE(pos.sendOrder());
    lines = pos.lines();
    CHECK(lines[0].toMap()[u"sent"_s].toBool());
    CHECK_FALSE(lines[2].toMap()[u"sent"_s].toBool());
    CHECK_FALSE(pos.sendOrder());                          // nothing more until it's fired
    CHECK(pos.kitchenTickets().size() == 1);
    CHECK(pos.kitchenTickets().first().toMap()[u"lines"_s].toList().first().toMap()[u"seat"_s] == 1);

    REQUIRE(pos.fireCourse());
    lines = pos.lines();
    CHECK(lines[2].toMap()[u"sent"_s].toBool());
    CHECK(pos.checkInfo()[u"firedCourse"_s] == 2);
    CHECK(pos.kitchenTickets().size() == 2);
    CHECK_FALSE(pos.fireCourse());                         // nothing left on hold

    // Re-seating the selected line.
    pos.selectLine(lines[0].toMap()[u"id"_s].toLongLong());
    REQUIRE(pos.setSeat(3));
    CHECK(pos.lines()[0].toMap()[u"seat"_s] == 3);

    // The kitchen ticket says the seat and the course.
    const core::Check &c = pos.shared()->open.begin()->second;
    print::TicketContext ctx{pos.shared()->settings, [](std::int64_t) { return std::string("1/1"); },
                             [](std::int64_t) { return std::string("12:00"); }, 0};
    const std::string ticket = print::renderText(print::kitchenTicket(c, {c.lines[2]}, "Kitchen", false, ctx), 42);
    CHECK(ticket.find("COURSE 2") != std::string::npos);
    CHECK(ticket.find("S2 1") != std::string::npos);

    // Saved with the check.
    const auto back = app::checkFromJson(app::toJson(c));
    REQUIRE(back);
    CHECK(back->lines[2].course == 2);
    CHECK(back->firedCourse == 2);
}

TEST_CASE("Closing a check sends courses still on hold", "[checks][courses]")
{
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    REQUIRE(pos.selectTable(u"T6"_s) == PosService::TableNeedsGuests);
    REQUIRE(pos.startCheck(core::CheckType::DineIn));
    REQUIRE(pos.setCourse(3));
    pos.addItem(u"coffee"_s);
    REQUIRE(pos.sendOrder() == false);                     // all of it is on hold
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());
    CHECK(pos.kitchenTickets().size() == 1);               // it went out on close
}

TEST_CASE("Bar tabs: opened under a name, kept open, found again", "[checks][tabs]")
{
    app::PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"4444"_s));                 // Jo, the bartender
    CHECK_FALSE(pos.openTab());                           // needs a name
    for (const char ch : {'M', 'i', 'k', 'e'})
        pos.textKey(QString(QChar(ch)));
    REQUIRE(pos.openTab());
    CHECK(pos.checkInfo()[u"label"_s] == u"Mike"_s);
    CHECK(pos.textEntry().isEmpty());
    const qint64 mike = pos.checkInfo()[u"id"_s].toLongLong();
    pos.releaseCheck();                                   // empty, but a tab stays open
    REQUIRE(pos.shared()->open.contains(mike));
    CHECK(pos.shared()->open.at(mike).type == core::CheckType::Tab);

    REQUIRE(pos.openTab(u"Ana"_s));
    pos.addItem(u"draft-beer"_s);
    pos.chooseOption(u"draft"_s, 0);
    pos.finishChoosing();
    REQUIRE(pos.sendOrder());
    pos.releaseCheck();

    // Both on the list as tabs; a dinner table isn't.
    REQUIRE(pos.selectTable(u"T1"_s) == app::PosService::TableNeedsGuests);
    REQUIRE(pos.startCheck(core::CheckType::DineIn));
    pos.releaseCheck();
    int tabs = 0;
    for (const QVariant &c : pos.openChecks())
        tabs += c.toMap()[u"type"_s] == u"tab"_s;
    CHECK(tabs == 2);

    // Back to Mike's tab later.
    REQUIRE(pos.openCheck(mike));
    pos.addItem(u"soda"_s);
    pos.finishChoosing();
    CHECK(pos.lines().size() == 1);
    CHECK(app::checkFromJson(app::toJson(pos.shared()->open.at(mike)))->type == core::CheckType::Tab);
}

TEST_CASE("Orders for later: held, sent by themselves before they're due, another day's wait", "[checks][later]")
{
    app::PosService pos(test::seedPosData(), nullptr);
    const QDate today = QDate::currentDate();
    const auto at = [](QDate d, int h, int m) { return QDateTime(d, QTime(h, m)).toMSecsSinceEpoch(); };
    qint64 clock = at(today, 12, 0);
    pos.setClock([&] { return clock; });
    QStringList notices;
    QObject::connect(&pos, &app::PosService::notice, [&](const QString &n) { notices << n; });
    REQUIRE(pos.loginWithPin(u"1234"_s));

    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    const qint64 id = pos.checkInfo()[u"id"_s].toLongLong();
    pos.addItem(u"cobb"_s);
    CHECK_FALSE(pos.setDueAt(at(today, 11, 0)));                // already past
    REQUIRE(pos.setDueAt(at(today, 18, 30)));
    CHECK(pos.checkInfo()[u"due"_s].toString().contains(u"6:30"_s));
    REQUIRE(pos.sendOrder());                                    // saved, not sent
    CHECK(notices.last().contains(u"6:10"_s));
    CHECK(pos.shared()->open.at(id).unsentCount() == 1);
    CHECK_FALSE(pos.closeCheck());                               // not until it's picked up
    pos.releaseCheck();

    CHECK(pos.fireDueOrders() == 0);
    clock = at(today, 18, 9);
    CHECK(pos.fireDueOrders() == 0);
    clock = at(today, 18, 10);                                   // 20 minutes before
    CHECK(pos.fireDueOrders() == 1);
    CHECK(pos.shared()->open.at(id).unsentCount() == 0);
    CHECK(notices.last().contains(u"sent to the kitchen"_s));
    CHECK(pos.fireDueOrders() == 0);                             // once
    CHECK(pos.kitchenTickets().last().toMap()[u"due"_s].toString().contains(u"6:30"_s));
    print::TicketContext ctx{pos.shared()->settings, [](std::int64_t) { return std::string("1/1"); },
                             [](std::int64_t) { return std::string("6:30 PM"); }, 0};
    const core::Check &later = pos.shared()->open.at(id);
    CHECK(print::renderText(print::kitchenTicket(later, later.lines, "Kitchen", false, ctx), 42).find("READY AT 6:30 PM")
          != std::string::npos);

    REQUIRE(pos.openCheck(id));
    CHECK_FALSE(pos.setDueAt(at(today, 19, 0)));                 // the kitchen has it
    REQUIRE(pos.tender(u"credit"_s));
    REQUIRE(pos.closeCheck());

    // Tomorrow's: paid tomorrow, and it doesn't hold up tonight's end of day.
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    const qint64 tomorrow = pos.checkInfo()[u"id"_s].toLongLong();
    pos.addItem(u"caesar"_s);
    REQUIRE(pos.setDueAt(at(today.addDays(1), 12, 0)));
    CHECK(pos.checkInfo()[u"due"_s].toString().startsWith(u"tomorrow"_s));
    CHECK_FALSE(pos.tender(u"credit"_s));
    CHECK(app::checkFromJson(app::toJson(pos.shared()->open.at(tomorrow)))->dueAt == at(today.addDays(1), 12, 0));
    pos.releaseCheck();
    notices.clear();
    pos.endOfDay();
    CHECK_FALSE(notices.join(u'|').contains(u"open check"_s));
    CHECK(pos.shared()->open.contains(tomorrow));
}

TEST_CASE("A store coupon pays part of the check: sales and tax stay full, not in the drawer", "[checks][coupon]")
{
    app::PosData d = test::seedPosData();
    d.settings.tenders.push_back({"bh-coupon", "BH Coupon", core::TenderKind::Coupon, 0});
    PosService pos(std::move(d), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    pos.logout();

    REQUIRE(pos.loginWithPin(u"1111"_s));
    openTable(pos, u"T3"_s, "cobb");   // $13.53
    const core::Totals before = pos.shared()->open.begin()->second.totals(pos.shared()->settings.tax);
    REQUIRE(pos.tender(u"bh-coupon"_s, 250));   // the button's fixed $2.50
    const core::Check &c = pos.shared()->open.begin()->second;
    const core::Totals t = c.totals(pos.shared()->settings.tax);
    CHECK(t.subtotal == before.subtotal);   // sales stay full
    CHECK(t.tax == before.tax);             // and the tax
    CHECK(t.balance.cents() == before.balance.cents() - 250);
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());
    CHECK(pos.drawerInfo()[u"expected"_s].toString() == u"$111.03"_s);   // only the cash
}

TEST_CASE("A coupon button with its Amount emptied (0) takes the typed amount", "[checks][coupon]")
{
    // Owner 2026-12-13: MFR COUPON (copied from BH COUPON, Amount emptied) said "Enter an amount." after $2.00.
    app::PosData d = test::seedPosData();
    d.settings.tenders.push_back({"mfr-coupon", "MFR Coupon", core::TenderKind::Coupon, 0});
    PosService pos(std::move(d), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1111"_s));
    openTable(pos, u"T3"_s, "cobb");
    const core::Totals before = pos.shared()->open.begin()->second.totals(pos.shared()->settings.tax);
    pos.entryKey(u"200"_s);
    bool ok = false;
    pos.invoke(u"tender"_s, {u"mfr-coupon"_s, 0}, [&ok](const QVariant &r) { ok = r.toBool(); });
    REQUIRE(ok);
    const core::Totals t = pos.shared()->open.begin()->second.totals(pos.shared()->settings.tax);
    CHECK(t.balance.cents() == before.balance.cents() - 200);
}

TEST_CASE("X/Z report: BH coupons and manufacturer coupons each on their own line, with how many", "[checks][coupon][reports]")
{
    // Owner 2026-12-13: "Bh and mfg coupons on separate lines on x and z reports".
    app::PosData d = test::seedPosData();
    d.settings.tenders.push_back({"bh-coupon", "BH Coupon", core::TenderKind::Coupon, 0});
    d.settings.tenders.push_back({"mfr-coupon", "MFR Coupon", core::TenderKind::Coupon, 0});
    PosService pos(std::move(d), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1111"_s));
    openTable(pos, u"T3"_s, "cobb");
    REQUIRE(pos.tender(u"bh-coupon"_s, 250));
    REQUIRE(pos.tender(u"bh-coupon"_s, 250));
    REQUIRE(pos.tender(u"mfr-coupon"_s, 200));
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());

    const auto amount = [](const QVariantMap &report, const QString &first) {
        for (const QVariant &v : report[u"rows"_s].toList()) {
            const QStringList cells = v.toMap()[u"cells"_s].toStringList();
            if (cells.size() > 1 && cells.first() == first)
                return cells.last();
        }
        return QString();
    };
    const QVariantMap sales = pos.report(u"sales"_s);
    CHECK(amount(sales, u"BH Coupon (2)"_s) == u"$5.00"_s);
    CHECK(amount(sales, u"MFR Coupon (1)"_s) == u"$2.00"_s);
}

TEST_CASE("Manufacturer coupon barcode (GS1 8110): read whole", "[checks][coupon][mfr]")
{
    // The owner's PM USA coupon, "$2.00 OFF A PACK ANY STYLE MARLBORO" (2026-12-13): no date in the barcode.
    const auto m = vt::core::parseMfrCoupon("811010028200148508320011012159328820109567878");
    REQUIRE(m.has_value());
    CHECK(m->companyPrefix == "0028200");
    CHECK(m->offerCode == "148508");
    CHECK(m->saveValue == 200);
    CHECK(m->purchaseRequirement == 1);
    CHECK(m->requirementCode == 0);
    CHECK(m->familyCode == "121");
    CHECK(m->serial == "328820109567878");
    CHECK(m->expires.empty());
    CHECK(m->centsOff());
    // With an expiration date (field 3) and the scanner's "]e0" in front.
    const auto e = vt::core::parseMfrCoupon("]e081101002820014850832001101213271231");
    REQUIRE(e.has_value());
    CHECK(e->expires == "20271231");
    // Not coupons: a UPC, a cut-off coupon.
    CHECK_FALSE(vt::core::parseMfrCoupon("012345678905").has_value());
    CHECK_FALSE(vt::core::parseMfrCoupon("8110100282001485083200").has_value());
}

TEST_CASE("A scanned manufacturer coupon is taken at its value on the MFR coupon payment type", "[checks][coupon][mfr]")
{
    app::PosData d = test::seedPosData();
    d.settings.tenders.push_back({"bh-coupon", "BH Coupon", core::TenderKind::Coupon, 0});
    d.settings.tenders.push_back({"mfr-coupon", "MFR Coupon", core::TenderKind::Coupon, 0});
    PosService pos(std::move(d), nullptr);
    REQUIRE(pos.loginWithPin(u"1111"_s));
    openTable(pos, u"T3"_s, "cobb");
    const core::Totals before = pos.shared()->open.begin()->second.totals(pos.shared()->settings.tax);
    const QString coupon = u"811010028200148508320011012159328820109567878"_s;
    REQUIRE(pos.scanMfrCoupon(coupon));
    const core::Check &c = pos.shared()->open.begin()->second;
    CHECK(c.totals(pos.shared()->settings.tax).balance.cents() == before.balance.cents() - 200);
    CHECK(c.payments.back().tenderId == "mfr-coupon");
    CHECK(c.payments.back().reference == "mfr:0028200-148508-328820109567878");
    CHECK_FALSE(pos.scanMfrCoupon(coupon));   // the same coupon twice
    CHECK_FALSE(pos.scanMfrCoupon(u"81101002820014850832001101213200101"_s));   // expired 1/1/2020
}

TEST_CASE("Gross Profit by Department: today's sales, on its own report and in End of Day", "[checks][reports][gp]")
{
    // Owner 2026-12-15: GP numbers on the End of Day report.
    PosService pos(test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    pos.logout();
    REQUIRE(pos.loginWithPin(u"1111"_s));
    openTable(pos, u"T3"_s, "cobb");
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());
    const QVariantMap gp = pos.report(u"gp"_s);
    CHECK(gp[u"title"_s].toString() == u"Gross Profit by Department"_s);
    bool total = false;
    for (const QVariant &v : gp[u"rows"_s].toList())
        if (v.toMap()[u"cells"_s].toStringList().value(0) == u"All departments"_s)
            total = true;
    CHECK(total);
    // ViewTouch's own numbers, with GP in dollars; no ILSA wording (owner 2026-12-18).
    CHECK(gp[u"columns"_s].toStringList()
          == QStringList{u"Department"_s, u"Units"_s, u"Retail"_s, u"Discount"_s, u"Cost"_s, u"Buydowns"_s,
                         u"GP $"_s, u"GP %"_s, u"No-cost sales"_s});
    for (const QVariant &v : gp[u"rows"_s].toList())
        CHECK_FALSE(v.toMap()[u"cells"_s].toStringList().join(u' ').contains(u"ILSA"_s));
}
