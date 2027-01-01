#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include "core/check.hh"
#include "core/money.hh"

#include <cstdint>
#include <string>
#include <vector>

namespace vt::core {

// One change to a balance: + loaded / charged, - spent / paid.
struct LedgerEntry {
    std::int64_t at = 0;
    Money amount;
    std::string what;          // "Sold on check #12", "Paid check #15", "Payment (cash)"...
    std::int64_t checkId = 0;
    // sale (card sold / reloaded) | spend | refund (back to the card) | reopen |
    // charge | uncharge (charge removed) | payment
    std::string kind;
    bool operator==(const LedgerEntry &) const = default;
};

// A regular: found by phone or name when they call or come in. Their
// details fill a takeout / delivery check, and closed checks add up their
// visits. A house account lets them charge to the store and pay later.
struct CustomerRecord {
    std::string id;
    std::string name;
    std::string phone;
    std::string email;
    std::string address;
    std::string note;          // "allergic to nuts", "gate code 1234"...
    std::int64_t createdAt = 0;

    int visits = 0;            // closed checks
    // What they had last time (for "Same as Last Time"), and when.
    std::vector<OrderLine> lastOrder;
    std::int64_t lastOrderAt = 0;
    std::int64_t privacyAcceptedAt = 0;   // accepted the privacy notice on the customer display (latest)
    std::int64_t offersAt = 0;            // said yes to offers (a contest entry on the guest screen; latest); 0: never asked, or no
    Money spent;               // their totals, before tips
    std::int64_t lastVisit = 0;

    int points = 0;            // loyalty points to spend
    int lifetimePoints = 0;

    // Prices for this customer at this store (owner 2026-11-26; kept as plain fields a corporate customer list
    // could sync): "<source> price" (the retail lines at the price source's base price, no zone markup), and a
    // preferential percent off items in categories marked Preferential pricing (never No discounts items).
    // Applied by themselves while the customer is on the check (PosService::applyCustomerPricing).
    bool sourcePrice = false;
    double preferentialPercent = 0;
    // One of the staff (owner 2026-12-21): their purchases are Employee sales on the End of Day cover sheet,
    // with the receipt among the exception tickets. A manager turns it off when they leave. Synced to every store.
    bool employee = false;

    // Tax exempt (owner 2026-11-30): "resale", "nonprofit" or "outOfState" ("" not), the certificate or permit
    // number and when it runs out ("YYYY-MM-DD"; "" never). Their sales are tax exempt while it's good, except
    // cigarettes (the sales tax on them is prepaid when they come in).
    std::string taxExempt;
    std::string taxExemptCert;
    std::string taxExemptExpires;

    bool houseAccount = false;
    Money accountLimit;        // 0 = no limit
    Money accountBalance;      // what they owe
    std::vector<LedgerEntry> account;   // charges and payments, oldest first

    void post(std::int64_t at, Money amount, std::string what, std::int64_t checkId, std::string kind)
    {
        accountBalance += amount;
        account.push_back({at, amount, std::move(what), checkId, std::move(kind)});
    }

    // Phone digits only, for matching "555-0101" with "(555) 0101".
    static std::string digits(const std::string &phone)
    {
        std::string out;
        for (char ch : phone) {
            if (ch >= '0' && ch <= '9')
                out += ch;
        }
        return out;
    }
    // Room left on the account (a large number when there is no limit).
    Money accountRoom() const
    {
        return accountLimit.cents() <= 0 ? Money::fromCents(INT64_MAX / 4) : accountLimit - accountBalance;
    }

    bool operator==(const CustomerRecord &) const = default;
};

// A gift card: sold or reloaded on a check (live once that check is paid),
// spent as a payment. Every change is kept.
struct GiftCard {
    using Entry = LedgerEntry;

    std::string number;
    Money balance;
    std::int64_t issuedAt = 0;
    std::vector<Entry> history;
    std::string pin;
    std::string purchasedBy;
    std::string issuedTo;
    std::string typeCode;    // oldest first
    std::string issuedLocation;   // the store (location code) that first sold it
    bool closed = false;          // replaced or its balance moved: can't be spent or reloaded
    std::string replacedBy;       // the card its balance went to
    std::string customerId;       // a subscription card's customer (the one on the check that sold it)

    void post(std::int64_t at, Money amount, std::string what, std::int64_t checkId, std::string kind)
    {
        balance += amount;
        history.push_back({at, amount, std::move(what), checkId, std::move(kind)});
    }
    // Sold at some time. A blank card from the store's stock is on file (number, PIN) but never was.
    bool activated() const { return issuedAt > 0 || !history.empty() || balance.cents() != 0 || !issuedTo.empty() || closed; }

    bool operator==(const GiftCard &) const = default;
};

} // namespace vt::core
