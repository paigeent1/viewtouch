#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include "core/money.hh"

#include <cstdint>
#include <string>
#include <vector>

namespace vt::core {

// One business day, from opening until End of Day. Closed checks belong to
// the day they were closed in (like the legacy archives).
struct BusinessDay {
    std::int64_t id = 0;         // also its Z number: one more each End of Day, never reset by ViewTouch (owner 2026-12-31)
    std::int64_t openedAt = 0;   // epoch ms
    std::int64_t closedAt = 0;   // 0 while open

    bool open() const { return closedAt == 0; }
    bool operator==(const BusinessDay &) const = default;
};

// A Z number as it's printed: always 7 digits, 0004642 (owner 2026-12-31).
inline std::string zNumber(std::int64_t id)
{
    std::string s = std::to_string(id);
    return s.size() < 7 ? std::string(7 - s.size(), '0') + s : s;
}

// Cash in or out of a drawer that is not a sale.
struct CashMovement {
    // NoSale: the drawer opened with nothing sold (amount 0), kept for the
    // exceptions report.
    enum class Kind { Payout, PaidIn, TipPayout, NoSale };
    std::int64_t id = 0;
    Kind kind = Kind::Payout;
    Money amount;              // always positive; kind gives the direction
    std::string reason;
    std::string by;            // who did it
    std::string employeeId;    // TipPayout: whose tips
    std::int64_t at = 0;
    std::string category;      // Payout: what it was for (Produce, Ice, Repairs...)

    // Effect on the cash in the drawer.
    Money effect() const { return kind == Kind::PaidIn ? amount : kind == Kind::NoSale ? Money() : -amount; }
    bool operator==(const CashMovement &) const = default;
};

std::string toString(CashMovement::Kind k);
CashMovement::Kind cashMovementKindFromString(const std::string &s);

// A cash drawer from opening (with a starting bank) until it is counted.
// Each terminal has its own drawer, named after the terminal.
struct DrawerSession {
    std::int64_t id = 0;
    std::string name = "Drawer 1";
    std::string terminal;      // drawer mode: the terminal it belongs to
    std::string employeeId;    // server bank mode: whose bank it is
    std::int64_t openedAt = 0;
    std::string openedBy;
    Money startingCash;        // the till: cash in the drawer when it opened
    Money changeFund;          // the change fund kept under the drawer (counted on its own)
    Money changeCounted;       // the change fund when the drawer was counted
    std::int64_t closedAt = 0;
    std::string closedBy;
    Money expected;   // starting cash + net cash sales + movements, fixed when counted
    Money counted;
    // The bills and coins it was counted in, {value in cents, how many},
    // largest first; empty when the total was typed. Blind: counted without
    // seeing what was expected.
    std::vector<std::pair<std::int64_t, int>> countedPieces;
    // Open the store (owner 2026-11-29: "part of the audit ... to know what needs to be sent to
    // stores"): the till and the change fund counted bill by bill when the drawer opened, and the
    // change fund's bills and coins when the drawer was counted. Same {cents, how many} form.
    std::vector<std::pair<std::int64_t, int>> tillPieces;
    std::vector<std::pair<std::int64_t, int>> changePieces;
    std::vector<std::pair<std::int64_t, int>> changeCountedPieces;
    // Other (owner 2026-11-29): a check (or the like) in the till, not rung as its own payment, counted
    // with the till: when it opened, and when it was counted. Part of startingCash / counted.
    Money tillOther;
    Money countedOther;
    // The deposit (owner 2026-12-02): at close the cash beyond the till is taken out as the bank deposit and
    // the till left for tomorrow is counted; the deposit's amount is typed. Part of counted.
    Money countedDeposit;
    // The stand-alone card terminal's total for the day so far (its batch, owner 2026-11-29), typed when
    // the drawer was counted (askCardTerminalTotal); the cards (with tips, less card refunds) rung in
    // ViewTouch today; and the cards' over/short at the day's previous count, so this count's own share
    // nets with the cash's (a card rung as cash, or cash as card, shows on both and cancels).
    bool cardTerminalEntered = false;
    Money cardTerminal;
    Money cardsRung;
    Money cardDiffBefore;
    Money cardDiffShift() const { return cardTerminal - cardsRung - cardDiffBefore; }
    bool blind = false;
    // The opening count against the last count here (owner 2026-12-24: accept last night's count in the morning):
    // "accepted" (filled in from it, nothing changed), "changed" (filled in, a line fixed), "counted" (counted
    // new); empty: there was no last count. Who left it, and how much.
    std::string openHow;
    std::string leftBy;
    Money leftTill;
    Money leftChange;
    std::vector<CashMovement> movements;
    std::int64_t nextMovementId = 1;

    Money movementsTotal() const
    {
        Money m;
        for (const CashMovement &c : movements)
            m += c.effect();
        return m;
    }

    bool open() const { return closedAt == 0; }
    Money overShort() const { return counted - expected; }
    bool operator==(const DrawerSession &) const = default;
};

// Something that went wrong, kept for the managers (Manager -> Store Check):
// a printer, a save to the database, a backup, the standby, ViewTouch closing
// without being told to. `kind` says which; `subject` is what (a printer's
// name), `detail` the rest (its problem, an error).
struct Problem {
    std::int64_t id = 0;
    std::int64_t at = 0;
    std::string kind;     // printer | drawer | database | backup | backupCopy | standby | crash
    std::string subject;
    std::string detail;
    bool operator==(const Problem &) const = default;
};

// A change made on the manager screens, the Menu Builder or the page
// editor: who changed what, from what to what (the Changes report).
struct Change {
    std::int64_t id = 0;
    std::int64_t at = 0;
    std::int64_t day = 0;      // the business day
    std::string who;
    std::string area;          // "Store Settings", "Menu", "Employees", "Pages"...
    std::string item;          // which one: "Cheeseburger", "Sam"; empty for the store's settings
    std::string field;         // "Price"; empty: added / removed (in `after` / `before`)
    std::string before;
    std::string after;
    bool operator==(const Change &) const = default;
};

} // namespace vt::core
