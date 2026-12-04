#include <catch2/catch_test_macros.hpp>

#include "pos_fixture.hh"
#include "print/document.hh"
#include "print/tickets.hh"
#include "qt_catch.hh"

#include <QTest>
#include <QUrlQuery>

using namespace Qt::StringLiterals;
using namespace vt;
using vt::app::PosService;
using vt::app::PosShared;

// The guest's receipt: printed where the server chooses (a handheld),
// printed or offered after paying (per terminal), emailed by Stripe.

namespace {

struct Printed : app::PosPrinter {
    std::vector<std::pair<std::int64_t, std::string>> receipts;   // check, printer
    void printKitchen(const core::PosSettings &, const core::Check &, const std::vector<core::OrderLine> &, bool) override {}
    void printReceipt(const core::PosSettings &, const core::Check &c, const std::string &p) override { receipts.emplace_back(c.id, p); }
    void printReport(const core::PosSettings &, const core::Report &, const std::string &) override {}
    void openDrawer(const core::PosSettings &, const std::string &) override {}
};

app::PosData store(const std::string &receiptPrinter, const std::string &afterPaying)
{
    app::PosData data = test::seedPosData();
    core::PrinterConfig host;
    host.id = "host";
    host.name = "Host Stand";
    host.type = "file";
    host.receipts = true;
    data.settings.printers.push_back(host);
    core::TerminalConfig t;
    t.name = "Handheld";
    t.receiptPrinter = receiptPrinter;
    t.afterPaying = afterPaying;
    data.settings.terminals.push_back(t);
    return data;
}

qint64 payCash(PosService &pos)
{
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    REQUIRE(pos.addItem(u"coffee"_s));
    const qint64 id = pos.checkInfo()[u"id"_s].toLongLong();
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());
    return id;
}

QStringList printerNames(const QVariantMap &offer)
{
    QStringList out;
    for (const QVariant &p : offer[u"printers"_s].toList())
        out << p.toMap()[u"name"_s].toString();
    return out;
}

} // namespace

TEST_CASE("Receipts: a handheld chooses the printer each time", "[receipts]")
{
    PosShared shared(store("ask", ""), nullptr);
    Printed printed;
    shared.printer = &printed;
    PosService pos(&shared, u"Handheld"_s);
    const qint64 id = payCash(pos);
    CHECK(pos.receiptOffer().isEmpty());          // nothing after paying (this terminal's choice)
    CHECK(printed.receipts.empty());

    REQUIRE(pos.printReceipt());                  // Print Receipt: where?
    const QVariantMap offer = pos.receiptOffer();
    CHECK(offer[u"checkId"_s].toLongLong() == id);
    CHECK(printerNames(offer) == QStringList{u"Receipt"_s, u"Host Stand"_s});   // not the kitchen's
    CHECK_FALSE(offer[u"canEmail"_s].toBool());   // cash: nothing for Stripe to email
    CHECK(printed.receipts.empty());
    REQUIRE(pos.printReceiptOn(id, u"host"_s));
    CHECK(printed.receipts == decltype(printed.receipts){{id, "host"}});
    CHECK(pos.receiptOffer().isEmpty());
    CHECK_FALSE(pos.printReceiptOn(id, u"nowhere"_s));

    // A copy from Find a Check asks too.
    pos.searchChecks(u"#%1"_s.arg(id), 0);
    for (int i = 0; i < 300 && pos.checkSearch()[u"loading"_s].toBool(); ++i)
        QTest::qWait(10);
    REQUIRE(pos.reprintCheck(id));
    CHECK(pos.receiptOffer()[u"checkId"_s].toLongLong() == id);
    pos.noReceipt();
    CHECK(pos.receiptOffer().isEmpty());
    CHECK(printed.receipts.size() == 1);
}

TEST_CASE("Receipts: printed or offered after paying, per terminal", "[receipts]")
{
    SECTION("print: on the terminal's printer, by itself")
    {
        PosShared shared(store("host", "print"), nullptr);
        Printed printed;
        shared.printer = &printed;
        PosService pos(&shared, u"Handheld"_s);
        const qint64 id = payCash(pos);
        CHECK(printed.receipts == decltype(printed.receipts){{id, "host"}});
        CHECK(pos.receiptOffer().isEmpty());
    }
    SECTION("print, but the printer is chosen each time: asked where")
    {
        PosShared shared(store("ask", "print"), nullptr);
        Printed printed;
        shared.printer = &printed;
        PosService pos(&shared, u"Handheld"_s);
        const qint64 id = payCash(pos);
        CHECK(printed.receipts.empty());
        CHECK(pos.receiptOffer()[u"checkId"_s].toLongLong() == id);
    }
    SECTION("ask: print, email or none")
    {
        PosShared shared(store("", "ask"), nullptr);
        Printed printed;
        shared.printer = &printed;
        PosService pos(&shared, u"Handheld"_s);
        const qint64 id = payCash(pos);
        CHECK(pos.receiptOffer()[u"checkId"_s].toLongLong() == id);
        pos.noReceipt();
        CHECK(printed.receipts.empty());
    }
    SECTION("other terminals: as before")
    {
        PosShared shared(store("", "ask"), nullptr);
        Printed printed;
        shared.printer = &printed;
        PosService pos(&shared, u"Register"_s);
        payCash(pos);
        CHECK(pos.receiptOffer().isEmpty());
        CHECK(printed.receipts.empty());
    }
}

TEST_CASE("Receipts: Stripe emails the receipt for a card from a Stripe reader", "[receipts][cards]")
{
    PosShared shared(store("", "ask"), nullptr);
    shared.settings.stripeSecretKey = "sk_test_x";
    QStringList calls;
    shared.stripeCall = [&](const QString &method, const QString &path, const QString &form,
                            std::function<void(const QJsonObject &, const QString &)> done) {
        calls << method + u' ' + path + (form.isEmpty() ? QString() : u" ?"_s + form);
        if (path == u"/v1/payment_intents/pi_7")
            return done({{u"latest_charge"_s, u"ch_7"_s}}, {});
        return done({}, {});
    };
    PosService pos(&shared, u"Handheld"_s);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    REQUIRE(pos.addItem(u"coffee"_s));
    const qint64 id = pos.checkInfo()[u"id"_s].toLongLong();
    REQUIRE(pos.recordCardPayment({{u"reference"_s, u"pi_7"_s}, {u"amountCents"_s, 298}, {u"tipCents"_s, 0},
                                   {u"checkId"_s, id}, {u"tenderId"_s, u"credit"_s}, {u"processor"_s, u"stripe"_s}}));
    if (pos.hasCheck())
        REQUIRE(pos.closeCheck());
    const QVariantMap offer = pos.receiptOffer();
    REQUIRE(offer[u"checkId"_s].toLongLong() == id);
    CHECK(offer[u"canEmail"_s].toBool());

    CHECK_FALSE(pos.emailReceipt(id, u"not an email"_s));
    REQUIRE(pos.emailReceipt(id, u"guest@example.com"_s));
    CHECK(calls.contains(u"GET /v1/payment_intents/pi_7"_s));
    CHECK(calls.contains(u"POST /v1/charges/ch_7 ?receipt_email=guest%40example.com"_s));
    CHECK(pos.receiptOffer().isEmpty());
}

TEST_CASE("Receipts: a check paid in cash can't be emailed", "[receipts]")
{
    PosShared shared(store("", "ask"), nullptr);
    shared.settings.stripeSecretKey = "sk_test_x";
    shared.stripeCall = [](const QString &, const QString &, const QString &,
                           std::function<void(const QJsonObject &, const QString &)> done) { done({}, {}); };
    PosService pos(&shared, u"Handheld"_s);
    const qint64 id = payCash(pos);
    CHECK_FALSE(pos.emailReceipt(id, u"guest@example.com"_s));
}

TEST_CASE("Receipts: a card taken offline: the receipt says approval pending; the email goes once it reaches Stripe", "[receipts][cards][offlinecards]")
{
    PosShared shared(store("", "ask"), nullptr);
    shared.settings.stripeSecretKey = "sk_test_x";
    shared.settings.offlineCards = true;
    QStringList calls;
    bool internet = true;
    shared.stripeCall = [&](const QString &method, const QString &path, const QString &form,
                            std::function<void(const QJsonObject &, const QString &)> done) {
        if (!internet)
            return done({}, u"Host not found"_s);
        calls << method + u' ' + path + (form.isEmpty() ? QString() : u" ?"_s + form);
        if (path.startsWith(u"/v1/payment_intents/pi_"_s))
            return done({{u"latest_charge"_s, u"ch_"_s + path.section(u'_', 2)}}, {});
        return done({}, {});
    };
    PosService pos(&shared, u"Handheld"_s);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    REQUIRE(pos.addItem(u"coffee"_s));
    const qint64 id = pos.checkInfo()[u"id"_s].toLongLong();
    REQUIRE(pos.recordCardPayment({{u"offline"_s, true}, {u"localRef"_s, u"loc9"_s}, {u"amountCents"_s, 298},
                                   {u"tipCents"_s, 0}, {u"checkId"_s, id}, {u"tenderId"_s, u"credit"_s},
                                   {u"processor"_s, u"stripe"_s}, {u"brand"_s, u"visa"_s}, {u"last4"_s, u"4242"_s}}));
    if (pos.hasCheck())
        REQUIRE(pos.closeCheck());
    const auto checkNow = [&]() -> const core::Check & {
        for (const core::Check &c : shared.closedToday)
            if (c.id == id)
                return c;
        FAIL("no check");
        return shared.closedToday.front();
    };

    // The printed receipt: approval pending, no Stripe id yet.
    const std::string receipt = print::renderText(
        print::receipt(checkNow(), {shared.settings, [](std::int64_t) { return std::string("Oct 8"); },
                                    [](std::int64_t) { return std::string("10:31 AM"); }, 0}), 42);
    CHECK(receipt.find("Approval pending") != std::string::npos);
    CHECK(receipt.find("offline:") == std::string::npos);

    // Emailed: kept on the check; nothing asked of Stripe yet.
    REQUIRE(pos.emailReceipt(id, u"guest@example.com"_s));
    CHECK(checkNow().receiptEmail == "guest@example.com");
    CHECK_FALSE(checkNow().receiptEmailSent);
    CHECK(calls.isEmpty());

    // The card reaches Stripe: the receipt goes.
    REQUIRE(pos.cardForwarded({{u"localRef"_s, u"loc9"_s}, {u"status"_s, u"ok"_s}, {u"id"_s, u"pi_9"_s}}));
    QTest::qWait(20);
    CHECK(calls.contains(u"GET /v1/payment_intents/pi_9"_s));
    CHECK(calls.contains(u"POST /v1/charges/ch_9 ?receipt_email=guest%40example.com"_s));
    CHECK(checkNow().receiptEmailSent);
    const std::string later = print::renderText(
        print::receipt(checkNow(), {shared.settings, [](std::int64_t) { return std::string("Oct 8"); },
                                    [](std::int64_t) { return std::string("10:31 AM"); }, 0}), 42);
    CHECK(later.find("Approval pending") == std::string::npos);
    CHECK(later.find("pi_9") != std::string::npos);
}

TEST_CASE("Receipts: emailed with the internet down: it waits and goes by itself", "[receipts][cards]")
{
    PosShared shared(store("", "ask"), nullptr);
    shared.settings.stripeSecretKey = "sk_test_x";
    QStringList calls;
    bool internet = true;
    shared.stripeCall = [&](const QString &method, const QString &path, const QString &form,
                            std::function<void(const QJsonObject &, const QString &)> done) {
        if (!internet)
            return done({}, u"Host not found"_s);
        calls << method + u' ' + path + (form.isEmpty() ? QString() : u" ?"_s + form);
        if (path == u"/v1/payment_intents/pi_7")
            return done({{u"latest_charge"_s, u"ch_7"_s}}, {});
        return done({}, {});
    };
    PosService pos(&shared, u"Handheld"_s);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    REQUIRE(pos.startCheck(core::CheckType::Quick));
    REQUIRE(pos.addItem(u"coffee"_s));
    const qint64 id = pos.checkInfo()[u"id"_s].toLongLong();
    REQUIRE(pos.recordCardPayment({{u"reference"_s, u"pi_7"_s}, {u"amountCents"_s, 298}, {u"tipCents"_s, 0},
                                   {u"checkId"_s, id}, {u"tenderId"_s, u"credit"_s}, {u"processor"_s, u"stripe"_s}}));
    if (pos.hasCheck())
        REQUIRE(pos.closeCheck());
    internet = false;
    REQUIRE(pos.emailReceipt(id, u"guest@example.com"_s));
    const auto sent = [&] {
        for (const core::Check &c : shared.closedToday)
            if (c.id == id)
                return c.receiptEmailSent;
        return false;
    };
    CHECK_FALSE(sent());
    // The internet is back: the next round sends it.
    internet = true;
    shared.receiptTried.clear();
    pos.sendWaitingReceipts();
    CHECK(calls.contains(u"POST /v1/charges/ch_7 ?receipt_email=guest%40example.com"_s));
    CHECK(sent());
}

TEST_CASE("Receipts: a gift receipt lists the items with no prices", "[receipts]")
{
    core::PosSettings settings;
    settings.storeName = "Test Store";
    core::Check c;
    c.id = 41;
    core::OrderLine a;
    a.itemId = "lighter"; a.name = "Lighter"; a.unitPrice = Money::fromCents(299); a.quantity = 2;
    core::OrderLine gone;
    gone.itemId = "cigar"; gone.name = "Cigar"; gone.unitPrice = Money::fromCents(1250); gone.corrected = true; gone.voided = true;
    c.lines = {a, gone};
    const print::TicketContext ctx{settings, [](std::int64_t) { return std::string("Oct 8"); },
                                   [](std::int64_t) { return std::string("10:31 AM"); }, 0};
    const std::string gift = print::renderText(print::giftReceipt(c, ctx), 42);
    CHECK(gift.find("GIFT RECEIPT") != std::string::npos);
    CHECK(gift.find("2 x Lighter") != std::string::npos);
    CHECK(gift.find("Cigar") == std::string::npos);
    CHECK(gift.find("2.99") == std::string::npos);
    CHECK(gift.find("5.98") == std::string::npos);
    CHECK(gift.find("*****") != std::string::npos);   // where the prices go
    const std::string full = print::renderText(print::receipt(c, ctx), 42);
    CHECK(full.find("5.98") != std::string::npos);
}

TEST_CASE("Receipts: a reprint shows the refunds given back since", "[receipts][refunds]")
{
    core::PosSettings settings;
    settings.storeName = "Test Store";
    core::Check c;
    c.id = 253;
    core::OrderLine a;
    a.itemId = "lighter"; a.name = "Lighter"; a.unitPrice = Money::fromCents(1000); a.quantity = 1;
    c.lines = {a};
    core::Refund r;
    r.amount = Money::fromCents(250);
    r.tenderName = "Credit Card";
    r.reason = "Wrong item";
    r.at = 1;
    c.refunds = {r};
    const print::TicketContext ctx{settings, [](std::int64_t) { return std::string("Dec 3"); },
                                   [](std::int64_t) { return std::string("6:58 PM"); }, 0};
    const std::string text = print::renderText(print::receipt(c, ctx), 42);
    CHECK(text.find("REFUNDS") != std::string::npos);
    CHECK(text.find("Wrong item") != std::string::npos);
    CHECK(text.find("-$2.50") != std::string::npos);
    CHECK(text.find("Net after refunds") != std::string::npos);
}

TEST_CASE("Receipts: a store coupon is printed with the items and comes off after the total", "[receipts][coupon]")
{
    core::PosSettings settings;
    settings.storeName = "Test Store";
    core::Check c;
    c.id = 254;
    core::OrderLine a;
    a.itemId = "lighter"; a.name = "Lighter"; a.unitPrice = Money::fromCents(1000); a.quantity = 1;
    c.lines = {a};
    c.addPayment(core::Tender{"bh-coupon", "BH Coupon", core::TenderKind::Coupon, 0}, Money::fromCents(250));
    const print::TicketContext ctx{settings, [](std::int64_t) { return std::string("Dec 3"); },
                                   [](std::int64_t) { return std::string("7:10 PM"); }, 0};
    const std::string text = print::renderText(print::receipt(c, ctx), 42);
    const auto coupon = text.find("BH COUPON");
    REQUIRE(coupon != std::string::npos);
    CHECK(coupon < text.find("Subtotal"));          // with the items
    CHECK(text.find("Less coupons") != std::string::npos);
    CHECK(text.find("To pay") != std::string::npos);
    CHECK(text.find("BH Coupon") == std::string::npos);   // not again with the payments
}
