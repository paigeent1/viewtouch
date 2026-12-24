#include <catch2/catch_test_macros.hpp>

#include "app/pos_json.hh"
#include "pos_fixture.hh"
#include "qt_catch.hh"
#include "storage/async_writer.hh"
#include "storage/pos_store.hh"

#include <QTemporaryDir>

using namespace Qt::StringLiterals;
using namespace vt;
using core::ContestEntry;
using vt::app::PosService;

// Contests on the guest screen (app/pos_contest.cpp): what brings one up, entering, the winner.

namespace {

void openDrawer(PosService &pos)
{
    REQUIRE(pos.loginWithPin(u"1234"_s));
    pos.entryKey(u"10000"_s);
    REQUIRE(pos.openDrawerSession());
}

// The jar: burgers bring it up, salads never do; on.
QString jar(PosService &pos, const QVariantMap &more = {})
{
    QVariantMap r = pos.adminNewRecord(u"contests"_s);
    r.insert({{u"name"_s, u"Bands in the jar"_s}, {u"active"_s, true}, {u"question"_s, u"How many?"_s}, {u"answer"_s, u"412"_s},
              {u"families"_s, u"Burgers"_s}, {u"never"_s, u"salads"_s}});
    r.insert(more);
    REQUIRE(pos.adminSave(u"contests"_s, -1, r));
    return QString::fromStdString(pos.shared()->settings.contests.back().id);
}

QVariantMap asked(const PosService &pos) { return pos.customerPrompt()[u"contest"_s].toMap(); }
QVariantMap guest(const char16_t *name, const char16_t *phone, const char16_t *guess, bool offers = false)
{
    return {{u"name"_s, QString::fromUtf16(name)}, {u"phone"_s, QString::fromUtf16(phone)}, {u"guess"_s, QString::fromUtf16(guess)},
            {u"offers"_s, offers}};
}

} // namespace

TEST_CASE("Contest: the closest guess, the earliest of a tie, without going over", "[contest]")
{
    std::vector<ContestEntry> in(4);
    const char *guesses[] = {"400", "415", "409", "x"};
    for (int i = 0; i < 4; ++i) {
        in[i].id = i + 1;
        in[i].at = 100 - i;
        in[i].guess = guesses[i];
    }
    CHECK(core::contestClosest(in, 412, false) == 2);   // 409 and 415 are both 3 off: 409 came first
    in[1].at = 1;
    CHECK(core::contestClosest(in, 412, false) == 1);
    CHECK(core::contestClosest(in, 412, true) == 2);
    CHECK(core::contestClosest(in, 10, true) == -1);
    CHECK_FALSE(core::contestNumber("1e5"));
    CHECK_FALSE(core::contestNumber("."));
    CHECK(core::contestNumber("12.5") == 12.5);
}

TEST_CASE("Contest: a category brings it up, one left out doesn't, and the guest enters", "[contest]")
{
    PosService pos(test::seedPosData(), nullptr);
    openDrawer(pos);
    CHECK(asked(pos).isEmpty());
    const QString id = jar(pos);

    // Only a salad: not asked. A burger with it: asked, and the answer isn't sent.
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(u"cobb"_s);
    CHECK(asked(pos).isEmpty());
    pos.addItem(u"cheeseburger"_s);
    REQUIRE(asked(pos)[u"id"_s] == id);
    CHECK_FALSE(asked(pos).contains(u"answer"_s));
    const qint64 check = asked(pos)[u"checkId"_s].toLongLong();
    REQUIRE(check > 0);

    // What's missing is said on the guest screen.
    CHECK_FALSE(pos.contestEnter(id, check, guest(u"", u"2035550101", u"400")));
    CHECK_FALSE(pos.contestEnter(id, check, guest(u"Mary", u"555", u"400")));
    CHECK_FALSE(pos.contestEnter(id, check, guest(u"Mary", u"2035550101", u"lots")));
    CHECK_FALSE(pos.customerPrompt()[u"contestResult"_s].toMap()[u"ok"_s].toBool());
    CHECK_FALSE(pos.contestEnter(id, check + 999, guest(u"Mary", u"2035550101", u"400")));
    REQUIRE(pos.contestEnter(id, check, guest(u"Mary Ann", u"2035550101", u"400", true)));
    CHECK(pos.customerPrompt()[u"contestResult"_s].toMap()[u"ok"_s].toBool());
    CHECK(asked(pos).isEmpty());   // entered with this sale
    REQUIRE(pos.shared()->contestEntries.size() == 1);
    CHECK(app::contestEntryFromJson(app::toJson(pos.shared()->contestEntries[0])) == pos.shared()->contestEntries[0]);
    const core::CustomerRecord &c = pos.shared()->customers.back();
    CHECK(c.name == "Mary Ann");
    CHECK(c.offersAt > 0);
    CHECK(app::customerFromJson(app::toJson(c)) == c);
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());

    // The next sale: the same phone, written another way, is in already; another guest isn't, and says no to offers.
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(u"cheeseburger"_s);
    const qint64 second = asked(pos)[u"checkId"_s].toLongLong();
    CHECK_FALSE(pos.contestLookup(id, second, u"2035550101"_s, {}));   // in already: said at the phone
    CHECK_FALSE(pos.contestEnter(id, second, guest(u"Mary", u"1 (203) 555-0101", u"412")));
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());
    CHECK(asked(pos)[u"checkId"_s].toLongLong() == second);   // just paid: still asked
    REQUIRE(pos.contestEnter(id, second, guest(u"Bob", u"2035550102", u"410")));
    CHECK(pos.shared()->customers.size() == 2);
    CHECK(pos.shared()->customers.back().offersAt == 0);

    // A customer on file: greeted by first name, the name not asked, no second customer made.
    REQUIRE(pos.saveCustomer({{u"name"_s, u"Dana Scully"_s}, {u"phone"_s, u"(203) 555-0199"_s}}));
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(u"cheeseburger"_s);
    const qint64 third = asked(pos)[u"checkId"_s].toLongLong();
    REQUIRE(pos.contestLookup(id, third, u"2035550188"_s, {}));
    CHECK(pos.customerPrompt()[u"contestResult"_s].toMap()[u"first"_s].toString().isEmpty());
    CHECK_FALSE(pos.contestEnter(id, third, guest(u"", u"2035550188", u"90")));   // not on file: the name is needed
    REQUIRE(pos.contestLookup(id, third, u"1-203-555-0199"_s, {}));
    CHECK(pos.customerPrompt()[u"contestResult"_s].toMap()[u"first"_s] == u"Dana"_s);
    REQUIRE(pos.contestEnter(id, third, guest(u"", u"12035550199", u"90")));
    CHECK(pos.shared()->contestEntries.back().name == "Dana Scully");
    CHECK(pos.shared()->customers.size() == 3);
    REQUIRE(pos.tender(u"cash"_s));
    REQUIRE(pos.closeCheck());

    // With no sale: only when the cashier offers it.
    CHECK_FALSE(pos.contestEnter(id, 0, guest(u"Sue", u"2035550103", u"500")));
    REQUIRE(pos.contestOffer());
    CHECK(asked(pos)[u"checkId"_s].toLongLong() == 0);
    REQUIRE(pos.contestEnter(id, 0, guest(u"Sue", u"2035550103", u"500")));
    CHECK(asked(pos).isEmpty());

    // The winner: the closest; then it's over.
    const QVariantMap shown = pos.adminRecords(u"contests"_s).first().toMap();
    CHECK(shown[u"entries"_s].toString().startsWith(u"Bob"_s));
    REQUIRE(pos.contestPickWinner(id));
    CHECK(QString::fromStdString(pos.shared()->settings.contests[0].winner).startsWith(u"Bob"_s));
    CHECK_FALSE(pos.contestPickWinner(id));
    CHECK_FALSE(pos.contestOffer());
    const auto back = app::settingsFromJson(app::toJson(pos.shared()->settings));
    CHECK(back.contests == pos.shared()->settings.contests);

    // Removed: its entries go, the customers stay.
    REQUIRE(pos.adminDelete(u"contests"_s, 0));
    CHECK(pos.shared()->contestEntries.empty());
    CHECK(pos.shared()->customers.size() == 4);
}

TEST_CASE("Contest: off to start, brands, the least spent, its days, and names typed wrong", "[contest]")
{
    app::PosData d = test::seedPosData();
    for (core::MenuItem &m : d.menu) {
        if (m.id == "cobb") {
            m.family = "Cigarettes";
            m.manufacturer = "Acme";
        }
        if (m.id == "caesar") {
            m.manufacturer = "Acme";
            m.scanCategory = "cig";
        }
        if (m.id == "greek")
            m.manufacturer = "Acme";
    }
    PosService pos(d, nullptr);
    openDrawer(pos);
    const QVariantMap fresh = pos.adminNewRecord(u"contests"_s);
    CHECK_FALSE(fresh[u"active"_s].toBool());
    CHECK(fresh[u"never"_s] == u"Cigarettes"_s);   // never cigarettes, filled in

    QVariantMap wrong = fresh;
    wrong.insert({{u"name"_s, u"X"_s}, {u"families"_s, u"No such thing"_s}});
    CHECK_FALSE(pos.adminSave(u"contests"_s, -1, wrong));
    wrong.insert({{u"families"_s, QString()}, {u"brands"_s, u"Nobody"_s}});
    CHECK_FALSE(pos.adminSave(u"contests"_s, -1, wrong));

    jar(pos, {{u"families"_s, QString()}, {u"brands"_s, u"acme"_s}, {u"never"_s, u"Cigarettes"_s}, {u"minimum"_s, 15.0}});
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(u"cobb"_s);      // the brand, but a category left out
    pos.addItem(u"caesar"_s);    // the brand, but a cigarette in the scan data
    CHECK(asked(pos).isEmpty());
    pos.addItem(u"greek"_s);     // $10.25: not enough yet
    CHECK(asked(pos).isEmpty());
    pos.addItem(u"greek"_s);
    CHECK_FALSE(asked(pos).isEmpty());

    QVariantMap r = pos.adminRecords(u"contests"_s).first().toMap();
    r[u"fromDay"_s] = QDate::currentDate().addDays(2).toString(Qt::ISODate);
    REQUIRE(pos.adminSave(u"contests"_s, 0, r));
    CHECK(asked(pos).isEmpty());
    r[u"fromDay"_s] = QString();
    r[u"untilDay"_s] = QDate::currentDate().addDays(-2).toString(Qt::ISODate);
    REQUIRE(pos.adminSave(u"contests"_s, 0, r));
    CHECK(asked(pos).isEmpty());
    r[u"untilDay"_s] = QString();
    r[u"active"_s] = false;
    REQUIRE(pos.adminSave(u"contests"_s, 0, r));
    CHECK(asked(pos).isEmpty());
}

TEST_CASE("Contest: more than one entry a person, when the store says so", "[contest]")
{
    PosService pos(test::seedPosData(), nullptr);
    openDrawer(pos);
    const QString id = jar(pos, {{u"perPerson"_s, 2}});
    CHECK(pos.shared()->settings.contests[0].perPerson == 2);
    const auto offered = [&](const char16_t *guess) {
        REQUIRE(pos.contestOffer());
        return pos.contestEnter(id, 0, guest(u"Mary", u"2035550101", guess));
    };
    REQUIRE(pos.contestOffer());
    CHECK(asked(pos)[u"rules"_s].toString().endsWith(u"2 entries per person."_s));
    CHECK(offered(u"1"));
    CHECK(offered(u"2"));
    CHECK_FALSE(offered(u"3"));
    CHECK(pos.shared()->contestEntries.size() == 2);
    CHECK(pos.shared()->customers.size() == 1);
    // No limit.
    QVariantMap r = pos.adminRecords(u"contests"_s).first().toMap();
    r[u"perPerson"_s] = 0;
    REQUIRE(pos.adminSave(u"contests"_s, 0, r));
    CHECK(offered(u"3"));
    CHECK(offered(u"4"));
    CHECK_FALSE(asked(pos)[u"rules"_s].toString().contains(u"per person"_s));
    // Still one with each sale.
    REQUIRE(pos.startCheck(core::CheckType::Takeout));
    pos.addItem(u"cheeseburger"_s);
    const qint64 check = asked(pos)[u"checkId"_s].toLongLong();
    REQUIRE(pos.contestEnter(id, check, guest(u"Mary", u"2035550101", u"5")));
    CHECK_FALSE(pos.contestEnter(id, check, guest(u"Mary", u"2035550101", u"6")));
}

TEST_CASE("Contest: entries are saved and come back", "[contest][store]")
{
    QTemporaryDir dir;
    const QString path = dir.filePath(u"vt.db"_s);
    const auto seed = test::seedPosData();
    {
        storage::PosStore store(path);
        REQUIRE(store.open());
        REQUIRE(store.seed(seed.settings, seed.menu, seed.employees));
    }
    {
        storage::PosStore store(path);
        REQUIRE(store.open());
        storage::AsyncWriter writer(path);
        storage::SqlPosSink sink(writer);
        PosService pos(*store.load(), &sink);
        openDrawer(pos);
        const QString id = jar(pos, {{u"kind"_s, u"drawing"_s}, {u"contact"_s, u"email"_s}});
        REQUIRE(pos.contestOffer());
        REQUIRE(pos.contestEnter(id, 0, {{u"name"_s, u"Dana"_s}, {u"email"_s, u"dana@example.com"_s}}));
    }
    storage::PosStore store(path);
    REQUIRE(store.open());
    const auto data = store.load();
    REQUIRE(data);
    REQUIRE(data->settings.contests.size() == 1);
    REQUIRE(data->contestEntries.size() == 1);
    CHECK(data->contestEntries[0].email == "dana@example.com");
    CHECK(data->contestEntries[0].contestId == data->settings.contests[0].id);
    CHECK(data->lastContestEntryId == data->contestEntries[0].id);
}
