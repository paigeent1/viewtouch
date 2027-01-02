#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include "core/buydown.hh"
#include "core/system_discount.hh"
#include "core/check.hh"
#include "core/inventory.hh"
#include "core/over_service.hh"
#include "core/receipt_ref.hh"
#include "core/tax.hh"

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <map>
#include <string>
#include <vector>

namespace vt::core {

// A ticket printer. Menu items name the printer their kitchen tickets go to
// ("kitchen", "bar"); receipts go to "receipt".
struct PrinterConfig {
    std::string id;
    std::string name;
    std::string type = "none";   // network | file | cups | none
    std::string host;            // network
    int port = 9100;             // network (raw / JetDirect)
    std::string path;            // file path, or CUPS queue name
    std::string format;          // escpos | text; empty = escpos for network, else text
    int width = 42;              // characters per line
    bool cutter = true;
    bool drawerKick = false;     // cash drawer is wired to this printer
    bool receipts = false;       // offered when a screen asks where a receipt goes
    // ESC/POS letters: empty = PC858 (accents, ñ, £ €; Epson and most), "ascii" = plain letters.
    std::string charset;
    // Network ESC/POS: every screen says when it's out of paper, its cover
    // is open, or it stops answering.
    bool watch = true;
    // It has answered a status question (learned; kept across restarts):
    // when it then goes silent, something's wrong with it. Some printers
    // never answer; they're not warned about.
    bool reportsStatus = false;
    // Label printers (format zpl or tspl): the label's size.
    int labelWidthMm = 51;
    int labelHeightMm = 25;

    std::string effectiveFormat() const { return !format.empty() ? format : type == "network" ? "escpos" : "text"; }
    bool operator==(const PrinterConfig &) const = default;
};

// Per-terminal setup: which printer takes its receipts (and opens its
// drawer, when that printer has one: no other printer's drawer is ever
// opened instead). Terminals not listed use the "receipt" printer
// (Manager -> Terminals and Store Check name them).
// A place in the kitchen with its own screen: Grill, Fryer, Cold Line.
struct Station {
    std::string id;
    std::string name;

    bool operator==(const Station &) const = default;
};

struct TerminalConfig {
    std::string name;
    std::string receiptPrinter;
    std::string drawer;   // "yes" / "no": has a cash drawer; empty = the store's setting
    // A paired device (tablet, remote terminal): the id it connects as and
    // its secret key (base64). Empty for terminals set up by name only.
    std::string id;
    std::string key;
    std::int64_t pairedAt = 0;
    // What it said it runs when it last connected ("android-arm64", "linux-x86_64"; empty: not yet
    // heard): Find a Tablet lists the tablets by it.
    std::string platform;
    // Pages to show: "phone" (phone versions), "standard", "selfOrder" (a
    // self-order kiosk for guests), "timeClock", "billboard" (signage only: the
    // guest-screen slides, never a check), or empty to decide from the screen size.
    std::string screen;
    // Its kitchen screen shows this station (a Station id or a printer id; empty = the page's).
    std::string station;
    // Its own look (a Look id: the bar dark, the patio light); empty = the store's.
    std::string look;
    // The on-screen keyboard for typing: "on", "off", or empty = on (but the
    // phone's or tablet's own keyboard on Android).
    std::string keyboard;
    // Phone orders need a name before Send here: "yes", "no", or empty = the person's / the store's.
    std::string requireName;
    // Its prep labels print here (a printer id); empty = the store's label printer.
    std::string labelPrinter;
    // Button and check text this much bigger here (percent; 0 = normal). A
    // person's own text size wins while they're logged in.
    int textSize = 0;
    // After a check is paid here: "print" a receipt, "ask" (print, email or
    // none), or nothing (empty). receiptPrinter "ask": choose the printer
    // each time (a handheld).
    std::string afterPaying;
    // Orders opened here start on this menu category (the bar: Drinks); empty: the meal's page.
    std::string startCategory;
    // After a login here, this page (the patio handheld: the Patio floor
    // plan; the takeout tablet: Open Checks); empty = the person's or their job's.
    std::string startPage;
    // Its card reader: "stripe" (a Stripe smart reader this app runs on),
    // "counter:tmr_..." (a Stripe reader beside it, run from the store's
    // computer), "simulated" (approves after a moment: for practice), or none.
    std::string cardReader;
    // A customer display on its second monitor (the Pi's HDMI 2): "window", or empty = none.
    std::string customerDisplay;
    // A billboard (screen "billboard": a TV showing the guest-screen slides; Hardware
    // Configuration > Billboards): shown at all, its videos' sound off whatever each video says,
    // and its hours by weekday (Monday first; "09:00-21:00", "closed", or "" all day; none set:
    // always on), in the store's time (the server's clock).
    bool billboardOn = true;
    bool billboardMute = false;
    std::vector<std::string> billboardHours;
    // Store Settings > Billboards: where the store's computer reaches it with adb (its address,
    // any the server can route to: a VPN to another store too; port 0 = 5555), its videos' volume
    // (0-100), "on" / "off" now whatever its hours say until billboardOverrideUntil (the next
    // change of its hours, ms; 0: until set back), and who made it (adb's
    // ro.product.manufacturer: "Amazon" for a Fire TV; empty until first reached).
    std::string billboardIp;
    int billboardPort = 0;
    int billboardVolume = 100;
    std::string billboardOverride;
    std::int64_t billboardOverrideUntil = 0;
    std::string billboardMaker;
    // Its hours, volume and mute its own (else the store's billboard defaults: PosSettings).
    bool billboardHoursOwn = false;
    bool billboardVolumeOwn = false;
    bool billboardMuteOwn = false;
    // The TV put to standby outside its hours (adb: KEYCODE_SLEEP) and woken at their start, the
    // billboard opened again; its own, or the defaults' (on for a Fire TV).
    bool billboardPowerOwn = false;
    bool billboardPowerOff = false;
    // What it shows: its own messages, pictures and videos in turn (the guest screen's kind of list,
    // displaySlides), or (off) the guest screen's list itself, following it as it changes.
    bool billboardOwnSlides = false;
    std::vector<std::string> billboardSlides;
    // How the TV hangs: "" landscape; "right" / "left": stood on its side (portrait), turned
    // clockwise / counter-clockwise. A Fire TV can't turn its own picture, so the billboard does.
    std::string billboardTurn;

    bool operator==(const TerminalConfig &) const = default;
};

// A part of the day. Index pages whose mealPeriod is this id are the ones the
// "index" jump opens while it lasts. A period runs from its start until the
// next one starts; before the first start of the day the last one continues
// (a dinner that runs past midnight).
struct MealPeriod {
    std::string id;
    std::string name;
    int start = 0;   // minutes after midnight

    bool operator==(const MealPeriod &) const = default;
};

inline std::vector<MealPeriod> defaultMealPeriods()
{
    return {{"breakfast", "Breakfast", 4 * 60}, {"lunch", "Lunch", 11 * 60}, {"dinner", "Dinner", 16 * 60}};
}

// The id of the period running at `minute` (0-1439); empty if there are none.
inline std::string mealPeriodAt(const std::vector<MealPeriod> &periods, int minute)
{
    const MealPeriod *current = nullptr;
    const MealPeriod *latest = nullptr;
    for (const MealPeriod &p : periods) {
        if (!latest || p.start > latest->start)
            latest = &p;
        if (p.start <= minute && (!current || p.start > current->start))
            current = &p;
    }
    return current ? current->id : latest ? latest->id : std::string();
}

// Where cash goes. With a drawer per terminal, cash sales go in the drawer
// of the terminal that closes the check. With server banks, whoever takes
// the cash keeps it in their own bank (no drawer) and turns it in when they
// check out, so any terminal can be used by anyone.
enum class CashMode { TerminalDrawer, ServerBank };

inline std::string toString(CashMode m) { return m == CashMode::ServerBank ? "serverBank" : "drawer"; }
inline CashMode cashModeFromString(const std::string &s)
{
    return s == "serverBank" ? CashMode::ServerBank : CashMode::TerminalDrawer;
}

// Store-wide POS settings, edited on the manager's admin screens.
// Another store of the same owner (Store Settings > Other stores): its short name (as it calls itself:
// Store short name there), the ssh address vt-update-stores uses for it ("pi@192.168.6.81"), whether transfers
// go there, and whether this store's retail price changes are sent there (owner 2026-11-26: one way, the
// retail store to the bar; never the bar's own).
// The store's price zone (owner 2026-11-26): the rule it puts on the base retail prices it takes from its price
// source (Store Settings > Take retail prices from: today the retail store, later a corporate office): a markup in
// percent (0: the same) and a rounding (mass::Round names: "none", "49or99up"). Costs are never marked up. Kept
// in the same JSON shape a corporate office would send ({name, markup, round}); per-category or per-item
// overrides would come later as more fields. Mass Updates > Price zone… sets it.
struct PriceZone {
    std::string name = "Base";
    double markupPercent = 0;
    std::string round = "none";
    bool operator==(const PriceZone &) const = default;
};

struct OtherStore {
    std::string name;
    std::string host;
    bool on = true;
    bool sendPrices = false;
    // TEMPORARY, remove when the corporate customer list exists: customers shared with this store both ways
    // (app/pos_customer_sync.cpp).
    bool shareCustomers = false;
    bool operator==(const OtherStore &) const = default;
};

struct PosSettings {
    std::string storeName = "ViewTouch";
    bool setupDone = false;   // the setup guide was finished (it opens for managers until then)
    std::string currencySymbol = "$";
    // Colors the store mixed itself (custom colors), the newest first.
    std::vector<std::string> customColors;
    // Price changes set for later (Prices… → Later): at `at` (epoch ms) the
    // prices (as Prices… shows them: a JSON list of {id, price, …}) are put
    // on the menu, and the change is gone from here.
    struct PriceChange {
        std::int64_t id = 0;
        std::int64_t at = 0;
        std::string label;     // "Burgers +10%"
        std::string prices;    // JSON
        bool operator==(const PriceChange &) const = default;
    };
    std::vector<PriceChange> priceChanges;
    TaxRates tax;
    // Cash discount % (Store Settings -> Taxes), in basis points (400 = 4%): the cash price on cigarette
    // packs is the card price less this. For now only the Menu Builder's Price check uses it (to see
    // the cash price while pricing); checks are priced and tendered as before. 0: none (rows hidden).
    std::int64_t cashDiscountBp = 0;
    std::vector<Tender> tenders;
    std::vector<PrinterConfig> printers;
    std::string receiptHeader;   // lines under the store name
    // Choices that cost nothing (No onion, Medium rare) on the guest's
    // receipt; off: only those that change the price (the kitchen gets all).
    bool receiptFreeChoices = true;
    // Voided and error-corrected items on the guest's receipt (marked VOID / ERR CORR, price in brackets, not
    // counted); off (the store's choice): clean customer copies without them.
    bool receiptShowVoids = false;
    // A Code 128 barcode at the bottom of every receipt, reprint and gift receipt: "R" + checkPrefix + "-" +
    // the check number (core/receipt_ref.hh); scanned at the register it opens that check (returns).
    bool receiptBarcode = false;
    // The customer on the customer's receipt (and reprints): "" (none: default; a delivery still shows its
    // address), "first" (first name only), "full" (name, phone, address). Kitchen and order tickets unchanged.
    std::string receiptCustomer;
    // This store's check prefix (HCA, BHDAN...): letters and digits, in capitals; empty for none. On the
    // receipt barcode, so a receipt from another store is told apart.
    std::string checkPrefix;
    // Items 86'd during service are back on the menu after End of Day.
    bool soldOutBackNextDay = true;
    // The ILSA price book's automatic sync on the Pi (every 15 minutes; Site Setup > ILSA price book).
    bool ilsaSyncOn = true;
    // Whose ILSA history this site shows first (Reports > ILSA History, Look Up Checks > ILSA history):
    // its store's check prefix (BHDAN, BHNM; HCA has none). Its receipts show as BHDAN-836100.
    std::string ilsaHistoryStore = "BHDAN";
    // Inventory transfers and price changes between stores (app/pos_transfers.cpp): this store's short name
    // to the others (letters and digits: "HCA"), the other stores, and how price changes from the price source
    // are taken: by themselves ("auto") or waiting for a person ("ask"), under this store's price zone.
    std::string storeCode;
    std::vector<OtherStore> otherStores;
    // The store this one takes its retail prices from (today the retail store; later a corporate office):
    // change sets from any other store are refused. Empty: none taken.
    std::string storePricesFrom;
    std::string storePricesApply = "auto";
    PriceZone priceZone;
    std::string receiptFooter;
    // Reprint with the buyer's date of birth (Reprint Receipt): only with a manager's PIN when on.
    bool dobReprintNeedsManager = true;
    // The terminal's drawer opens when a card sale closes too (owner 2027-01-01: for now, while the signed slip
    // from the separate card terminal goes in the drawer).
    bool drawerOnCard = false;
    // Privacy notice (Store Settings -> Privacy notice). Short: on the receipt of a
    // check with a customer's details on it, and on the customer display before a
    // guest adds their phone or email. Full: printed on request and saved on the
    // Pi as "Privacy Notice.txt". Empty: the built-in text (privacyShortDefault /
    // privacyFullDefault). {store} and {contact} are filled in (privacyFill).
    // Age-restricted sales: the youngest a buyer may be (Store Settings -> Age-restricted sales).
    // For the ID check at the register (coming: scan the license on each such sale).
    int ageAlcohol = 21;
    int ageTobacco = 21;   // cigarettes, cigars, rolling papers, e-cigarettes
    // ID checks (Site Setup > ID checks): which items ask for the buyer's ID before they're rung in.
    // Tobacco: items in these categories (MenuCategory ids); alcohol: items taxed as alcohol.
    bool idCheckTobacco = true;
    bool idCheckAlcohol = false;
    std::vector<std::string> tobaccoCategories;
    // A date of birth typed by hand (an ID that won't scan) needs a manager's PIN.
    bool idHandNeedsManager = false;
    // Responsible service (Store Settings -> Responsible service): standard drinks per guest, a caution
    // and a stop level. Off by default (core/over_service.hh).
    ServicePolicy service;
    // The bar menu (app/pos_bar_menu.cpp; Store Settings -> Bar menu): after a spirit is rung, a mixer is
    // offered from this modifier group (Manager -> Modifiers; none there or empty: no prompt), and the free
    // notes (Neat, Rocks...) from the other. Which drinks ask: those in these categories (MenuCategory ids),
    // or, with none listed, every drink of at least mixerMinAbv percent ABV. barGroupsSeeded: the Mixers and
    // Bar notes groups were given to this store once (names only, no prices); deleted later, they stay so.
    struct BarMenu {
        std::string mixerGroup = "mixers";
        std::string notesGroup = "bar-notes";
        double mixerMinAbv = 20;
        std::vector<std::string> mixerCategories;
        bool groupsSeeded = false;
        bool operator==(const BarMenu &) const = default;
    };
    BarMenu barMenu;
    bool privacyOnReceipts = true;
    std::string privacyShort;
    std::string privacyFull;
    std::int64_t privacyUpdatedAt = 0;   // epoch ms the notice last changed ({date})
    // Auto-gratuity: added to dine-in checks with at least this many guests.
    std::int64_t gratuityBp = 0;   // 0 = off; 1800 = 18%
    int gratuityMinGuests = 6;
    std::vector<TerminalConfig> terminals;
    // This store's server, as terminals know it (found again after an
    // address change). Made once, on first start.
    std::string serverId;
    std::vector<MealPeriod> mealPeriods = defaultMealPeriods();
    // The menu's categories, in order (an item's family is one's id).
    std::vector<MenuCategory> menuCategories;
    std::vector<ModifierGroup> modifierGroups;

    const ModifierGroup *modifierGroup(const std::string &id) const
    {
        for (const ModifierGroup &g : modifierGroups) {
            if (g.id == id)
                return &g;
        }
        return nullptr;
    }
    CashMode cashMode = CashMode::TerminalDrawer;
    // Whether terminals have a cash drawer, unless set per terminal.
    bool terminalsHaveDrawer = true;
    // Time and overtime: paid breaks count as worked time; overtime after
    // this many hours in a day / in the pay week (0: no such rule); the pay
    // week starts on this weekday (0 Sunday ... 6 Saturday).
    bool paidBreaks = false;
    // Who signs in must be clocked in before they can sell, and End of Day asks whoever is still on the clock to
    // clock out (owner 2027-01-02). Not those marked Employee::noTimeClock.
    bool timeClockAsks = false;
    int overtimeDailyHours = 0;
    // About how many checks a server takes care of in an hour: the forecast's
    // Staff section says how many servers each hour needs.
    int checksPerServerHour = 4;
    int overtimeWeeklyHours = 40;
    // Double time past these hours in a day (California: 12; 0 none), and
    // California's seventh day in a row of the work week.
    int doubleTimeDailyHours = 0;
    bool seventhDayRule = false;
    // The store's state (two letters, "" none chosen): picking one sets its
    // overtime, meal break and gift card rules below (each can be changed).
    std::string laborState;
    // A meal break due by this many hours on the clock (California: 5; 0
    // none): a reminder for the person and Store Check.
    int mealBreakAfterHours = 0;
    // Gift card balances under this are cashed out when asked (California:
    // $10; 0 none).
    std::int64_t giftCardCashBelowCents = 0;
    int weekStartsOn = 0;
    // Whether people must close (or hand over) their checks before they
    // check out their bank, unless set per employee.
    bool checkoutNeedsClosedChecks = true;
    // Counting a drawer or bank blind: what should be in it stays hidden
    // until it is counted (managers see it, unless set per employee). And
    // the bills and coins it is counted in, in cents, largest first.
    bool blindDrawerCount = false;
    // Opening (owner 2026-11-28): a terminal with a cash drawer is banked before its first sale.
    // Signing in there with no drawer open brings up Open the store: the till (cash in the drawer)
    // and the change fund (kept under the drawer), filled in from these, then Start the day. A
    // manager may skip it (logged as opened without a bank) until the next sign-out. Tablets and
    // other screens without a drawer wait until a register's drawer is open. The change fund is
    // counted on its own line when the drawer is counted; the till is the drawer's starting cash.
    bool bankBeforeSales = false;
    // Until card payments run through ViewTouch (owner 2026-11-29): Close drawer asks for the card
    // terminal's total (its batch report), and the slip shows it against the cards rung since the
    // drawer opened.
    bool askCardTerminalTotal = false;
    // Cash out of the drawer (Pay Out, a delivery paid in cash) needs a manager's PIN. Off: any cashier, with who
    // kept (owner 2026-12-22: a cashier is often alone at Buttheads).
    bool payoutNeedsManager = true;
    // Semi-integrated cards (owner 2026-12-17): every register with no card reader of its own
    // (Terminals) sends card payments to the store's PAX terminal. Off until the PAX goes live.
    bool cardsOnStorePax = false;
    // The End of Day PDF's reports, one id a line, in order (owner 2026-12-18). Empty: the usual list.
    std::string eodReports;
    // Reports > Print goes to this printer (a Printers id; owner 2026-12-22: the back office's letter-size
    // printer). A full-page printer gets the report as pages (End of Day: the night's PDF, cover sheet
    // first); empty: the terminal's receipt printer, as before.
    std::string reportPrinter;
    // The End of Day cover sheet (owner 2026-12-21): the "Daily Sales Reconciliation" sheet that shows through
    // a window envelope, page 1 of the End of Day PDF. Its name at the top (DANBURY), the printer it prints
    // on (a Printers id; empty: none), whether it prints at End of Day, and the humidors read each morning
    // (one a line): each is an Opening task, Humidity and TDS, required before the first sale.
    std::string coverName;
    std::string coverPrinter;
    bool coverPrint = false;
    std::string humidors;
    // Receive retail (owner 2026-11-30): a slip when an invoice is received. "" none, "here" the receipt
    // printer of the screen it was received on (a tablet's too: Terminals), else a printer id.
    std::string receivingSlip;
    // Every retail item's on hand is kept: one never received nor counted starts at 0 and may go below it
    // (owner 2026-12-22). Off: only items received or counted.
    bool keepAllRetailStock = false;
    std::int64_t openingTillCents = 0;
    std::int64_t openingChangeCents = 0;
    // Voids of sent items and discounts / comps made on a screen ask why,
    // from these lists (unless set per employee); an empty list asks nothing.
    bool askReasons = true;
    // Counting stock: what should be there is shown while counting (else
    // only in the Stock Count report, after: a count not swayed by it).
    bool stockCountShowsExpected = false;
    // Food cost to stay under (percent of the price): a delivery at higher
    // prices says which items went over, and Food Cost suggests a price.
    int targetFoodCostPercent = 30;
    // The bar's draft lines with a keg on them (or that had one: DraftLine), the kegs taken off since (the
    // newest last, at most 300), and the foam / waste allowed on a keg before its loss is flagged (percent).
    std::vector<DraftLine> draftLines;
    std::vector<KegRecord> kegs;
    std::int64_t lastKegId = 0;
    int kegAllowancePercent = 7;
    // Store Check: problems up to this id have been seen by a manager.
    std::int64_t problemsSeen = 0;
    // Prep labels print here (a printer id; each screen can say otherwise).
    std::string labelPrinter;
    // Log Waste: why it was thrown away.
    // Stations or printers (name or id) the expediter doesn't see: drinks go
    // out from the bar, not through expo.
    std::vector<std::string> expoSkips{"Bar"};
    std::vector<std::string> wasteReasons{"Dropped or spilled", "Expired or spoiled", "Made wrong",
                                          "Sent back by a guest", "Overcooked or burnt"};
    std::vector<std::string> voidReasons{"Wrong item rung in", "Guest changed their mind", "Took too long",
                                         "Guest didn't like it", "Kitchen mistake"};
    std::vector<std::string> compReasons{"Guest unhappy", "Took too long", "Manager's guest", "Kitchen mistake",
                                         "Regular / VIP"};
    // No Sale asks why the drawer opens (buttons from this list; empty: it doesn't ask).
    std::vector<std::string> noSaleReasons{"Make Change", "Forgot to put cash in", "Retrieved Item",
                                           "Other"};
    // Cancel Sale asks why with these buttons (empty: it doesn't ask).
    std::vector<std::string> cancelReasons{"Price", "Customer changed mind", "No ID"};
    std::vector<std::int64_t> cashDenominations{10000, 5000, 2000, 1000, 500, 100, 25, 10, 5, 1};
    // A second folder every backup is also copied to (a USB drive, a
    // network share), so one dead disk can't take the backups with it.
    std::string backupCopyDir;
    // The End of Day archive: PDFs older than longTermArchiveDays move from <data>/eod-archive to this
    // folder (an absolute path: a mounted NAS share, say), under <store name>/<year>/. Empty: they stay.
    std::string longTermArchiveDir;
    int longTermArchiveDays = 90;
    // Encrypted backups: the key made from the backup password, and its salt
    // (base64). Empty: backups are plain copies.
    std::string backupKey;
    std::string backupSalt;
    // Waitlist: quoted minutes for each party ahead, and the text sent when
    // a table is ready ({name}, {store}). textWebhook: where texts are sent
    // (a JSON POST of {to, message}; empty: no texting).
    // Between the store's servers (main and standby): the key the standby
    // replicates with (base64), and how many times a standby took over.
    std::string replicaKey;
    // The store's language: screens without anyone logged in (and people
    // without their own), the customer display, receipts and tickets.
    std::string language = "en";
    // The page each job starts on at login (job -> page id); none: the floor plan.
    std::map<std::string, std::string> startPages;
    // Tonight's floor plan (Manager -> Settings -> Start pages, or a Choose Floor Plan button): the page id
    // every screen opens instead of the usual one (the Tables page) until a manager changes it back.
    // Empty: the usual one. Each store's own (its own database), like its pages.
    std::string floorPlan;
    // What "Extra" adds to an item's or a modifier's price: a percent of it
    // and/or an amount (extra cheese: +50%, or +$0.75). 0 and 0: no charge.
    int extraPercent = 0;
    Money extraCharge;
    Money withExtra(Money price) const { return price + price.percent(std::int64_t(extraPercent) * 100) + extraCharge; }
    std::vector<Vendor> vendors;
    // What cash paid out of a drawer is for, for the Expenses report.
    // Franchise fees on net sales (basis points: 500 = 5%), for the Royalty report.
    std::int64_t royaltyBp = 0;
    std::int64_t adFundBp = 0;
    // Chart of accounts for the Accounting report's journal: key -> "4010 Food sales".
    // Keys: sales, sales:<family>, tax, tax:<class>, gratuity, tips, discounts,
    // staffMeals, rounding, giftCardsSold, tender:<tender id>.
    std::map<std::string, std::string> accounts;
    std::vector<std::string> expenseCategories{"Food & supplies", "Produce", "Ice", "Cleaning", "Repairs", "Other"};
    // Self-order kiosk: send orders to the kitchen as soon as the guest
    // finishes (else when they are paid for at the counter), and how long an
    // untouched order waits before it is cleared.
    bool kioskSendNow = false;
    int kioskIdleSeconds = 90;
    // A slip from the kiosk's receipt printer when the guest places the
    // order: the number to show at the counter, and what they ordered.
    bool kioskSlip = true;
    // How the self-order kiosk looks and what it asks (its accent color,
    // logo and pictures are the customer display's). Colors "#rrggbb";
    // empty = the usual.
    struct KioskLook {
        std::string background, card, go, text, font, welcome;
        int sizePercent = 100;
        bool askWhere = true;    // For Here / To Go
        bool askName = true;     // the name for calling the order
        bool easyReach = true;   // the Easy Reach button
        bool operator==(const KioskLook &) const = default;
    } kioskLook;
    int serverTerm = 0;
    // The builds this store has run, oldest first (the last 50): each when it
    // first started here. Store Settings -> About lists them.
    struct BuildRun {
        std::string version;   // 0.9.1283
        int number = 0;
        std::string commit;
        std::int64_t at = 0;
        bool operator==(const BuildRun &) const = default;
    };
    std::vector<BuildRun> builds;
    // Log a screen out after this many idle minutes (0: never).
    int autoLogoutMinutes = 0;
    // A phone (handheld) whose screen was off this long asks for a PIN again
    // (its check comes back when they log in). -1: never.
    int phoneLockSeconds = 30;
    // Dim a screen nobody has touched for this long (0: never). Kitchen,
    // bar and expo screens and the self-order kiosk stay on.
    int screenSaverMinutes = 3;
    std::string storeZip;
    // The store's street address (street, then city, state and ZIP: one per line) and phone, for the
    // Time Clock report's heading (empty: the receipt header's lines).
    std::string storeAddress;
    std::string storePhone;
    // Recorded on every gift card sold or reloaded here ("Hat City Ale House"); empty: the store name.
    std::string giftCardLocation;
    std::string scanAddPermission = "manager";
    bool topRibbonEnabled = true;
    bool topRibbonShowTime = true;
    bool topRibbonShowBattery = true;
    bool topRibbonShowWifi = true;
    bool topRibbonShowCustomerCount = true;
    bool topRibbonShowWeather = true;
    // A table seated longer than this is marked on the floor plan.
    int tableLongMinutes = 90;
    // Clock in only near a scheduled shift (managers excepted), from this
    // many minutes before it starts until it ends.
    bool scheduleRequired = false;
    int clockInEarlyMinutes = 15;
    // Tip-outs: a share of each person's tips ("tips") or sales ("sales")
    // goes to everyone of `role` who worked today, split by hours.
    struct TipOut {
        std::string role;
        std::int64_t percentBp = 0;
        std::string basis = "tips";
        bool operator==(const TipOut &) const = default;
    };
    std::vector<TipOut> tipOuts;
    // The tip pool: each job's share for an hour worked (100: a full share;
    // none: not in the pool). Everyone in it puts in their tips (after
    // tip-outs) and takes out by hours times share.
    std::map<std::string, int> tipPool;
    // Ask at clock out for the cash tips kept (they count toward tips, and
    // the pool).
    bool declareCashTips = false;
    // Loyalty: points per dollar spent (after discounts), and what they buy.
    struct Reward {
        int points = 0;
        Money value;
        bool operator==(const Reward &) const = default;
    };
    // The customer display: a logo (an image file), an accent color, and
    // what it shows between guests (one message per slide; "image:<file>"
    // for a picture).
    std::string displayLogo;     // the store's logo: a picture ref ("store:logo.png") or path
    bool receiptLogo = false;    // printed at the top of receipts (ESC/POS printers)
    std::string displayAccent = "#2f6fd6";
    std::vector<std::string> displaySlides;
    // Billboard defaults (Store Settings > Billboards): the usual hours (as TerminalConfig's),
    // volume and mute of every billboard that doesn't have its own.
    std::vector<std::string> billboardDefaultHours;
    int billboardDefaultVolume = 100;
    bool billboardDefaultMute = false;
    bool billboardDefaultPowerOff = true;   // Fire TVs only: another TV goes by its own setting
    // The customer display's left third between guests (where the order shows during a sale):
    // a picture or an animated GIF (a picture ref or path); empty: the messages use the whole screen.
    std::string displayPanel;
    // A video for that spot instead (an MP4 file on the main computer, played muted on a loop),
    // on screens that can play video (the Pi with Qt Multimedia); others show displayPanel.
    std::string displayVideo;
    // After a sale, the guest screen asks Print receipt / No receipt (owner 2026-12-18: a setting).
    bool displayAskReceipt = true;
    bool loyaltyEnabled = false;
    // The register asks the cashier to ask each customer for their phone number, on a terminal with a guest screen
    // (owner 2027-01-01: app/pos_loyalty.cpp wantsPhone).
    bool loyaltyAskPhone = false;
    int pointsPerDollar = 1;
    std::vector<Reward> rewards;
    // Promotions, applied by themselves while they run: percent off the
    // matching items, or (buy > 0) "buy `buy`, get `get` at percent off".
    // No categories or items: the whole order. A coupon (a code) applies
    // only to checks it was typed or scanned on.
    struct Promotion {
        std::string id;
        std::string name;
        bool active = true;
        std::vector<std::string> families;   // menu families it covers
        std::vector<std::string> items;      // and/or menu item ids
        std::int64_t percentBp = 0;          // 5000 = half off, 10000 = free
        int buy = 0;
        int get = 0;
        int startMinute = 0;                 // start == end: all day
        int endMinute = 0;
        int days = 0x7F;                     // bit 0 Sunday ... bit 6 Saturday
        std::string code;                    // a coupon's code ("SAVE5"; any case); empty: by itself
        Money amount;                        // a fixed amount off instead of a percent
        Money minimum;                       // only on orders of at least this (items)
        std::string fromDay;                 // "2026-11-01": its first day (empty: now)
        std::string untilDay;                // ...and its last (empty: no end)
        int maxUses = 0;                     // checks it may be used on (0: any number)
        int uses = 0;                        // closed checks it was used on
        bool subscriptionOnly = false;            // only on checks with a subscription (9...) card on them
        bool operator==(const Promotion &) const = default;
    };
    std::vector<Promotion> promotions;
    // Contests on the guest screen (owner 2026-12-24; Store Settings > Contests, app/pos_contest.cpp): how many
    // cigar bands are in the jar, or a drawing. One with something on their sale that qualifies is asked to enter.
    // Entries are apart (ContestEntry, core/contest.hh).
    struct Contest {
        std::string id;
        std::string name;                    // "Cigar bands in the jar"
        bool active = true;
        std::string kind = "number";         // "number": the closest guess; "drawing": a name drawn; "tickets":
                                             // numbered tickets print, a number is drawn (owner 2026-12-29)
        std::string question;                // "How many cigar bands are in the jar?"
        std::string prize;                   // "a travel humidor"
        std::string image;                   // the store's picture (the jar)
        std::vector<std::string> families;   // categories that qualify...
        std::vector<std::string> brands;     // ...or brands (maker, product group); neither: any item
        std::vector<std::string> never;      // categories that never do (cigarettes)
        Money minimum;                       // the qualifying items come to at least this
        std::string contact = "phone";       // "phone", "email" or "both"
        int perPerson = 1;                   // entries for one phone or email (one a sale); 0: no limit
        std::string fromDay;                 // "2026-12-26"; empty: now
        std::string untilDay;                // its last day; empty: until a winner is picked
        std::string rules;                   // small print on the guest screen
        std::string answer;                  // the right number (never sent to the guest screen)
        bool noOver = false;                 // closest without going over
        std::string winner;                  // once picked: who, how to reach them, their guess
        // Tickets: how many numbers a sale gets, where they print, and the drawing.
        std::string ticketsBy = "sale";      // "sale": one; "item": one for each qualifying item; "dollars": one for each ticketsEach
        Money ticketsEach;                   // $25.00
        int maxNumbers = 0;                  // one person's numbers in this drawing; 0: no limit
        std::string printer;                 // the ticket printer (colored paper); empty: the register's receipt printer
        std::string claimDay;                // the prize is claimed by; empty: no end
        std::string winnerNumber;            // the number drawn
        std::vector<std::string> passed;     // drawn before it and never claimed (Draw again): they can't win now
        bool claimed = false;
        bool operator==(const Contest &) const = default;
    };
    std::vector<Contest> contests;
    // Manufacturer buydowns and promotions (core/buydown.hh; Menu Builder > Mass Updates > Buydowns /
    // Promotions): definitions with dates, an amount per carton and their items by UPC.
    std::vector<Buydown> buydowns;
    // Buydowns: tax on the price before the buydown (off: on the reduced price): what a new definition starts
    // with; each definition keeps its own Taxes choice (ILSA: "Apply Taxes AFTER Discount").
    bool buydownTaxBefore = false;
    // The old per-item buydown fields were made into definitions (once).
    bool buydownTagsMigrated = false;
    // System discounts (core/system_discount.hh; Menu Builder > Mass Updates > System Discounts): money off
    // items by how many are on the check, up to five levels, the highest reached.
    std::vector<SystemDiscount> systemDiscounts;
    int waitMinutesPerParty = 10;
    // Hosts take payments (and open the servers' checks to): Pay This Table on
    // the host stand, when a server is busy. A person's own permissions still win.
    bool hostsTakePayments = false;
    // Kitchen display: a ticket turns yellow after warn minutes, red after late.
    // What each item usually takes, sent to made (seconds, item id -> a
    // running average): kitchen tickets are late past their slowest item's.
    std::map<std::string, int> prepSeconds;
    int kitchenWarnMinutes = 8;
    int kitchenLateMinutes = 15;
    // Orders for later go to the kitchen this long before they're due.
    int laterLeadMinutes = 20;
    // Loss alerts (Dashboard): a void of an item already sent of at least
    // watchVoid, a discount or comp of at least watchComp (or half its check),
    // a payment taken back after the check printed, a cash check reopened, a
    // refund, a third no-sale in an hour by one person. Off: none.
    bool watch = true;
    Money watchVoid = Money::fromCents(2000);
    Money watchComp = Money::fromCents(2500);
    std::int64_t alertsSeenAt = 0;   // the managers have seen the alerts up to then
    // Profit coach tips put off (Not Now): tip id -> until (epoch ms).
    std::map<std::string, std::int64_t> coachDismissed;
    // Phone orders: a name before Send (and an address for deliveries);
    // employees and terminals can say otherwise.
    bool requireOrderName = false;
    // The ready time quoted on takeouts and deliveries: the usual minutes, plus
    // this much for each order the kitchen is still working on.
    int takeoutMinutes = 15;
    int deliveryMinutes = 35;
    int minutesPerOrderWaiting = 2;
    Money deliveryFee;   // added to deliveries when sent (0: none)
    // Whether the delivery fee goes to the driver: receipts say so either
    // way (California and others: a fee may not look like the driver's tip).
    bool deliveryFeeToDriver = false;
    // Card readers: the store's Stripe secret key (stays on the store's
    // computer: it gets the readers' connection tokens and makes refunds),
    // and the currency cards are charged in.
    std::string stripeSecretKey;
    // Cards taken while the internet is down (Stripe readers running
    // ViewTouch): the bank only sees them later, so the store takes the risk
    // of a decline. Off unless turned on; then up to so much each, and so
    // much waiting in all (cents).
    bool offlineCards = false;
    std::int64_t offlineCardMax = 10000;
    std::int64_t offlineCardTotal = 100000;
    std::string cardCurrency = "usd";
    // Holding a bar tab's card: how much the bank sets aside (0: tabs don't hold cards).
    std::int64_t tabHold = 5000;
    // Stripe countertop readers paired with the store (Manager -> Card
    // Readers), the Stripe location they belong to, and where card tips are
    // asked: "" the customer display, "reader" on the reader's screen.
    struct StripeReader {
        std::string id;           // tmr_...
        std::string label;
        std::string deviceType;   // stripe_s700, bbpos_wisepos_e, simulated_wisepos_e...
        bool operator==(const StripeReader &) const = default;
    };
    std::vector<StripeReader> stripeReaders;
    std::string stripeLocation;
    std::string cardTipOn;
    // Messages posted until a time (the original's Expire Messages): every
    // screen shows them, to each person, until then.
    struct Notice {
        std::int64_t id = 0;
        std::int64_t at = 0;
        std::int64_t until = 0;
        std::string from, to, text;
        bool operator==(const Notice &) const = default;
    };
    std::vector<Notice> notices;
    // Notes from one shift's manager to the next ("walk-in door sticks"): each
    // manager sees them when they log in, until they've read them (a week at most).
    struct HandoffNote {
        std::int64_t id = 0;
        std::int64_t at = 0;
        std::string from, text;
        std::vector<std::string> readBy;   // employee ids
        bool operator==(const HandoffNote &) const = default;
    };
    std::vector<HandoffNote> handoffNotes;
    // Changes managers made to time punches, with why (the last 500): the
    // Labor report lists them.
    struct PunchChange {
        std::int64_t at = 0;
        std::int64_t punchId = 0;
        std::string by, employee, what, why;
        bool operator==(const PunchChange &) const = default;
    };
    std::vector<PunchChange> punchChanges;
    // Asked for on the Time Clock, decided by a manager (Schedule -> Requests):
    // a day off, or giving a shift away (someone takes it, then it's approved).
    struct StaffRequest {
        std::int64_t id = 0;
        std::string kind;          // "timeOff" | "swap"
        std::string employeeId;
        std::int64_t at = 0;       // when asked
        std::int64_t day = 0;      // time off: that day's midnight
        std::int64_t shiftId = 0;  // swap: the shift given away
        std::string takerId;       // swap: who takes it (empty: up for grabs)
        std::string note;          // the reason
        std::string status = "pending";   // pending | approved | denied | cancelled
        std::string decidedBy;
        std::int64_t decidedAt = 0;
        bool operator==(const StaffRequest &) const = default;
    };
    std::vector<StaffRequest> staffRequests;
    // Opening and closing checklists (Store settings), and what's been done
    // on them this business day (checklistDayId): who ticked what, when.
    std::vector<std::string> openingChecklist;
    std::vector<std::string> closingChecklist;
    struct ChecklistTick {
        std::string list, task, by;
        std::int64_t at = 0;
        std::string value;   // a task that records something (owner 2026-12-21): the weather; "humidity|tds"
        bool operator==(const ChecklistTick &) const = default;
    };
    std::int64_t checklistDayId = 0;
    // What the last count left in each register's drawer, bill by bill (the "Left for next shift" slip's
    // numbers), until that drawer is opened again: the opening count is filled in with it (owner 2026-12-24).
    struct LeftTill {
        std::string terminal, by;
        std::int64_t at = 0;
        std::vector<std::pair<std::int64_t, int>> till;     // {cents, how many}
        Money other;
        std::vector<std::pair<std::int64_t, int>> change;   // the change fund under the drawer
        bool operator==(const LeftTill &) const = default;
    };
    std::vector<LeftTill> leftTills;
    // Deposits made apart from the day's cash (owner 2026-12-21: the End of Day cover sheet's Separate deposits,
    // not in Cash (Bank)): house-account payments received, cigarette promotion payments. Today's only
    // (separateDepositDayId), with who took it and when.
    struct SeparateDeposit {
        std::int64_t id = 0, at = 0;
        std::string by, type, from, checkNumber;   // type: "house" | "promo"
        Money amount;
        bool operator==(const SeparateDeposit &) const = default;
    };
    std::vector<SeparateDeposit> separateDeposits;
    std::int64_t separateDepositDayId = 0;
    // Deliveries written down as they come in (Cashier Duty > Log Delivery, owner 2026-12-22), for the cover
    // sheet's Deliveries. Today's only (deliveryDayId). paid: "" (not now) | "cash" (out of a drawer: a pay out,
    // drawerId / movementId) | "check". Taken off: kept, marked removed (its pay out was put back).
    struct LoggedDelivery {
        std::int64_t id = 0, at = 0;
        std::string by, vendor, invoice, paid;
        Money amount;
        std::int64_t drawerId = 0, movementId = 0;
        bool removed = false;
        bool operator==(const LoggedDelivery &) const = default;
    };
    std::vector<LoggedDelivery> deliveries;
    std::int64_t deliveryDayId = 0;
    // Tables the host stand marked: "dirty" (until bussed), "reserved" for a
    // party, or "joined" to another table for a big party (`with`).
    struct TableState {
        std::string table, state, with, by;
        std::int64_t partyId = 0;
        std::int64_t since = 0;
        bool operator==(const TableState &) const = default;
    };
    std::vector<TableState> tableStates;
    std::vector<ChecklistTick> checklistTicks;
    // Kitchen stations, each with its own screen (Manager -> Menu: where an item is made).
    std::vector<Station> stations;
    // Tip choices offered to the guest (percent of the check before gratuity).
    std::vector<int> tipPercents{15, 18, 20, 25};
    std::string tableReadyText = "Hi {name}, your table at {store} is ready! Please come to the host stand.";
    std::string textWebhook;

    bool hasDrawer(const std::string &terminal) const
    {
        for (const TerminalConfig &t : terminals) {
            if (t.name == terminal && !t.drawer.empty())
                return t.drawer == "yes";
        }
        return terminalsHaveDrawer;
    }

    // A screen with its own line in Manager -> Terminals.
    bool listsTerminal(const std::string &terminal) const
    {
        return std::ranges::any_of(terminals, [&](const TerminalConfig &t) { return t.name == terminal; });
    }

    // Its receipts' printer, and its cash drawer's (only when that printer has one).
    // Not listed in Terminals (or the default chosen): the "receipt" printer.
    std::string receiptPrinterFor(const std::string &terminal) const
    {
        for (const TerminalConfig &t : terminals) {
            if (t.name == terminal && !t.receiptPrinter.empty() && t.receiptPrinter != "ask")
                return t.receiptPrinter;
        }
        return "receipt";
    }

    const TerminalConfig *pairedTerminal(const std::string &id) const
    {
        for (const TerminalConfig &t : terminals) {
            if (!id.empty() && t.id == id && !t.key.empty())
                return &t;
        }
        return nullptr;
    }

    const PrinterConfig *printer(const std::string &id) const
    {
        for (const PrinterConfig &p : printers) {
            if (p.id == id)
                return &p;
        }
        return nullptr;
    }

    const Tender *tender(const std::string &id) const
    {
        for (const Tender &t : tenders) {
            if (t.id == id)
                return &t;
        }
        return nullptr;
    }

    bool operator==(const PosSettings &) const = default;
};

// What each US state's law adds to the federal rules (overtime past 40 hours
// a week everywhere): daily overtime and double time, the seventh-day rule,
// when a meal break is due, and gift card balances it must cash out.
// The usual rule for restaurant staff; exemptions and special cases are
// for the store's accountant.
struct StateRules {
    const char *code;
    const char *name;
    int dailyOvertime = 0;
    int dailyDouble = 0;
    bool seventhDay = false;
    int mealBreakAfter = 0;
    std::int64_t giftCardCashBelowCents = 0;
};
const std::vector<StateRules> &stateRules();
const StateRules *stateRulesFor(const std::string &code);
// The store's state chosen: its rules into the settings.
void applyStateRules(PosSettings &s, const std::string &code);


// --- privacy notice -------------------------------------------------------------------
inline const char *privacyShortDefault()
{
    return "PRIVACY: {store} keeps your name, phone and email only to look up your rewards, gift cards and "
           "past orders, and to send the receipts and offers you ask for. We don't sell it or share it "
           "except to process your payment. Ask us for the full privacy notice, or to see, fix or delete "
           "your information.";
}
inline const char *privacyFullDefault()
{
    return "PRIVACY NOTICE\n"
           "{store}\n"
           "{contact}\n"
           "Effective {date}\n"
           "\n"
           "WHAT WE COLLECT\n"
           "When you give it to us: your name, phone number, email address and, for delivery, your "
           "address. With it we keep what you bought from us, your rewards points, your gift card and "
           "subscription balances, and any notes you ask us to keep (an allergy, a delivery gate code).\n"
           "We do not keep your card number. Card payments are handled by our payment processor; we see "
           "only the card brand, the last four digits and the approval.\n"
           "\n"
           "WHY\n"
           "- To find your rewards, gift cards, subscription and past orders when you visit.\n"
           "- To send the receipts, order updates and offers you ask for.\n"
           "- To run the store: sales records, taxes, preventing fraud, and what the law requires.\n"
           "\n"
           "WHO SEES IT\n"
           "Our staff, as their job needs it. Service providers who work for us (payment processing, "
           "email and text delivery, secure backups), only to do that work. Government authorities "
           "when the law requires it.\n"
           "We do not sell your personal information, share it for targeted advertising, or use it to "
           "train artificial intelligence models.\n"
           "\n"
           "HOW LONG\n"
           "Your customer details until you ask us to delete them. "
           "Sales records as long as tax and business laws require (they stay, without your name, after "
           "your details are deleted).\n"
           "\n"
           "YOUR CHOICES AND RIGHTS\n"
           "You never have to give us your details to buy from us. You can ask us to show you what we "
           "have about you, correct it, delete it, or stop sending offers. Ask any manager, or contact us "
           "as above. We will answer within 45 days and won't treat you differently for asking.\n"
           "If you are not satisfied with our answer, you may appeal by contacting us again; you can also "
           "contact your state attorney general.\n"
           "\n"
           "SECURITY\n"
           "Your information stays on our own store computers on a private network that guests can't "
           "reach, and only staff with a login can look it up.\n"
           "\n"
           "CHANGES\n"
           "We will update this notice when our practices change and show the new effective date.\n";
}
// {store} -> the store's name, {contact} -> the receipt header (address, phone),
// {date} -> `date`.
inline std::string privacyFill(std::string text, const std::string &store, const std::string &contact,
                               const std::string &date = {})
{
    const auto put = [&](const std::string &key, const std::string &value) {
        for (std::size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size()))
            text.replace(at, key.size(), value);
    };
    put("{store}", store.empty() ? std::string("this store") : store);
    put("{contact}", contact);
    put("{date}", date);
    return text;
}

// The store's privacy notice, {store}/{contact}/{date} filled in: the short one
// (receipts, the customer display) or the full one.
inline std::string privacyText(const PosSettings &settings, bool full)
{
    const std::string &mine = full ? settings.privacyFull : settings.privacyShort;
    const std::string text = mine.empty() ? std::string(full ? privacyFullDefault() : privacyShortDefault()) : mine;
    // {date}: when the store last changed it; the built-in wording's own date otherwise.
    std::string date = "November 4, 2026";
    if (settings.privacyUpdatedAt > 0) {
        const std::time_t t = std::time_t(settings.privacyUpdatedAt / 1000);
        char buf[40];
        if (const std::tm *tm = std::localtime(&t); tm && std::strftime(buf, sizeof buf, "%B %e, %Y", tm))
            date = buf;
        if (const auto two = date.find("  "); two != std::string::npos)
            date.erase(two, 1);   // "%e" pads one-digit days
    }
    return privacyFill(text, settings.storeName, settings.receiptHeader, date);
}

} // namespace vt::core
