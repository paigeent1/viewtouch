#include <catch2/catch_test_macros.hpp>

#include "app/pos_json.hh"
#include "app/pos_service.hh"
#include "net/pax_terminal.hh"
#include "pos_fixture.hh"
#include "net/poslink.hh"
#include "qt_catch.hh"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>

#include <functional>
#include <optional>

using namespace Qt::StringLiterals;
using namespace vt::net;
namespace pl = vt::net::poslink;

// The PAX card terminal (POSLink over the store network): the messages, and
// the conversation with a pretend terminal on this computer.

namespace {

template <typename F>
bool waitFor(F condition, int msec = 3000)
{
    QElapsedTimer t;
    t.start();
    while (!condition() && t.elapsed() < msec) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    return condition();
}

std::string fields(std::initializer_list<std::string> f)
{
    std::string out;
    bool first = true;
    for (const auto &s : f) {
        if (!first)
            out += pl::FS;
        out += s;
        first = false;
    }
    return out;
}

std::string us(std::initializer_list<std::string> f)
{
    std::string out;
    bool first = true;
    for (const auto &s : f) {
        if (!first)
            out += pl::US;
        out += s;
        first = false;
    }
    return out;
}

// A credit answer: status, command, version, result, text, host, type,
// amounts, account, trace, AVS, commercial, ecom, ext data.
std::string creditAnswer(const std::string &result, const std::string &host, const std::string &amounts,
                         const std::string &ext = "HREF=7001")
{
    return fields({"0", "T01", "1.35", result, result == "000000" ? "OK" : "ABORTED", host, "01", amounts,
                   us({"4111", "2", "", "", "", "", "01"}), us({"1", "913"}), "", "", "", ext});
}

std::string framed(const std::string &body)
{
    std::string m(1, pl::STX);
    m += body;
    m += pl::ETX;
    m += pl::lrc(body + pl::ETX);
    return m;
}

// A PAX terminal on this computer: reads each request, ACKs it, and hands it
// to `reply`, which writes (or doesn't) its answer.
struct FakeTerminal {
    QTcpServer server;
    QPointer<QTcpSocket> conn;
    std::string got;                    // everything ViewTouch sent
    std::vector<std::string> requests;  // each request's body
    std::function<void(FakeTerminal &, const std::string &body)> reply;

    FakeTerminal()
    {
        REQUIRE(server.listen(QHostAddress::LocalHost));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            conn = server.nextPendingConnection();
            QObject::connect(conn, &QTcpSocket::readyRead, conn, [this] {
                const QByteArray in = conn->readAll();
                got.append(in.constData(), std::size_t(in.size()));
                std::string_view rest(got);
                rest.remove_prefix(seen);
                for (auto t = pl::take(rest); t.what != pl::Got::Need; t = pl::take(rest)) {
                    rest.remove_prefix(t.used);
                    seen += t.used;
                    if (t.what == pl::Got::Message) {
                        requests.push_back(t.body);
                        conn->write(QByteArray(1, pl::ACK));
                        if (reply)
                            reply(*this, t.body);
                    }
                }
            });
        });
    }
    QString address() const { return u"127.0.0.1:%1"_s.arg(server.serverPort()); }
    void send(const std::string &bytes) { conn->write(QByteArray(bytes.data(), qsizetype(bytes.size()))); }
    bool gotAck() const { return got.find(pl::ACK) != std::string::npos; }
    std::size_t seen = 0;
};

std::optional<QVariantMap> run(PaxTerminal &pax, const QString &address, const QVariantMap &request, int msec = 3000)
{
    std::optional<QVariantMap> out;
    pax.send(address, request, [&](const QVariantMap &a) { out = a; });
    waitFor([&] { return out.has_value(); }, msec);
    return out;
}

} // namespace

TEST_CASE("POSLink messages: framing, the LRC, requests and answers", "[pax]")
{
    pl::Request r;
    r.type = "sale";
    r.amountCents = 1550;
    r.tipCents = 500;
    r.ecrRef = "42";
    r.invoice = "913";
    const std::string m = *pl::build(r);
    const auto t = pl::take(m);
    REQUIRE(t.what == pl::Got::Message);
    CHECK(t.used == m.size());
    // credit sale; $10.50 plus a $5 tip the guest already chose
    CHECK(t.body == fields({"T00", "1.35", "01", us({"1050", "500"}), "", us({"42", "913"}), "", "", "", "", ""}));

    std::string bad = m;
    bad.back() ^= 1;
    CHECK(pl::take(bad).what == pl::Got::BadLrc);
    CHECK(pl::take(m.substr(0, m.size() - 1)).what == pl::Got::Need);
    CHECK(pl::take(std::string(1, pl::ACK) + m).what == pl::Got::Ack);

    // Follow-ups name the original by its HREF; a void sends no amount.
    r = {};
    r.type = "void";
    r.ecrRef = "43";
    CHECK_FALSE(pl::build(r).has_value());   // no reference: refused
    r.reference = "7001";
    CHECK(pl::take(*pl::build(r)).body == fields({"T00", "1.35", "16", "", "", "43", "", "", "", "", "HREF=7001"}));
    r.type = "postauth";
    r.amountCents = 2400;
    CHECK(pl::take(*pl::build(r)).body == fields({"T00", "1.35", "04", "2400", "", "43", "", "", "", "", "HREF=7001"}));
    r.type = "refill";
    CHECK_FALSE(pl::build(r).has_value());
    // The guest may add a tip on the terminal; PIN debit; run it again.
    r = {};
    r.type = "sale";
    r.amountCents = 5;
    r.askTip = true;
    r.allowDuplicate = true;
    r.ecrRef = "44";
    CHECK(pl::take(*pl::build(r)).body
          == fields({"T00", "1.35", "01", "005", us({"", "", "", "", "", "1"}), "44", "", "", "", "", "TIPREQ=1"}));
    r.debit = true;
    CHECK(pl::take(*pl::build(r)).body.substr(0, 4) == "T02" + std::string(1, pl::FS));
    CHECK(pl::take(pl::cancelMessage()).body == fields({"A14", "1.35", ""}));

    const auto ok = pl::parse(creditAnswer("000000", us({"00", "APPROVAL", "123456", "998877"}), us({"1550", "", "500"})));
    CHECK(ok.approved);
    CHECK_FALSE(ok.partial);
    CHECK(ok.reference == "7001");
    CHECK(ok.brand == "visa");
    CHECK(ok.last4 == "4111");
    CHECK(ok.entry == "tap");
    CHECK(ok.authCode == "123456");
    CHECK(ok.amountCents == 1550);
    CHECK(ok.tipCents == 500);
    CHECK(ok.message == "APPROVAL");

    const auto part = pl::parse(creditAnswer("000000", us({"10", "PARTIAL APPROVAL"}), us({"10000", "5500"})));
    CHECK(part.approved);
    CHECK(part.partial);
    CHECK(part.dueCents == 5500);

    const auto declined = pl::parse(creditAnswer("000100", us({"05", "DECLINE"}), ""));
    CHECK_FALSE(declined.approved);
    CHECK_FALSE(declined.canceled);
    CHECK(declined.message == "DECLINE");
    CHECK(pl::parse(fields({"0", "T01", "1.35", "100002", "ABORTED"})).canceled);
    CHECK(pl::parse(fields({"0", "T01", "1.35", "100011", "DUP TRANSACTION"})).duplicate);
}

TEST_CASE("PAX terminal on the network: approved, declined, partial, canceled, no answer", "[pax]")
{
    PaxTerminal pax;
    pax.setTimeouts(1500, 1500, 1500);
    CHECK_FALSE(PaxTerminal::parseAddress(u"simulated"_s, nullptr, nullptr));
    QString host;
    quint16 port = 0;
    REQUIRE(PaxTerminal::parseAddress(u"192.168.1.50"_s, &host, &port));
    CHECK(port == 10009);
    REQUIRE(PaxTerminal::parseAddress(u"192.168.1.50:4000"_s, &host, &port));
    CHECK((host == u"192.168.1.50"_s && port == 4000));

    SECTION("approved: the reference, the card, a tip added on the terminal, our ACK") {
        FakeTerminal t;
        t.reply = [](FakeTerminal &f, const std::string &) {
            f.send(framed(creditAnswer("000000", us({"00", "APPROVAL", "123456"}), us({"1850", "", "800"}))));
        };
        const auto a = run(pax, t.address(), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1550}, {u"tipCents"_s, 500},
                                              {u"invoice"_s, 913}, {u"askTip"_s, true}});
        REQUIRE(a);
        CHECK(a->value(u"approved"_s).toBool());
        CHECK(a->value(u"reference"_s).toString() == u"7001"_s);
        CHECK(a->value(u"brand"_s).toString() == u"visa"_s);
        CHECK(a->value(u"last4"_s).toString() == u"4111"_s);
        CHECK(a->value(u"amountCents"_s).toLongLong() == 1850);
        CHECK(a->value(u"tipCents"_s).toLongLong() == 300);   // $8 on the terminal, $5 of it ours
        REQUIRE(t.requests.size() == 1);
        const auto f = pl::split(t.requests[0], pl::FS);
        CHECK(f[0] == "T00");
        CHECK(f[2] == "01");
        CHECK(f[3] == us({"1050", "500"}));
        CHECK(pl::split(f[5], pl::US)[1] == "913");
        CHECK(f.back().empty());   // a tip was chosen already: no tip prompt
        CHECK(waitFor([&] { return t.gotAck(); }));
    }

    SECTION("declined: not approved, the bank's words") {
        FakeTerminal t;
        t.reply = [](FakeTerminal &f, const std::string &) {
            f.send(framed(creditAnswer("000100", us({"05", "DECLINE"}), "")));
        };
        const auto a = run(pax, t.address(), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1000}});
        REQUIRE(a);
        CHECK_FALSE(a->value(u"approved"_s).toBool());
        CHECK_FALSE(a->value(u"unknown"_s).toBool());
        CHECK(a->value(u"message"_s).toString() == u"DECLINE"_s);
    }

    SECTION("partly approved: what was charged, what's still due") {
        FakeTerminal t;
        t.reply = [](FakeTerminal &f, const std::string &) {
            f.send(framed(creditAnswer("000000", us({"10", "PARTIAL APPROVAL"}), us({"1000", "550"}))));
        };
        const auto a = run(pax, t.address(), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1550}});
        REQUIRE(a);
        CHECK(a->value(u"approved"_s).toBool());
        CHECK(a->value(u"partial"_s).toBool());
        CHECK(a->value(u"amountCents"_s).toLongLong() == 1000);
        CHECK(a->value(u"dueCents"_s).toLongLong() == 550);
    }

    SECTION("a garbled answer is asked for again") {
        FakeTerminal t;
        t.reply = [](FakeTerminal &f, const std::string &) {
            std::string bad = framed(creditAnswer("000000", us({"00", "APPROVAL"}), "1000"));
            bad.back() ^= 1;
            f.send(bad);
        };
        bool resent = false;
        QObject::connect(&t.server, &QTcpServer::newConnection, &t.server, [&] {
            QObject::connect(t.conn, &QTcpSocket::readyRead, t.conn, [&] {
                if (!resent && t.got.find(pl::NAK) != std::string::npos) {
                    resent = true;
                    t.send(framed(creditAnswer("000000", us({"00", "APPROVAL"}), "1000")));
                }
            });
        });
        const auto a = run(pax, t.address(), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1000}});
        REQUIRE(a);
        CHECK(resent);
        CHECK(a->value(u"approved"_s).toBool());
    }

    SECTION("Cancel: the terminal is told to stop and says aborted") {
        FakeTerminal t;
        t.reply = [](FakeTerminal &f, const std::string &body) {
            if (body.starts_with("A14"))
                f.send(framed(fields({"0", "T01", "1.35", "100002", "ABORTED"})));
        };
        std::optional<QVariantMap> a;
        pax.send(t.address(), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1000}}, [&](const QVariantMap &m) { a = m; });
        REQUIRE(waitFor([&] { return t.requests.size() == 1; }));
        // Another screen's card while this one waits: busy, nothing charged.
        const auto busy = run(pax, t.address(), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 500}});
        REQUIRE(busy);
        CHECK(busy->value(u"unavailable"_s).toBool());
        pax.cancel(t.address());
        REQUIRE(waitFor([&] { return a.has_value(); }));
        CHECK(t.requests.size() == 2);
        CHECK(t.requests[1].starts_with("A14"));
        CHECK(a->value(u"canceled"_s).toBool());
        CHECK_FALSE(a->value(u"approved"_s).toBool());
    }

    SECTION("the request went out and nothing came back: maybe charged, not declined") {
        FakeTerminal t;
        t.reply = [](FakeTerminal &f, const std::string &) { f.conn->disconnectFromHost(); };
        const auto a = run(pax, t.address(), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1000}});
        REQUIRE(a);
        CHECK_FALSE(a->value(u"approved"_s).toBool());
        CHECK(a->value(u"unknown"_s).toBool());

        FakeTerminal quiet;   // answers nothing at all
        const auto b = run(pax, quiet.address(), {{u"type"_s, u"auth"_s}, {u"amountCents"_s, 1000}});
        REQUIRE(b);
        CHECK(b->value(u"unknown"_s).toBool());
    }

    SECTION("nobody there: nothing was sent, so nothing was charged") {
        quint16 closed = 0;
        {
            QTcpServer s;
            REQUIRE(s.listen(QHostAddress::LocalHost));
            closed = s.serverPort();
        }
        const auto a = run(pax, u"127.0.0.1:%1"_s.arg(closed), {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1000}});
        REQUIRE(a);
        CHECK_FALSE(a->value(u"approved"_s).toBool());
        CHECK_FALSE(a->value(u"unknown"_s).toBool());
        CHECK(a->value(u"unavailable"_s).toBool());
        const auto bad = run(pax, u"not an address"_s, {{u"type"_s, u"sale"_s}, {u"amountCents"_s, 1000}});
        REQUIRE(bad);
        CHECK_FALSE(bad->value(u"approved"_s).toBool());
    }
}

TEST_CASE("Store's PAX on every register: off keeps cards typed in; on, any screen's Credit Card goes to it", "[pax][cards]")
{
    using vt::app::PosService;
    PosService pos(vt::test::seedPosData(), nullptr);
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
    PaxTerminal pax;
    pax.setTimeouts(1500, 1500, 1500);
    pos.shared()->paxCall = [&pax](const QString &address, const QVariantMap &request,
                                   std::function<void(const QVariantMap &)> done) { pax.send(address, request, std::move(done)); };
    FakeTerminal t;
    t.reply = [](FakeTerminal &f, const std::string &) {
        f.send(framed(creditAnswer("000000", us({"00", "APPROVAL", "123456"}), "298")));
    };
    QVariantMap reader = pos.adminNewRecord(u"cardReaders"_s);
    reader[u"label"_s] = u"Counter PAX"_s;
    reader[u"address"_s] = t.address();
    REQUIRE(pos.adminSave(u"cardReaders"_s, -1, reader));

    // Off (as the stores run now): no screen sends cards to the PAX.
    PosService tablet(pos.shared(), u"Tablet 3"_s);
    CHECK(pos.terminalCardReader().isEmpty());
    CHECK(tablet.terminalCardReader().isEmpty());

    // On: every screen, a tablet the store has never seen too.
    QVariantMap store = pos.adminRecords(u"store"_s).value(0).toMap();
    store[u"cardsOnStorePax"_s] = true;
    REQUIRE(pos.adminSave(u"store"_s, 0, store));
    CHECK(pos.shared()->settings.cardsOnStorePax);
    CHECK(vt::app::settingsFromJson(vt::app::toJson(pos.shared()->settings)).cardsOnStorePax);
    const QString counter = u"counter:pax:"_s + t.address();
    CHECK(pos.terminalCardReader() == counter);
    CHECK(tablet.terminalCardReader() == counter);

    REQUIRE(pos.startCheck(vt::core::CheckType::Quick));
    REQUIRE(pos.addItem(u"coffee"_s));   // $2.98
    REQUIRE(pos.startCounterCharge(u"credit"_s));
    REQUIRE(waitFor([&] { return pos.counterCharge().isEmpty(); }));
    REQUIRE(pos.payments().size() == 1);
    CHECK(pos.totals()[u"balanceCents"_s].toLongLong() == 0);
    REQUIRE(t.requests.size() == 1);
    CHECK(pl::split(t.requests[0], pl::FS)[3] == "298");

    // The PAX can't be reached: this screen says to suspend for the main register; nothing paid.
    QStringList notices;
    QObject::connect(&pos, &vt::app::PosSession::notice, [&](const QString &n) { notices << n; });
    t.server.close();
    pos.shared()->settings.stripeReaders.clear();
    pos.shared()->settings.stripeReaders.push_back({"pax:127.0.0.1:1", "Gone", "pax"});
    REQUIRE(pos.startCheck(vt::core::CheckType::Quick));
    REQUIRE(pos.addItem(u"coffee"_s));
    REQUIRE(pos.startCounterCharge(u"credit"_s));
    REQUIRE(waitFor([&] { return pos.counterCharge().isEmpty(); }));
    CHECK(pos.payments().isEmpty());
    REQUIRE_FALSE(notices.isEmpty());
    CHECK(notices.last().contains(u"SUSPEND"_s));   // a retail (quick) sale
    CHECK(tablet.finishAtRegisterText().contains(u"Leave the check open"_s));   // hospitality: no SUSPEND there

    // A register given its own reader in Terminals keeps it.
    REQUIRE(pos.adminSave(u"terminals"_s, -1, {{u"name"_s, u"Tablet 3"_s}, {u"cardReader"_s, u"simulated"_s}}));
    CHECK(tablet.terminalCardReader() == u"simulated"_s);
    CHECK(pos.terminalCardReader() == u"counter:pax:127.0.0.1:1"_s);
}
