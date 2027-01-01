#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include "core/menu.hh"
#include "core/money.hh"
#include "core/tax.hh"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vt::core {

struct Modifier {
    std::string itemId;
    std::string name;
    Money unitPrice;
    Qualifier qualifier = Qualifier::None;
    std::string group;   // the ModifierGroup it was chosen from, if any
    std::string kitchenName;   // what the kitchen sees instead of the name
    bool kitchenHide = false;  // not shown in the kitchen at all
    // A part made at another station (a combo's fries at the fryer): that
    // station's screen shows it, and bumps it, on its own.
    std::string station;
    bool made = false;
    std::int64_t madeAt = 0;
    // Its cost when it was chosen (the linked item's), frozen like OrderLine::unitCost.
    Money unitCost;
    bool costKnown = false;

    Money price() const { return qualifiedPrice(unitPrice, qualifier); }
    std::string displayName() const { return qualifierPrefix(qualifier) + name; }
    std::string kitchenText() const { return qualifierPrefix(qualifier) + (kitchenName.empty() ? name : kitchenName); }
    bool operator==(const Modifier &) const = default;
};

// One line on a check: an item (with its modifiers) or a free-text comment.
struct OrderLine {
    std::int64_t id = 0;
    std::string itemId;          // empty for comments
    std::string name;
    Money unitPrice;
    int quantity = 1;
    TaxClass taxClass = TaxClass::Food;
    Qualifier qualifier = Qualifier::None;
    std::vector<Modifier> modifiers;
    std::string printer;
    std::string station;         // the station that makes it (empty: its printer's screen)
    bool sent = false;           // sent to the kitchen; can no longer just be deleted
    bool voided = false;         // voided after sending (kept for the record)
    // Error correct on the retail screen (VOID PREV ITEM): taken off before paying, kept on the check
    // as voided so the cashier sees it; never on the guest's receipt. Counts as sent (never to the kitchen).
    bool corrected = false;
    // Rung on the Retail screen (counter or bar): the customer already has it, so it never goes to a
    // printer or a station screen (a runner isn't sent for it), even after a merge into a table check.
    bool handed = false;
    std::string upc;             // the code it was rung in with (the scanned one, else the item's primary); receipts print it
    std::int64_t sentAt = 0;
    bool made = false;           // bumped on the kitchen display (legacy ORDER_MADE)
    std::int64_t madeAt = 0;
    int seat = 0;                // 0: not for a seat in particular
    int course = 1;              // later courses wait until they are fired
    // How the kitchen sees it (copied from the menu item when ordered).
    std::string kitchenName;     // instead of the name ("BCN BGR")
    std::string kitchenColor;    // highlight on the kitchen screen: red, orange...
    std::vector<std::string> allergens;   // its item's, when ordered
    bool kitchenHide = false;    // nothing for the kitchen (water, merchandise)
    bool noDiscount = false;      // from the menu item: discounts leave it out
    bool noStaffDiscount = false; // ...and staff meals
    // Sold by weight: the weight in thousandths of weightUnit (1250 = 1.25 lb);
    // unitPrice is per unit. 0 = not by weight.
    std::int64_t weight = 0;
    bool carton = false;   // a cigarette carton when rung (CTN / CARTON in its name): the receipt's Cartons count
    // Sold tax exempt (owner 2026-11-30: a resale, nonprofit or out-of-state customer on the check): the line's
    // class while it is (taxClass is None meanwhile); none: not exempt. PosService::applyTaxExempt.
    std::optional<TaxClass> exemptFrom;
    std::string weightUnit;
    bool served = false;         // the expediter sent it out (after it was made)
    std::int64_t servedAt = 0;
    // Shared between checks (a bottle of wine for three): piece `share` of
    // `shareOf`, each an even part of the whole; the first pieces take any
    // leftover cents. shareGroup ties the pieces together (to put them back).
    int share = 0;
    int shareOf = 0;
    std::int64_t shareGroup = 0;
    // Cost at the time of sale (the item's cost when it was rung: Menu Builder cost, else its recipe at
    // that day's ingredient costs), one unit (by weight: per weightUnit), the item only (modifiers keep
    // their own). Never changed afterwards (repricing, reopen, transfer, merge keep it). costKnown false:
    // a line rung before costs were kept, or an item with no cost; reports say so.
    Money unitCost;
    bool costKnown = false;
    // Its item's department when it was rung (the category's id and its name then), frozen like the cost: moving the
    // item or renaming the department later leaves the sale as it was (owner 2026-12-31, before he realigns the price
    // book). Kept only: no report uses it yet. Old lines, comments, gift cards and fees: empty.
    std::string deptId;
    std::string deptName;
    // Who rang it in, on that terminal, and when (epoch ms). Kept through transfer, move, merge, split,
    // reopen and void (spiffs: the humidor attendant who sold it on a server's check gets the credit).
    // Self-order kiosk: no id, name "Kiosk". Old lines: empty (reports use the check's server). Not printed.
    std::string addedById;
    std::string addedByName;
    std::int64_t addedAt = 0;
    // Responsible service: US standard drinks in one (the item's pour oz x ABV when rung, frozen; 0: none),
    // and the seats it is shared across (a bottle, a bucket: evenly; empty: its own seat).
    double stdDrinks = 0;
    std::vector<int> drinkSeats;
    // An item return (ITEM RETURN, scan or look up): a negative quantity at the price the cashier
    // agreed (the price book's, or as changed), taxed in its item's class so the tax comes back too;
    // why it came back (Defective, Wrong item...). Never discounted; stock goes back up when it's sent.
    std::string returnReason;
    // The terminal it was rung on (the screen's terminal name, as in Manager > Terminals: "Bar 1"; the
    // self-order kiosk: its own screen's name). Kept like addedBy through transfer, move, merge, split,
    // reopen and void. Old lines: empty (unknown). Not printed on receipts.
    std::string addedOn;
    // A manufacturer buydown or promotion running when it was rung (core/buydown.hh): its definition, the
    // receipt text ("SONOMA SAVINGS!"), the amount off one (frozen then) and whether tax is on the price before
    // it. Shown as its own line under the item; the item keeps its regular price. Old lines: none.
    std::string buydownId;
    std::string buydownText;
    Money buydownEach;
    bool buydownTaxBefore = false;
    // A sampler kit (core/kit.hh): what was in it when it was rung ("2 x SAMPLE TORO 6X52"), kept as the
    // sale's record; printed under it on the receipt when the kit says so. Old lines and other items: none.
    std::vector<std::string> kitContents;
    bool kitPrint = false;

    bool isComment() const { return itemId.empty(); }
    bool isReturn() const { return quantity < 0 && !isComment(); }
    std::string printerOf() const { return printer.empty() ? std::string("kitchen") : printer; }
    std::string kitchenText() const
    {
        return qualifierPrefix(qualifier) + (kitchenName.empty() ? name : kitchenName) + weightText();
    }
    // Something the kitchen sees (not a gift card or a hidden item).
    // (The first piece of a shared item stands for it.)
    bool forKitchen() const { return !kitchenHide && !handed && !itemId.starts_with("giftcard:") && share <= 1; }
    bool isShare() const { return shareOf > 1; }
    void unshare() { share = shareOf = 0; shareGroup = 0; }
    // How many to count in item counts and stock: the first piece of a
    // shared item counts the whole, the others none.
    int counted() const { return share > 1 ? 0 : quantity; }
    // Selling or reloading gift card <number>: no kitchen, no tax.
    bool isGiftCard() const { return itemId.starts_with("giftcard:"); }
    // A charge, not food: the delivery fee ("fee:delivery").
    bool isFee() const { return itemId.starts_with("fee:"); }
    std::string giftCardNumber() const { return isGiftCard() ? itemId.substr(9) : std::string(); }
    std::string displayName() const
    {
        return (isReturn() ? std::string("RETURN  ") : std::string()) + qualifierPrefix(qualifier) + name + weightText() + shareText();
    }
    // " 1.25 lb" for an item sold by weight, else empty.
    std::string weightText() const;
    // " (1/3)" for a piece of a shared item, else empty.
    std::string shareText() const { return isShare() ? " (" + std::to_string(share) + "/" + std::to_string(shareOf) + ")" : std::string(); }
    // (item + modifiers) x quantity; zero once voided. By weight: the
    // price per unit times the weight, rounded to the cent. A piece of a
    // shared item: its part of that.
    Money total() const;
    // The whole item, before it was shared.
    Money wholeTotal() const;
    // The buydown on it: buydownEach x quantity (a return: negative, so less comes back); zero once voided.
    // A piece of a shared item: its part.
    Money buydownTotal() const;
    bool hasBuydown() const { return !buydownId.empty() && buydownEach.cents() != 0; }
    // Cost at the time of sale for what this line counts (counted() x weight, modifiers included,
    // "No" on the item leaves its own cost out); nullopt when neither it nor a modifier had a cost.
    std::optional<Money> costAtSale() const;
    bool operator==(const OrderLine &) const = default;
};

// GiftCard: from a gift card's balance; HouseAccount: charged to a
// customer's account (both name which one in Payment::reference). Coupon (owner 2026-12-03, the BH
// coupon): a store coupon taken like a payment: what the customer pays is less, sales and tax stay
// full (ILSA rang it as a negative item outside sales); not cash in the drawer, not on the card batch.
enum class TenderKind { Cash, Card, Discount, GiftCard, HouseAccount, Coupon };

// A way to pay or reduce a check, configured in settings.
struct Tender {
    std::string id;
    std::string name;
    TenderKind kind = TenderKind::Cash;
    std::int64_t percentBp = 0;   // Discount: share of the items total (10000 = comp)
    bool staffMeal = false;       // Discount: a staff meal (records who ate; items marked "no staff discount" pay full)

    bool operator==(const Tender &) const = default;
};

// The bar's "<store> price" (owner 2026-11-26): a retail line back to the price its price source sells it for
// (the price zone's markup taken off). Allowed on items marked No discounts too (cigarettes at the state
// minimum: the source's price is the minimum or above), never more than the line.
inline constexpr const char *kStorePriceTender = "store-price";

struct Payment {
    std::int64_t id = 0;
    std::string tenderId;
    std::string tenderName;
    TenderKind kind = TenderKind::Cash;
    Money amount;                 // Cash/Card: what it pays toward the check; Discount: a fixed amount off
    std::int64_t percentBp = 0;   // Discount, applied to the current items total (or to lineId's line)
    std::int64_t lineId = 0;      // Discount: only this line (an item discount); 0: the whole check
    // Discount on a line: tax stays on the price before it (a system discount marked Tax Before Discount,
    // core/system_discount.hh). Off: the line is taxed on its price less the discount.
    bool taxBefore = false;
    Money tip;                    // Card: tip on top of the amount (owed to the server)
    std::string reference;        // GiftCard: the card number; HouseAccount: the customer id; staff meal: who ate;
                                  // a card through a reader: the processor's payment id (Stripe's pi_...)
    bool staffMeal = false;
    // A card taken on a reader: whose ("stripe", "simulated"), and which card.
    std::string processor;
    std::string cardBrand;        // "visa", "mastercard"...
    std::string last4;
    // Taken while the internet was down (on a Stripe reader): "waiting" to
    // reach Stripe (reference: "offline:<id>"), "declined" by the bank once
    // it did, "seen" when a manager has dealt with that. Empty: online.
    std::string offline;
    // Who took it (the employee logged in on that terminal when it was added: a tender, a discount, a
    // gift card, a card on a reader) and when (epoch ms). Kept through reopen and transfer. Old payments:
    // empty / 0 (unknown). The self-order kiosk: no id, name "Kiosk".
    std::string takenById;
    std::string takenByName;
    std::int64_t at = 0;
    // The terminal it was taken on (its screen's terminal name). Old payments: empty (unknown).
    std::string takenOn;

    bool operator==(const Payment &) const = default;
};

// Money given back on a paid check (after it closed): through Stripe for a
// card from a reader, out of the drawer for cash, or recorded only (a card
// refunded on another terminal).
struct Refund {
    std::int64_t id = 0;
    std::int64_t at = 0;
    std::int64_t paymentId = 0;   // which payment it gives back
    Money amount;
    std::string reason;
    std::string by;               // the manager who did it
    std::string reference;        // Stripe's refund id (re_...)
    std::string tenderName;
    std::string method;           // "stripe", "cash" (out of a drawer), "recorded" (given back elsewhere)
    std::int64_t day = 0;         // the business day it happened on (its reports)
    std::int64_t checkId = 0;     // the check it was on, and its name then
    std::string checkLabel;
    std::string givenOn;          // the terminal it was given back on (old refunds: empty)

    // What it takes off the day's sales (owner 2027-01-01), kept when it's made: sales + tax + gratuity = amount.
    // A refund from before that (split false) only moves money, as the reports of its day said.
    struct Part {
        std::string itemId;
        Money amount;             // of the sales, this line's share
        bool giftCard = false;
        bool noCost = false;      // the line had no cost at the time of sale (Gross Profit leaves those out)
        bool operator==(const Part &) const = default;
    };
    bool split = false;
    Money sales, gratuity;
    std::map<TaxClass, Money> taxes;
    std::vector<Part> parts;      // add up to sales
    Money exempt;                 // of the sales, on tax exempt lines; and the kind (resale, nonprofit...)
    std::string exemptKind;
    std::string soldBy, soldOn;   // the check's server, and the terminal it was paid out on
    std::string tenderId;

    bool operator==(const Refund &) const = default;
};

// Tab: a bar tab, opened under the guest's name and kept open all night.
enum class CheckType { DineIn, Takeout, Quick, Delivery, Tab };

// Who a takeout / delivery order is for.
struct Customer {
    std::string name;
    std::string phone;
    std::string address;
    std::string note;

    bool empty() const { return name.empty() && phone.empty() && address.empty() && note.empty(); }
    bool operator==(const Customer &) const = default;
};
// Discarded: put away with nothing on it; Merged: moved into another check.
// Both are kept for the serial numbers and left out of sales.
enum class CheckStatus { Open, Closed, Discarded, Merged };

// Something done to a check, for its history and the audit report:
// transferred, moved, merged, reopened, voided, discounted...
struct CheckEvent {
    std::int64_t at = 0;
    std::string who;
    std::string what;
    std::string kind;   // void | errorCorrect | discount (an employee's) | promo (coupon, reward: the system's)
                        // | reopen | transfer | move | merge | unpay | undiscount
    Money amount;       // what it was worth: the item voided, the discount, the payment taken back
    std::string reason; // why (a void's or comp's reason, from the store's list)
    // A discount's payment: its amount kept to what that discount takes off now (a percent off the sale grows
    // with items rung after it; owner 2026-11-30: the exceptions report showed only the first item's 10%).
    std::int64_t paymentId = 0;
    std::string tender; // unpay: how the payment taken back was paid ("Credit"). Old events: empty (unknown)

    bool operator==(const CheckEvent &) const = default;
};

std::string toString(CheckType t);
CheckType checkTypeFromString(const std::string &s);
std::string toString(CheckStatus s);
CheckStatus checkStatusFromString(const std::string &s);
std::string toString(TenderKind k);
TenderKind tenderKindFromString(const std::string &s);

struct Totals {
    Money items;         // all non-voided lines
    Money discounts;     // positive amount taken off
    Money subtotal;      // items - discounts; prices including tax: that less the tax in it (pre-tax)
    Money tax;           // added on top, or (pricesIncludeTax) the tax inside the prices
    bool taxIncluded = false;   // worked out with TaxRates::pricesIncludeTax
    // Sales without tax (what reports count): items and discounts with the tax in them taken out.
    // itemsExTax - discountsExTax == subtotal always. Tax added on top: the same as items, discounts.
    Money itemsExTax;
    Money discountsExTax;
    std::map<TaxClass, Money> taxByClass;
    Money gratuity;      // service charge on the subtotal (owed to the server)
    Money total;         // subtotal + tax + gratuity
    Money paid;          // cash + card toward the total (tips not included)
    Money tips;          // card tips, on top of the total
    Money cashPaid;      // cash tendered
    Money staffMeals;    // the part of `discounts` that is staff meals
    // Manufacturer buydowns and promotions on the lines (OrderLine::buydownTotal): apart from `discounts`
    // (payments), never limited by "No discounts". subtotal = items - discounts - buydowns (prices including
    // tax: less the tax too); itemsExTax - discountsExTax - buydownsExTax == subtotal.
    Money buydowns;
    Money buydownsExTax;
    Money discountable;  // what discounts may come off: items not marked No discounts, no gift cards
    std::map<std::int64_t, Money> discountBy;   // each discount payment's id -> what it took off
    Money rounding;      // cash rounding (TaxRates::cashRoundingCents): -2 to +2 cents...
    Money balance;       // total + rounding - paid (negative = change owed)
    Money change;        // max(0, -balance), always given in cash
    Money cashNet() const { return cashPaid - change; }   // what stays in the drawer

    bool operator==(const Totals &) const = default;
};

// A bar tab's card, held when the tab opens: the bank sets the amount
// aside on it (an authorization), nothing is charged. When the tab closes
// it's charged for the tab and the tip, or let go if paid another way.
struct CardHold {
    std::string reference;   // the processor's payment (Stripe's pi_...); empty: none held
    std::string processor;   // "stripe", "simulated"
    std::string cardBrand;
    std::string last4;
    Money amount;            // set aside so far
    std::int64_t at = 0;

    bool empty() const { return reference.empty(); }
    bool operator==(const CardHold &) const = default;
};

struct Check {
    std::int64_t id = 0;              // serial number
    CheckType type = CheckType::DineIn;
    CheckStatus status = CheckStatus::Open;
    std::string label;                // table "T4", "Takeout 12", ...
    int guests = 1;
    std::string serverId;
    std::string serverName;
    std::int64_t openedAt = 0;        // epoch ms
    std::int64_t closedAt = 0;
    std::vector<OrderLine> lines;
    std::vector<Payment> payments;
    std::int64_t nextLineId = 1;
    std::int64_t nextPaymentId = 1;
    std::int64_t businessDay = 0;     // day the check was closed in
    std::int64_t drawerSession = 0;   // drawer that took its cash
    Customer customer;
    std::string customerId;           // a saved customer (their visits, house account)
    // Tax exempt for that customer ("resale", "nonprofit", "outOfState"; "" not) and their certificate number.
    std::string taxExempt;
    std::string taxExemptCert;
    // An emailed receipt asked for: Stripe sends it once every card payment on
    // the check has reached Stripe (a card taken offline, the internet down).
    std::string receiptEmail;
    bool receiptEmailSent = false;
    // A cash tip handed to whoever took the payment (a host, a cashier) for the
    // check's server: in the taker's cash (drawerSession), owed to the server.
    Money cashTip;
    std::int64_t gratuityBp = 0;      // e.g. 1800 = 18% of the subtotal
    // The tax rates it closed with: its totals are always worked out with
    // them, so a later change of rates leaves past checks (and the reports
    // over them) as they were. Reopening forgets them.
    std::optional<TaxRates> closedRates;
    bool autoGratuity = false;        // added for a large party (not by hand)
    std::vector<CheckEvent> events;   // oldest first
    int firedCourse = 1;              // courses up to this one go out on Send
    int pointsBalance = 0;            // what the customer had once it was paid (the receipt's; 0: not printed)
    int pointsEarned = 0;             // loyalty points it gave its customer (taken back on reopen)
    bool training = false;            // a practice check: not a sale, never to the kitchen
    // Cancelled before it was paid (Cancel Sale): Cancel #n for the day (status Discarded),
    // not a sale and nothing out of stock; an exception with its reason.
    int cancelNumber = 0;
    bool rush = false;                // the kitchen does it first
    bool vip = false;                 // the kitchen takes extra care
    std::vector<std::string> allergies;   // the guest's (allergen ids): the kitchen sees them
    std::vector<std::string> coupons;     // promotions whose code was entered on it (their ids)
    std::string subscriptionCard;         // a subscription (9...) card shown on it: subscription-only promotions apply
    // ID check for age-restricted items (tobacco, alcohol): the age shown (the buyer is at least this
    // old), how ("scan", "hand"), who checked and when, the ID's last 4 characters and the date of birth
    // (YYYY-MM-DD; printed only on a "with date of birth" reprint, never on the customer's copy).
    int ageVerified = 0;
    std::string ageHow;
    std::string ageBy;
    std::int64_t ageAt = 0;
    std::string ageId4;
    std::string ageDob;
    // An ID scanned while a seat was chosen: that seat's guest for responsible service (core/over_service.hh).
    // key: idGuestKey (never the ID or birth date); name: the ID's last 4.
    struct SeatGuest {
        std::string key;
        std::string name;
        bool operator==(const SeatGuest &) const = default;
    };
    std::map<int, SeatGuest> seatGuests;
    bool printDob = false;       // this printing only (a reprint with the date of birth): never saved
    bool ageIdExpired = false;   // the ID shown had expired: accepted (it still shows their photo and birth date), noted on the receipt
    std::map<std::string, std::string> giftCardFor;   // card number -> who a card sold on it is for (Purchased For)
    CardHold hold;                        // a tab's card, held
    bool kiosk = false;               // a guest ordered it on the self-order kiosk
    // An order for later: ready at this time (epoch ms; 0 = now). It goes to
    // the kitchen by itself shortly before (PosSettings::laterLeadMinutes).
    std::int64_t dueAt = 0;
    // Course pacing: the next held course fires by itself at this time (0: when someone fires it).
    std::int64_t fireAt = 0;
    // Money given back after it was paid (newest last).
    std::vector<Refund> refunds;
    Money refunded(std::int64_t paymentId) const
    {
        Money sum;
        for (const Refund &r : refunds)
            if (r.paymentId == paymentId)
                sum += r.amount;
        return sum;
    }
    // Phone orders: the time the guest was told at the first Send (0: none).
    std::int64_t promisedAt = 0;
    // Deliveries: who took it out, when, and when they were back.
    std::string driverId;
    std::string driverName;
    std::int64_t outAt = 0;
    std::int64_t deliveredAt = 0;
    // The terminal it was opened on and the one it was closed (paid, cancelled, put away, merged) on:
    // the screen's terminal name. Reopening clears closedOn until it closes again. Old checks: empty.
    std::string openedOn;
    std::string closedOn;

    void note(std::int64_t at, const std::string &who, const std::string &what, const std::string &kind = {},
              Money amount = {}, const std::string &reason = {})
    {
        events.push_back({at, who, what, kind, amount, reason});
    }

    OrderLine *line(std::int64_t lineId);
    const OrderLine *line(std::int64_t lineId) const;
    // Last line that can take modifiers (an unsent, non-comment item).
    OrderLine *lastItemLine();

    OrderLine &addItem(const MenuItem &item, Qualifier q = Qualifier::None);
    // Attach a modifier to a line; false if the line is missing, sent, or a comment.
    bool addModifier(std::int64_t lineId, const MenuItem &modifier, Qualifier q = Qualifier::None);
    OrderLine &addComment(const std::string &text);
    // Unsent lines are removed; sent lines must be voided instead.
    bool removeLine(std::int64_t lineId);
    bool voidLine(std::int64_t lineId);
    // A line waiting for its course to be fired.
    bool held(const OrderLine &l) const { return !l.sent && !l.voided && l.course > firedCourse; }
    // Unsent lines that would go out now: those of fired courses, or all.
    std::vector<OrderLine> sendable(bool everything = false) const;
    // Marks those lines sent (one ticket: a sentAt later than any earlier
    // send on this check); returns how many. `everything` fires all courses.
    int sendAll(std::int64_t now, bool everything = false);
    int unsentCount() const;
    int heldCount() const;
    // Fire the next course that has lines waiting: returns it (0: none).
    int fireNextCourse();

    // Split checks: remove a line (with its modifiers) / add one under a new id.
    std::optional<OrderLine> takeLine(std::int64_t lineId);
    OrderLine &adoptLine(OrderLine line);
    // Take one of a line's quantity off as a line of its own (the whole line
    // when there's only one).
    std::optional<OrderLine> takeOne(std::int64_t lineId);
    // Cut a line (quantity 1, not already shared) into `parts` even pieces,
    // all on this check; returns their ids, or empty when it can't be.
    // `group` ties them together, `first` is the piece that keeps line's place.
    std::vector<std::int64_t> shareLine(std::int64_t lineId, int parts, std::int64_t group);

    // Merge: everything on `other` (items, payments, guests, customer)
    // comes onto this check; `other` is left empty.
    void absorb(Check &other);

    Payment &addPayment(const Tender &tender, Money amount);
    bool removePayment(std::int64_t paymentId);

    Totals totals(const TaxRates &rates) const;
    // How many items (owner 2026-11-30: on the receipt and the register): each line's quantity, a weighed
    // line one; not voided lines, comments or fees. A return counts less.
    int cartonCount() const
    {
        int n = 0;
        for (const OrderLine &l : lines)
            if (!l.voided && l.carton)
                n += l.quantity;
        return n;
    }
    int itemCount() const
    {
        int n = 0;
        for (const OrderLine &l : lines)
            if (!l.voided && !l.isComment() && !l.isFee())
                n += l.weight > 0 ? (l.quantity < 0 ? -1 : 1) : l.quantity;
        return n;
    }
    // A line's sales without tax (sales by item, category, GP): its total, less the tax in it when
    // prices include tax. A class's lines together come to exactly that class's part of
    // Totals::itemsExTax (each line takes the rounding of the running total up to it).
    Money lineSales(const OrderLine &line, const TaxRates &rates) const;
    // Fills in what `r` takes off sales, tax and gratuity: its share of this check's bill, counted on from what
    // `already` went back, so refunds that give back the whole bill take off exactly what it put on.
    void splitRefund(Refund &r, Money already, const TaxRates &rates) const;
    // The tax rates this check is worked out with: those it closed with, else `now`.
    const TaxRates &ratesFor(const TaxRates &now) const { return closedRates ? *closedRates : now; }
    // What a payment actually left with the store, tip included: cash less
    // the change given back (from the last cash payment first).
    Money kept(const Payment &p, const TaxRates &rates) const;
    // Change given back on this cash payment.
    Money changeFrom(const Payment &p, const TaxRates &rates) const;
    // The most a refund can give back on a payment: what it paid on the
    // bill (cash less change). Tips aren't refunded: they're the staff's.
    Money refundable(const Payment &p, const TaxRates &rates) const { return p.amount - changeFrom(p, rates); }

    bool operator==(const Check &) const = default;
};

} // namespace vt::core
