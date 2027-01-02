#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace vt::app {

// What pages and widgets see of a POS terminal session. Implemented by
// PosService (in-process) and RemoteSession (a terminal talking to a
// server), so the same QML runs on both.
//
// Operations go through invoke(): a local session answers before invoke()
// returns; a remote one answers when the server replies. Either way the UI
// thread never waits. Results are reported with `notice`.
class PosSession : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString terminalName READ terminalName NOTIFY sessionChanged)
    // False while a remote terminal has lost its server (always true locally).
    Q_PROPERTY(bool online READ online NOTIFY onlineChanged)
    // This screen's build against the store's: {build, storeBuild, behind,
    // ahead, update: {name, build, size} if the store has one for it,
    // downloading: 0..100, ready: path, error}. Empty on the store's computer.
    Q_PROPERTY(QVariantMap updateInfo READ updateInfo NOTIFY updateChanged)
    Q_PROPERTY(bool loggedIn READ loggedIn NOTIFY sessionChanged)
    Q_PROPERTY(QString userName READ userName NOTIFY sessionChanged)
    Q_PROPERTY(QString userRole READ userRole NOTIFY sessionChanged)
    Q_PROPERTY(QStringList permissions READ permissions NOTIFY sessionChanged)
    Q_PROPERTY(bool clockedIn READ clockedIn NOTIFY sessionChanged)
    Q_PROPERTY(QString clockedInSince READ clockedInSince NOTIFY sessionChanged)
    Q_PROPERTY(QString storeName READ storeName NOTIFY adminChanged)
    Q_PROPERTY(QString storeZip READ storeZip NOTIFY adminChanged)
    Q_PROPERTY(bool topRibbonShowWeather READ topRibbonShowWeather NOTIFY adminChanged)
    Q_PROPERTY(QString currencySymbol READ currencySymbol NOTIFY adminChanged)
    Q_PROPERTY(QStringList customColors READ customColors NOTIFY adminChanged)
    Q_PROPERTY(QVariantList priceChanges READ priceChanges NOTIFY adminChanged)

    Q_PROPERTY(int pinLength READ pinLength NOTIFY entryChanged)
    Q_PROPERTY(QString entry READ entry NOTIFY entryChanged)
    Q_PROPERTY(QString entryAmount READ entryAmount NOTIFY entryChanged)
    Q_PROPERTY(int entryGuests READ entryGuests NOTIFY entryChanged)
    Q_PROPERTY(QString textEntry READ textEntry NOTIFY entryChanged)
    Q_PROPERTY(QString pendingQualifier READ pendingQualifier NOTIFY qualifierChanged)
    // × typed: how many of the next item (0: none typed).
    Q_PROPERTY(int pendingQty READ pendingQty NOTIFY qualifierChanged)
    Q_PROPERTY(QString pendingTable READ pendingTable NOTIFY checkChanged)

    Q_PROPERTY(bool hasCheck READ hasCheck NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap check READ checkInfo NOTIFY checkChanged)
    // A table with separate checks: [{id, number (1, 2…), total, lines, current}].
    Q_PROPERTY(QVariantList tableChecks READ tableChecks NOTIFY checkChanged)
    // "Removed Cobb" while Undo can put it back; empty otherwise.
    Q_PROPERTY(QString undoText READ undoText NOTIFY checkChanged)
    Q_PROPERTY(QVariantList lines READ lines NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap totals READ totals NOTIFY checkChanged)
    Q_PROPERTY(QVariantList payments READ payments NOTIFY checkChanged)
    Q_PROPERTY(qint64 selectedLine READ selectedLine WRITE selectLine NOTIFY checkChanged)
    Q_PROPERTY(qint64 selectedPayment READ selectedPayment WRITE selectPayment NOTIFY checkChanged)
    Q_PROPERTY(QVariantList openChecks READ openChecks NOTIFY openChecksChanged)
    // The same in two parts, for handhelds: what's the same on every screen,
    // and this screen's own (whose they are, which is open here or elsewhere).
    Q_PROPERTY(QVariantList openChecksShared READ openChecksShared NOTIFY openChecksChanged)
    Q_PROPERTY(QVariantMap openChecksViewer READ openChecksViewer NOTIFY openChecksChanged)
    // The host stand's floor: table -> {state: seated | dirty | reserved, ...}
    // (tables not in it are available).
    Q_PROPERTY(QVariantMap floor READ floor NOTIFY openChecksChanged)
    // Counts the open checks' changes: a floor plan reads it to ask tableStatus
    // again (instead of the whole openChecks list, made for every table).
    Q_PROPERTY(int checksRevision READ checksRevision NOTIFY openChecksChanged)
    // Open deliveries, the oldest promise first: {id, label, state: new | cooking |
    // ready | out | back, name, address, total, driver, promised, outMinutes...}.
    Q_PROPERTY(QVariantList deliveries READ deliveries NOTIFY openChecksChanged)
    // Staff who drive (their role or another job): {id, name, clockedIn, out}.
    Q_PROPERTY(QVariantList drivers READ drivers NOTIFY openChecksChanged)
    // Today's best sellers so far (item ids, most sold first): the Popular page.
    Q_PROPERTY(QStringList popularItems READ popularItems NOTIFY openChecksChanged)
    // The store's best sellers, past four weeks and today (item ids, most sold first): the speed row.
    Q_PROPERTY(QStringList topSellers READ topSellers NOTIFY openChecksChanged)
    // Checks closed today, newest first (managers, to reopen one).
    Q_PROPERTY(QVariantList closedChecks READ closedChecks NOTIFY dayChanged)
    // Active employees [{id, name, role, clockedIn, me}], to transfer checks to.
    Q_PROPERTY(QVariantList staff READ staff NOTIFY sessionChanged)
    // When the logged-in person's break began ("" when not on one).
    Q_PROPERTY(QString onBreakSince READ onBreakSince NOTIFY sessionChanged)
    // Today's customers (checks closed), for every screen's top ribbon (owner 2026-11-30: a tablet showed 0).
    Q_PROPERTY(int customerCount READ customerCount NOTIFY dayChanged)
    // Customer search results, the chosen customer, the gift card looked up.
    Q_PROPERTY(QVariantList customers READ customerResults NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap customer READ customerInfo NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap giftCard READ giftCardInfo NOTIFY checkChanged)
    // The host stand: {waiting, booked, seatedToday, averageWait, noShows, nextQuote}.
    Q_PROPERTY(QVariantMap waitlist READ waitlistInfo NOTIFY dayChanged)
    // What the customer display asks the guest: {askingTip, tipChosen, tip, choices}.
    Q_PROPERTY(QVariantMap customerPrompt READ customerPrompt NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap customerDuplicate READ customerDuplicate NOTIFY checkChanged)
    // TEMPORARY, remove when the corporate customer list exists: customers shared with the other stores
    // (PosService::customerSync, pos_customer_sync.cpp), managers only.
    Q_PROPERTY(QVariantMap customerSync READ customerSync NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap ageAsk READ ageAsk NOTIFY checkChanged)
    // Responsible service: a drink waiting for the bartender (caution) or a manager (stop); staff screens only.
    Q_PROPERTY(QVariantMap serviceAsk READ serviceAsk NOTIFY checkChanged)
    // The bar: a spirit just rung, waiting for its mixer (pos_bar_menu.cpp); {active: false} when none.
    Q_PROPERTY(QVariantMap mixerAsk READ mixerAsk NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap idChecks READ idChecks NOTIFY adminChanged)
    // Menu Builder -> Price check: the store's tax rates (ppm), prices include tax, the cash discount.
    Q_PROPERTY(QVariantMap pricing READ pricing NOTIFY adminChanged)
    // The week's schedule ({title, days, totals, staff}) and your next shift.
    Q_PROPERTY(QVariantMap schedule READ scheduleInfo NOTIFY sessionChanged)
    Q_PROPERTY(QString nextShift READ nextShift NOTIFY sessionChanged)
    // A report over several days, when it has been read: {loading, label, report}.
    Q_PROPERTY(QVariantMap rangeReport READ rangeReport NOTIFY sessionChanged)
    // Waiting for a manager's PIN: {needed, action, who}.
    Q_PROPERTY(QVariantMap approval READ approvalInfo NOTIFY sessionChanged)
    // This screen's checks are practice (training).
    Q_PROPERTY(bool training READ training NOTIFY sessionChanged)
    Q_PROPERTY(int autoLogoutMinutes READ autoLogoutMinutes NOTIFY adminChanged)
    Q_PROPERTY(int phoneLockSeconds READ phoneLockSeconds NOTIFY adminChanged)
    Q_PROPERTY(int screenSaverMinutes READ screenSaverMinutes NOTIFY adminChanged)
    Q_PROPERTY(QString scanAddPermission READ scanAddPermission NOTIFY adminChanged)
    Q_PROPERTY(bool topRibbonEnabled READ topRibbonEnabled NOTIFY adminChanged)
    Q_PROPERTY(bool topRibbonShowTime READ topRibbonShowTime NOTIFY adminChanged)
    Q_PROPERTY(bool topRibbonShowBattery READ topRibbonShowBattery NOTIFY adminChanged)
    Q_PROPERTY(bool topRibbonShowWifi READ topRibbonShowWifi NOTIFY adminChanged)
    Q_PROPERTY(bool topRibbonShowCustomerCount READ topRibbonShowCustomerCount NOTIFY adminChanged)
    Q_PROPERTY(QVariantList kitchenStations READ kitchenStations NOTIFY adminChanged)
    Q_PROPERTY(QString kitchenStation READ kitchenStation NOTIFY adminChanged)
    // Messages between screens, the last hour's, newest first.
    Q_PROPERTY(QVariantList messages READ messages NOTIFY dayChanged)
    // Shift notes for the manager logged in, not read yet.
    Q_PROPERTY(QVariantList handoff READ handoff NOTIFY sessionChanged)
    Q_PROPERTY(bool standbyReady READ standbyReady NOTIFY sessionChanged)
    // This screen's language: the logged-in person's, else the store's.
    Q_PROPERTY(QString language READ language NOTIFY sessionChanged)
    // The logged-in person's own screen: {textSize (percent), leftHanded, startPage}.
    Q_PROPERTY(QVariantMap userPrefs READ userPrefs NOTIFY sessionChanged)
    // The store's: the customer display's language.
    Q_PROPERTY(QString storeLanguage READ storeLanguage NOTIFY adminChanged)
    Q_PROPERTY(QString storeFloorPlan READ storeFloorPlan NOTIFY adminChanged)
    // Self-order kiosk: {on, toGo, ordering, idleSeconds, lastOrder: {number,
    // name, sent}}; and what guests can order: {families, items: [{id, name,
    // family, price, description, image, available, choices}]}.
    Q_PROPERTY(QVariantMap selfOrder READ selfOrderInfo NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap kioskMenu READ kioskMenu NOTIFY adminChanged)
    // A billboard (a TV around the store showing the guest-screen turn; signage only):
    // {slides: [the store's displaySlides lines], videos: {"<slide's path>": {name, size, modified}},
    //  logo, accent, storeName}. Never anything about a check or a customer.
    Q_PROPERTY(QVariantMap billboard READ billboard NOTIFY adminChanged)
    // Clocking in with more than one job: {who, jobs: [{role, name}]}, else empty.
    Q_PROPERTY(QVariantMap clockInJobs READ clockInJobs NOTIFY sessionChanged)
    Q_PROPERTY(QVariantMap cashTipsAsk READ cashTipsAsk NOTIFY sessionChanged)
    // Price check mode (PRICE CHECK button): {on, item: {name, price, upc, related: [{name, price,
    // upc, relation}]}}; scans show the item instead of ringing it in.
    Q_PROPERTY(QVariantMap priceCheck READ priceCheck NOTIFY sessionChanged)
    // ITEM RETURN: {on, step: "choose" | "scan" | "price", item: {id, name, upc, priceCents, price,
    // byWeight}, matches: [{id, name, price, upc}] (a name typed), reasons: [...]}; empty: closed.
    Q_PROPERTY(QVariantMap itemReturn READ itemReturn NOTIFY sessionChanged)
    // A void or comp waiting for its reason: {kind: "void" | "comp", what, reasons}.
    Q_PROPERTY(QVariantMap reasonAsk READ reasonAsk NOTIFY sessionChanged)
    // The Time Clock screen: who typed their PIN (not logged in), their status,
    // today's hours and their shifts; empty until someone does.
    Q_PROPERTY(QVariantMap timeClock READ timeClock NOTIFY sessionChanged)
    Q_PROPERTY(QVariantMap clockAsk READ clockAsk NOTIFY sessionChanged)
    // Receiving deliveries (managers): {vendors: [{id, name}], ingredients:
    // [{id, name, unit, onHand, cost, vendor}], recent: [{when, vendor,
    // invoice, items, total, by}]}.
    Q_PROPERTY(QVariantMap receiving READ receiving NOTIFY adminChanged)
    // Counting stock: {ingredients, vendors, showExpected, recent}.
    Q_PROPERTY(QVariantMap stockCounting READ stockCounting NOTIFY adminChanged)
    // Log Waste: {items, ingredients, reasons, today}.
    Q_PROPERTY(QVariantMap wasteLog READ wasteLog NOTIFY adminChanged)
    // The bar (managers): bottle goods for the shelf count, keg goods, Link pours to bottles' preview.
    Q_PROPERTY(QVariantMap barInventory READ barInventory NOTIFY adminChanged)
    // The draft lines and the keg on each (Change keg; anyone working). Follows the pours.
    Q_PROPERTY(QVariantMap draftLines READ draftLines NOTIFY dayChanged)
    // Ready to open, and what went wrong lately (managers).
    Q_PROPERTY(QVariantMap storeCheck READ storeCheck NOTIFY dayChanged)
    // Prep labels: {ingredients, printer}.
    Q_PROPERTY(QVariantMap prepLabels READ prepLabels NOTIFY adminChanged)
    // Shelf / price / cigar labels from any screen, printed by the label utility on the main computer:
    // {templates: [{name, size, product}], query, matches: [{id, name, price, upcs: [{label, code}]}],
    //  path: [group, category, brand], children: [{name, count}]} (the tree, browsed one level at a time).
    Q_PROPERTY(QVariantMap retailLabels READ retailLabels NOTIFY sessionChanged)
    // Quick Label (typed text on a label, printed by the label utility on the main computer):
    // {ready, rolls: [{key, name, size, printer}], roll, loading, preview, previewFor, previewBusy,
    //  previewError, printing, status, statusOk, maxLines, maxChars, maxCopies}. Sent only to a screen showing it.
    Q_PROPERTY(QVariantMap quickLabel READ quickLabel NOTIFY sessionChanged)
    // Finding checks: {query, loading, more, results: [{id, label, when,
    // server, customer, total, status}], selected: {..., lines, payments}}.
    Q_PROPERTY(QVariantMap checkSearch READ checkSearch NOTIFY sessionChanged)
    // Manager > Reports > Exceptions search (PosService::searchExceptions): {loading, filter, totals,
    // results (200 at a time), shown, count, more}. Sent to a tablet only while it shows the screen.
    Q_PROPERTY(QVariantMap exceptionSearch READ exceptionSearch NOTIFY sessionChanged)
    // Menu Builder > Mass Updates (PosService::massView): {active, canApply, total, count, chosen, page, pages,
    // rows (200 at a time), categories, brands, groups, subs, view, preview, last, sets, message}. Sent to a
    // tablet only while it shows the screen.
    Q_PROPERTY(QVariantMap massUpdate READ massUpdate NOTIFY adminChanged)
    // Mass Updates > Buydowns / Promotions (PosService::buydownsOpen): the definitions, the one being edited, a
    // report shown. Sent to a tablet only while it shows the screen.
    Q_PROPERTY(QVariantMap buydowns READ buydowns NOTIFY sessionChanged)
    // Mass Updates > System Discounts (PosService::sysDiscOpen): the definitions, the one being edited, Find's
    // matches, a report shown. Sent to a tablet only while it shows the screen.
    Q_PROPERTY(QVariantMap systemDiscounts READ systemDiscounts NOTIFY sessionChanged)
    // Mass Updates > Sampler Kits (PosService::kitsOpen): the kits, one being made or changed, Find's matches.
    Q_PROPERTY(QVariantMap kits READ kits NOTIFY sessionChanged)
    // Manager > Inventory > Transfers (PosService::transferOpen): {active, tab, storeCode, stores, to, note, lines,
    // total, choices, message, incoming, outgoing, waitingIn, receiving, queued, link}. Sent to a tablet only
    // while it shows the screen.
    Q_PROPERTY(QVariantMap transfers READ transfers NOTIFY adminChanged)
    // Manager > Inventory > Receive retail (PosService::recvOpen): {active, tab, vendors, categories, vendorId,
    // invoice, date, total, note, lines, totals, tie, ties, last, linking, choices, message, recent, from, until,
    // importFile}. Sent to a tablet only while it shows the screen.
    Q_PROPERTY(QVariantMap retailReceiving READ retailReceiving NOTIFY adminChanged)
    // Menu Builder's item card: the item's retail on hand (PosService::retailStockShow): {id, kept, family, text,
    // sealed, loose, parentUnit, singleUnit, packSize, parentName, singleName, value, message}.
    Q_PROPERTY(QVariantMap retailStockCard READ retailStockCard NOTIFY adminChanged)
    // Find My Printers (Manager -> Printers; findPrinters): {busy, done, found: [{host, port, answered,
    // printer, label}]} (printer: the name of the store's printer at that address, if one is; label: it's
    // one of the store's label printers, which is never sent anything), and slots: {receipt, kitchen, bar:
    // {name, where, network}} (what each is now).
    Q_PROPERTY(QVariantMap printerSearch READ printerSearch NOTIFY sessionChanged)
    // Find on the order screens (findItems): {query, count, limit, rev, items: [{id, name, price, available, byWeight,
    //  unit, number, upc, family, allergens}]} (the best 50 or as many as asked, best first; every word typed in the
    //  name, or a number / UPC).
    Q_PROPERTY(QVariantMap itemSearch READ itemSearch NOTIFY sessionChanged)
    // Manager -> Network: {role: main|single, term, terminals: [{name,
    // address, user, since}], standby: {address, since} | null, printers:
    // [{name, type, where, status: ok|failed|unknown, error, at}]}.
    Q_PROPERTY(QVariantMap network READ networkInfo NOTIFY dayChanged)
    // Find a Tablet: the store's tablets [{id, name, connected, lastSeen, lastSeenText, beeping,
    // from}] (sent only to a screen showing the list).
    Q_PROPERTY(QVariantList tablets READ tablets NOTIFY dayChanged)
    // Printers that need someone: [{id, name, problem, text, urgent}] (every screen).
    Q_PROPERTY(QVariantList printerAlerts READ printerAlerts NOTIFY dayChanged)
    // Modifiers being chosen for the item just ordered: {active, item, groups:
    // [{id, name, rule, chosen, done, options: [{index, name, price, chosen}]}]}.
    Q_PROPERTY(QVariantMap choosing READ choosingInfo NOTIFY checkChanged)
    Q_PROPERTY(QVariantMap weighing READ weighingInfo NOTIFY checkChanged)
    // The setup guide: {done, storeName, receiptHeader, logo, receiptLogo, foodTax,
    // alcoholTax, families, items, staff: [{name, role, sample}], samples} (managers).
    Q_PROPERTY(QVariantMap setup READ setupInfo NOTIFY adminChanged)
    // Sold-out (86'd) items: their ids and lower-case names.
    Q_PROPERTY(QStringList soldOut READ soldOut NOTIFY adminChanged)
    // Dishes an ingredient is running low for: item id (and lowercase name) -> how many can still be made.
    Q_PROPERTY(QVariantMap stockLeft READ stockLeft NOTIFY dayChanged)
    // The menu for the 86 list [{id, name, family, price, modifier, available}].
    Q_PROPERTY(QVariantList menuItems READ menuItems NOTIFY adminChanged)
    // The items for the order screens' menus: the menu less the retail-only categories (a price book
    // stays on the main computer; scans and lookups find those).
    Q_PROPERTY(QVariantList orderItems READ orderItems NOTIFY adminChanged)
    // Menu Builder's items: the menu less the retail-only categories' items, plus the one category it
    // has open, the item on its card (and that item's box or carton), and what its search finds
    // (setBuilderView). builderRevision changes when that list does: the screen reads the list only
    // then (a price book's department is thousands of items).
    Q_PROPERTY(QVariantList builderItems READ builderItems NOTIFY adminChanged)
    Q_PROPERTY(QString builderRevision READ builderRevision NOTIFY adminChanged)
    // Menu Builder's open price book department as a tree (brand > product group > sub group, as on the
    // Labels screen) and what its search found: {category, tree, path, asked, children [{name, count}],
    // count, total, shown, shownIds, showingItems, partial, levelTitle, note, search, found [ids], foundMore,
    // foundNote}. Its items come in builderItems.
    Q_PROPERTY(QVariantMap builderTree READ builderTree NOTIFY adminChanged)
    // The menu's categories, in order: [{id, name, color, periods, count, now}]
    // (now: on the menu at this hour).
    Q_PROPERTY(QVariantList menuCategories READ menuCategories NOTIFY adminChanged)
    // Every choice group: [{id, name, min, max, rule, askHow, menuItems, own,
    // options: [{name, price, included, kitchenName, kitchenHide}], usedBy: [names]}].
    Q_PROPERTY(QVariantList choiceGroups READ choiceGroups NOTIFY adminChanged)
    // Starter menus by kind of place: [{id, name, description, categories, items}].
    Q_PROPERTY(QVariantList menuTemplates READ menuTemplates NOTIFY adminChanged)
    // The menu checked for what would trip up service (the Menu Builder).
    Q_PROPERTY(QVariantList menuProblems READ menuProblems NOTIFY adminChanged)
    // The Menu Builder's last change, to undo ("" if none).
    Q_PROPERTY(QString menuUndoText READ menuUndoText NOTIFY adminChanged)
    // Cards taken offline that the bank declined once sent (managers): [{ref, checkId, text}].
    Q_PROPERTY(QVariantList cardAlerts READ cardAlerts NOTIFY adminChanged)
    // The current check's history [{time, who, what}].
    Q_PROPERTY(QVariantList checkHistory READ checkHistory NOTIFY checkChanged)
    Q_PROPERTY(QString checkFilter READ checkFilter WRITE setCheckFilter NOTIFY openChecksChanged)
    Q_PROPERTY(QVariantList kitchenTickets READ kitchenTickets NOTIFY kitchenChanged)
    Q_PROPERTY(QVariantList expoTickets READ expoTickets NOTIFY kitchenChanged)
    Q_PROPERTY(QVariantMap drawer READ drawerInfo NOTIFY drawerChanged)
    Q_PROPERTY(QVariantMap day READ dayInfo NOTIFY dayChanged)
    // Manager -> Dashboard: today so far (sales vs last week, labor, open
    // checks, kitchen times, who's on, best sellers, what's running low).
    Q_PROPERTY(QVariantMap dashboard READ dashboard NOTIFY dayChanged)
    // Today's loss alerts, newest first (managers only; PosService::lossAlertsNow):
    // [{id, at, time, kind, who, text, checkId, cents, new}].
    Q_PROPERTY(QVariantList lossAlerts READ lossAlerts NOTIFY dayChanged)
    // The profit coach's tips from the last 4 weeks (managers; PosService::coach): {tips: [{id, kind,
    // title, why, worth, worthText, item, price}], days} or {waiting} or {busy}.
    Q_PROPERTY(QVariantMap coach READ coach NOTIFY sessionChanged)
    // Today's opening and closing checklists: {opening: [{task, done, by, at}], closing: [...]}.
    Q_PROPERTY(QVariantMap checklists READ checklists NOTIFY dayChanged)
    Q_PROPERTY(QVariantList days READ days NOTIFY dayChanged)
    Q_PROPERTY(int adminRevision READ adminRevision NOTIFY adminChanged)
    // The store's pictures: [{name, ref ("store:logo.png"), hash, bytes, url}].
    Q_PROPERTY(QVariantList storeImages READ storeImages NOTIFY adminChanged)
    // The store's logo as a picture ref ("store:logo.png"), or "".
    Q_PROPERTY(QString storeLogo READ storeLogo NOTIFY adminChanged)
    // Changes when pictures do (bind to it with imageUrl()).
    Q_PROPERTY(int imageRevision READ imageRevision NOTIFY adminChanged)
    // The logged-in employee's card tips + gratuity not yet paid out.
    Q_PROPERTY(QString tipsOwed READ tipsOwed NOTIFY dayChanged)
    // This terminal's Screen layout setting: "phone", "standard" or "" (automatic).
    Q_PROPERTY(QString screenMode READ screenMode NOTIFY adminChanged)
    // This terminal's own look (Manager -> Terminals); empty: the store's.
    Q_PROPERTY(QString terminalLook READ terminalLook NOTIFY adminChanged)
    // This terminal's on-screen keyboard: "on", "off" or "" (automatic).
    Q_PROPERTY(QString terminalKeyboard READ terminalKeyboard NOTIFY adminChanged)
    Q_PROPERTY(QString terminalCustomerDisplay READ terminalCustomerDisplay NOTIFY adminChanged)
    // Orders opened on this screen start on this menu category (Terminals).
    Q_PROPERTY(QString terminalStartCategory READ terminalStartCategory NOTIFY adminChanged)
    // This terminal's card reader: "stripe", "simulated" or "" (none).
    Q_PROPERTY(QString cardReader READ terminalCardReader NOTIFY adminChanged)
    // The reader's connection token, when asked for: {seq, token, error}.
    Q_PROPERTY(QVariantMap readerToken READ readerToken NOTIFY sessionChanged)
    // A countertop reader taking a card for this screen: {status, amount,
    // readerLabel, test...}; empty when none.
    Q_PROPERTY(QVariantMap counterCharge READ counterCharge NOTIFY sessionChanged)
    // A receipt to print (where?) or email, offered after paying or asked
    // for: {checkId, label, total, printers, canEmail, email}; empty: none.
    Q_PROPERTY(QVariantMap receiptOffer READ receiptOffer NOTIFY sessionChanged)
    // A device pairing in progress (managers only): {active, code, until}.
    Q_PROPERTY(QVariantMap pairing READ pairingInfo NOTIFY adminChanged)
    // The store's meal periods: [{id, name, start (minutes after midnight)}].
    Q_PROPERTY(QVariantList mealPeriods READ mealPeriods NOTIFY adminChanged)
    // Bumps when an asynchronous query (report, admin records) has an answer.
    Q_PROPERTY(int queryRevision READ queryRevision NOTIFY queriesChanged)

public:
    // selectTable results.
    enum TableResult { TableFailed = 0, TableOpened = 1, TableNeedsGuests = 2, TableChooseCheck = 3 };
    Q_ENUM(TableResult)

    using Reply = std::function<void(const QVariant &result)>;

    explicit PosSession(QObject *parent = nullptr);

    // Run an operation by name (see PosService::invoke for the list).
    virtual void invoke(const QString &method, const QVariantList &args = {}, Reply reply = {}) = 0;
    // For screens: an operation whose answer comes back as answered(tag, result) (here, or from
    // the server on a tablet). The End of Day archive and the Exceptions search use it.
    Q_INVOKABLE void ask(const QString &tag, const QString &method, const QVariantList &args = {});
    // A page of an archived End of Day PDF (PosService::eodArchivePagePart), fetched a part at a
    // time and kept as a picture file here: archivePageLoaded(seq, page, pages, url, error).
    Q_INVOKABLE void loadArchivePage(qint64 seq, int page);

    virtual QString terminalName() const = 0;
    virtual bool online() const { return true; }
    virtual QVariantMap updateInfo() const { return {}; }
    // Fetch the store's update for this screen and open it (Android: the
    // installer asks to install it). Managers.
    Q_INVOKABLE virtual void getUpdate() {}
    // A tablet set up for ViewTouch (updateInfo "silent": it installs without asking anyone): fetch
    // the store's update by itself, no manager needed; Main.qml installs it (getUpdate) once nobody
    // is signed in. Does nothing while one is on its way or here, or after the store said no.
    Q_INVOKABLE virtual void autoUpdate() {}
    // A remote screen tells the store what its self-update is doing (Manager > Network shows it).
    Q_INVOKABLE virtual void reportUpdateState(const QString &state) { Q_UNUSED(state) }
    // A tablet tells the store about its Wireless debugging (Manager > Network shows it; the Pi's
    // vt-adb-ensure reads it from screens.json): {grant, adb, wifiAdb, port, tlsPort, tcpPort}.
    virtual void reportAdbState(const QVariantMap &state) { Q_UNUSED(state) }
    virtual bool loggedIn() const = 0;
    virtual QString userName() const = 0;
    virtual QString userRole() const = 0;
    virtual QStringList permissions() const = 0;
    virtual bool clockedIn() const = 0;
    virtual QString clockedInSince() const = 0;
    virtual QString storeName() const = 0;
    virtual QString storeZip() const = 0;
    virtual bool topRibbonShowWeather() const = 0;
    virtual QString currencySymbol() const = 0;
    virtual QStringList customColors() const = 0;
    // Price changes set for later: [{id, when ("Mon Oct 12, 6:00 AM"), label, count}].
    virtual QVariantList priceChanges() const = 0;
    virtual int pinLength() const = 0;
    virtual QString entry() const = 0;
    virtual QString entryAmount() const = 0;
    virtual int entryGuests() const = 0;
    virtual QString textEntry() const = 0;
    virtual QString pendingQualifier() const = 0;
    virtual int pendingQty() const = 0;
    virtual QString pendingTable() const = 0;
    virtual bool hasCheck() const = 0;
    virtual QVariantMap checkInfo() const = 0;
    virtual QVariantList lines() const = 0;
    virtual QVariantMap totals() const = 0;
    virtual QVariantList payments() const = 0;
    virtual qint64 selectedLine() const = 0;
    virtual qint64 selectedPayment() const = 0;
    virtual QVariantList deliveries() const = 0;
    virtual QVariantList drivers() const = 0;
    virtual QVariantMap floor() const = 0;
    virtual QVariantList openChecks() const = 0;
    virtual QVariantList openChecksShared() const { return {}; }
    virtual QVariantMap openChecksViewer() const { return {}; }
    // The two parts put together: each check with mine, current, forMe, mayOpen, busyOn.
    static QVariantList mergeOpenChecks(const QVariantList &shared, const QVariantMap &viewer);
    virtual QStringList popularItems() const = 0;
    virtual QStringList topSellers() const { return {}; }
    virtual QVariantList tableChecks() const = 0;
    virtual QString undoText() const = 0;
    virtual QVariantList closedChecks() const = 0;
    virtual QVariantList staff() const = 0;
    virtual QVariantList checkHistory() const = 0;
    virtual QVariantMap choosingInfo() const = 0;
    virtual QVariantMap weighingInfo() const = 0;
    virtual QVariantMap setupInfo() const = 0;
    virtual QString onBreakSince() const = 0;
    virtual int customerCount() const = 0;
    virtual QVariantList customerResults() const = 0;
    virtual QVariantMap customerInfo() const = 0;
    virtual QVariantMap giftCardInfo() const = 0;
    virtual QVariantMap waitlistInfo() const = 0;
    virtual QVariantMap customerPrompt() const = 0;
    virtual QVariantMap customerDuplicate() const = 0;
    virtual QVariantMap customerSync() const = 0;   // (temporary: pos_customer_sync.cpp)
    virtual QVariantMap serviceAsk() const = 0;   // {level, guest, drinks, item, reasons...}; {} when none
    virtual QVariantMap mixerAsk() const = 0;     // {active, lineId, item, mixers: [{index, name, price}], notes, chosen}
    virtual QVariantMap ageAsk() const = 0;     // an item waiting for the buyer's ID: {item, name, age, handNeedsManager}
    // {food, alcohol, merchandise, room (ppm), included, cashDiscountPercent}: Store Settings -> Taxes.
    virtual QVariantMap pricing() const = 0;
    virtual QVariantMap idChecks() const = 0;   // the store's ID check settings (Site Setup)   // {name, phone, email, matches: [{id, name, phone, email, why}]}
    virtual QVariantMap scheduleInfo() const = 0;
    virtual QString nextShift() const = 0;
    virtual QVariantMap rangeReport() const = 0;
    virtual QVariantMap approvalInfo() const = 0;
    virtual int autoLogoutMinutes() const = 0;
    virtual int phoneLockSeconds() const = 0;
    virtual QVariantList storeImages() const = 0;
    virtual QString storeLogo() const = 0;
    virtual int imageRevision() const { return adminRevision(); }
    // A picture this screen can show, as a URL: "store:logo.png" (the store's
    // pictures), "logo:" (the store's logo), a path, or qrc:/file:/http as is.
    Q_INVOKABLE virtual QString imageUrl(const QString &ref) const = 0;
    // A picture file on this computer, added to the store's pictures (managers):
    // returns its ref ("store:logo.png") at once; the store keeps it.
    Q_INVOKABLE QString addImageFile(const QString &fileOrUrl);
    // Pictures on this computer, for the touch picker, newest first:
    // [{path, name, folder}] from Pictures, Documents, Downloads and the
    // Desktop (each person's on a ViewTouch computer) and USB sticks.
    Q_INVOKABLE QVariantList pictureFiles() const;
    // On a ViewTouch computer: open the USB sticks plugged in (read-only) for
    // pictureFiles. False where it can't (then they're opened by the desktop).
    Q_INVOKABLE bool openUsbSticks();
    Q_INVOKABLE void removeStoreImage(const QString &ref) { invoke(QStringLiteral("removeStoreImage"), {ref}); }
    // "Logo Final.PNG" -> "store:logo-final.png" ("" if not a picture type).
    static QString storeImageRef(const QString &fileName);
    virtual int screenSaverMinutes() const = 0;
    virtual QString scanAddPermission() const = 0;
    virtual bool topRibbonEnabled() const = 0;
    virtual bool topRibbonShowTime() const = 0;
    virtual bool topRibbonShowBattery() const = 0;
    virtual bool topRibbonShowWifi() const = 0;
    virtual bool topRibbonShowCustomerCount() const = 0;
    virtual QVariantList kitchenStations() const = 0;
    virtual QString kitchenStation() const = 0;
    virtual QVariantList messages() const = 0;
    virtual QVariantList handoff() const = 0;
    // A screen that lost its server: the store's standby is there, ready.
    virtual bool standbyReady() const { return false; }
    virtual QString language() const = 0;
    virtual QVariantMap userPrefs() const = 0;
    virtual QString storeLanguage() const = 0;
    // Tonight's floor plan: the page every screen opens instead of the usual floor plan (empty: the usual one).
    virtual QString storeFloorPlan() const = 0;
    virtual QVariantMap selfOrderInfo() const = 0;
    virtual QVariantMap kioskMenu() const = 0;
    virtual QVariantMap billboard() const = 0;
    virtual QVariantMap clockInJobs() const = 0;
    // Just clocked out here: the cash tips they kept? ({who, punchId}; {} none)
    virtual QVariantMap cashTipsAsk() const = 0;
    virtual QVariantMap priceCheck() const = 0;
    virtual QVariantMap itemReturn() const = 0;
    virtual QVariantMap reasonAsk() const = 0;
    virtual QVariantMap timeClock() const = 0;
    virtual QVariantMap clockAsk() const = 0;   // clock in before selling / out after End of Day (ClockAskOverlay.qml)
    virtual QVariantMap receiving() const = 0;
    virtual QVariantMap stockCounting() const = 0;
    virtual QVariantMap wasteLog() const = 0;
    virtual QVariantMap barInventory() const = 0;
    virtual QVariantMap draftLines() const = 0;
    virtual QVariantMap storeCheck() const = 0;
    virtual QVariantMap prepLabels() const = 0;
    virtual QVariantMap retailLabels() const = 0;
    virtual QVariantMap quickLabel() const = 0;
    virtual QVariantMap checkSearch() const = 0;
    virtual QVariantMap exceptionSearch() const = 0;
    virtual QVariantMap massUpdate() const = 0;
    virtual QVariantMap buydowns() const = 0;
    virtual QVariantMap systemDiscounts() const = 0;
    virtual QVariantMap kits() const = 0;
    virtual QVariantMap transfers() const = 0;
    virtual QVariantMap retailReceiving() const = 0;
    virtual QVariantMap retailStockCard() const = 0;
    virtual QVariantMap itemSearch() const = 0;
    virtual QVariantMap printerSearch() const = 0;
    virtual QVariantMap networkInfo() const = 0;
    virtual QVariantList tablets() const = 0;
    virtual QVariantList printerAlerts() const = 0;
    virtual bool training() const = 0;
    virtual QVariantMap checklists() const = 0;
    virtual QVariantMap dashboard() const = 0;
    virtual QVariantList lossAlerts() const = 0;
    virtual QVariantMap coach() const = 0;
    virtual QVariantMap stockLeft() const = 0;
    virtual QStringList soldOut() const = 0;
    virtual QVariantList menuItems() const = 0;
    virtual QVariantList orderItems() const = 0;
    virtual QVariantList builderItems() const = 0;
    virtual QString builderRevision() const = 0;
    virtual QVariantMap builderTree() const = 0;
    virtual QVariantList menuCategories() const = 0;
    virtual QVariantList choiceGroups() const = 0;
    virtual QVariantList menuTemplates() const = 0;
    virtual QVariantList menuProblems() const = 0;
    virtual QString menuUndoText() const = 0;
    virtual QVariantList cardAlerts() const = 0;
    virtual QString checkFilter() const = 0;
    virtual QVariantList kitchenTickets() const = 0;
    virtual QVariantList expoTickets() const = 0;
    virtual QVariantMap drawerInfo() const = 0;
    virtual QVariantMap dayInfo() const = 0;
    virtual QVariantList days() const = 0;
    virtual int adminRevision() const = 0;
    virtual QString tipsOwed() const = 0;
    virtual QVariantList mealPeriods() const = 0;
    virtual QVariantMap pairingInfo() const = 0;
    virtual QString screenMode() const = 0;
    virtual QString terminalLook() const = 0;
    virtual QString terminalKeyboard() const = 0;
    virtual QString terminalCustomerDisplay() const = 0;   // Manager -> Terminals: "window" or ""
    virtual QString terminalStartCategory() const = 0;
    virtual QString terminalCardReader() const = 0;
    virtual QVariantMap readerToken() const = 0;
    virtual QVariantMap counterCharge() const = 0;
    virtual QVariantMap receiptOffer() const = 0;
    virtual int queryRevision() const { return 0; }

    virtual void selectLine(qint64 lineId) { invoke(QStringLiteral("selectLine"), {lineId}); }
    virtual void selectPayment(qint64 paymentId) { invoke(QStringLiteral("selectPayment"), {paymentId}); }
    virtual void setCheckFilter(const QString &label) { invoke(QStringLiteral("setCheckFilter"), {label}); }

    // --- queries ---------------------------------------------------------------
    Q_INVOKABLE bool can(const QString &permission) const { return permissions().contains(permission); }
    // "server" -> "Server" (in the screen's language).
    Q_INVOKABLE QString roleName(const QString &role) const;
    // Status of a table on the floor plan, from the open checks.
    Q_INVOKABLE QVariantMap tableStatus(const QString &label) const;
    int checksRevision() const { return checksRevision_; }
    // Other open checks at the current check's table, plus {id: 0, "New check"}.
    Q_INVOKABLE QVariantList splitTargets() const;
    // Reports and admin screens. Remote sessions answer from a cache and
    // bump queryRevision when the server's answer arrives.
    Q_INVOKABLE virtual QVariantMap report(const QString &id, qint64 dayId = 0) = 0;
    Q_INVOKABLE virtual QVariantList adminFields(const QString &panel) = 0;
    Q_INVOKABLE virtual QVariantList adminRecords(const QString &panel) = 0;
    Q_INVOKABLE virtual QVariantMap adminNewRecord(const QString &panel) = 0;

    QString formatCents(qint64 cents) const;

    // Every state property by name, as sent to remote terminals.
    QVariantMap snapshot() const;
    static const QStringList &stateKeys();

    // --- touch conveniences for widgets (fire and forget) ------------------------
    Q_INVOKABLE void pinKey(const QString &key) { invoke(QStringLiteral("pinKey"), {key}); }
    // A screen showing something big that's only sent when asked for
    // ("closedChecks"): on while it's shown. (On the main computer it's always there.)
    Q_INVOKABLE virtual void want(const QString &key, bool on) { Q_UNUSED(key) Q_UNUSED(on) }
    Q_INVOKABLE void entryKey(const QString &key) { invoke(QStringLiteral("entryKey"), {key}); }
    Q_INVOKABLE void adjustGuests(int delta) { invoke(QStringLiteral("adjustGuests"), {delta}); }
    Q_INVOKABLE void textKey(const QString &key) { invoke(QStringLiteral("textKey"), {key}); }
    Q_INVOKABLE void splitLine(qint64 targetCheckId, bool all = false) { invoke(QStringLiteral("splitLine"), {targetCheckId, all}); }
    Q_INVOKABLE void shareLine(int parts) { invoke(QStringLiteral("shareLine"), {parts}); }
    Q_INVOKABLE void splitEvenly(int ways) { invoke(QStringLiteral("splitEvenly"), {ways}); }
    Q_INVOKABLE void unshareLine() { invoke(QStringLiteral("unshareLine"), {}); }
    Q_INVOKABLE void printReceipt() { invoke(QStringLiteral("printReceipt")); }
    Q_INVOKABLE void noSale() { invoke(QStringLiteral("noSale")); }
    Q_INVOKABLE void openDrawerToCount() { invoke(QStringLiteral("openDrawerToCount")); }
    Q_INVOKABLE void openDrawerSession() { invoke(QStringLiteral("openDrawerSession")); }
    Q_INVOKABLE void countDrawer() { invoke(QStringLiteral("countDrawer")); }
    Q_INVOKABLE void countDrawerById(qint64 drawerId) { invoke(QStringLiteral("countDrawerById"), {drawerId}); }
    // How many of each bill and coin (drawer.denominations, in order); 0: mine.
    // change: the change fund under the drawer, how many of each bill and coin (or nothing).
    // otherCents: Other in the till (a check taken but not rung as its own payment).
    // keepGoing: a shift count (the drawer carries on with what was counted).
    Q_INVOKABLE void countDrawerPieces(qint64 drawerId, const QVariantList &counts, const QVariant &change = {},
                                       qint64 otherCents = 0, bool keepGoing = false, qint64 cardCents = -1,
                                       qint64 depositCents = 0)
    {
        invoke(QStringLiteral("countDrawerPieces"),
               {drawerId, QVariant(counts), change, otherCents, keepGoing, cardCents, depositCents});
    }
    // Open the store: start this terminal's drawer, the till and change fund counted bill by bill.
    Q_INVOKABLE void startDay(const QVariantList &till, const QVariantList &change, qint64 otherCents = 0,
                              bool filledIn = false)
    {
        invoke(QStringLiteral("startDay"), {QVariant(till), QVariant(change), otherCents, filledIn});
    }
    Q_INVOKABLE void skipOpening() { invoke(QStringLiteral("skipOpening")); }
    Q_INVOKABLE void endOfDay() { invoke(QStringLiteral("endOfDay")); }
    Q_INVOKABLE void saveExceptionTickets() { invoke(QStringLiteral("saveExceptionTickets")); }
    Q_INVOKABLE void xReport() { invoke(QStringLiteral("xReport")); }
    Q_INVOKABLE void togglePriceCheck() { invoke(QStringLiteral("togglePriceCheck")); }
    Q_INVOKABLE void closePriceCheck() { invoke(QStringLiteral("closePriceCheck")); }
    Q_INVOKABLE void startItemReturn() { invoke(QStringLiteral("startItemReturn")); }
    Q_INVOKABLE void itemReturnStep(const QString &step) { invoke(QStringLiteral("itemReturnStep"), {step}); }
    Q_INVOKABLE void itemReturnCode(const QString &code) { invoke(QStringLiteral("itemReturnCode"), {code}); }
    Q_INVOKABLE void itemReturnPick(const QString &itemId) { invoke(QStringLiteral("itemReturnPick"), {itemId}); }
    Q_INVOKABLE void addItemReturn(const QString &itemId, qint64 priceCents, int quantity, const QString &reason,
                                   const QString &upc)
    {
        invoke(QStringLiteral("addItemReturn"), {itemId, priceCents, quantity, reason, upc});
    }
    Q_INVOKABLE void cancelItemReturn() { invoke(QStringLiteral("cancelItemReturn")); }
    Q_INVOKABLE void printReport(const QString &id, qint64 dayId = 0) { invoke(QStringLiteral("printReport"), {id, dayId}); }
    Q_INVOKABLE void adminSave(const QString &panel, int index, const QVariantMap &record)
    {
        invoke(QStringLiteral("adminSave"), {panel, index, record});
    }
    Q_INVOKABLE void adminDelete(const QString &panel, int index) { invoke(QStringLiteral("adminDelete"), {panel, index}); }
    // station: only that printer's lines ("kitchen", "bar"); empty = all.
    Q_INVOKABLE void bumpTicket(qint64 checkId, qint64 sentAt, const QString &station = {})
    {
        invoke(QStringLiteral("bumpTicket"), {checkId, sentAt, station});
    }
    Q_INVOKABLE void recallTicket() { invoke(QStringLiteral("recallTicket")); }
    Q_INVOKABLE void setCustomer(const QVariantMap &customer) { invoke(QStringLiteral("setCustomer"), {customer}); }
    Q_INVOKABLE void setSeat(int seat) { invoke(QStringLiteral("setSeat"), {seat}); }
    // Another check at this table (a guest paying on their own), made current.
    // How many of a line (0: the selected one); − / + (a sent line: + is a new line); Again.
    Q_INVOKABLE void setLineQuantity(qint64 lineId, int quantity) { invoke(QStringLiteral("setLineQuantity"), {lineId, quantity}); }
    Q_INVOKABLE void lineMore(qint64 lineId = 0) { invoke(QStringLiteral("lineMore"), {lineId}); }
    Q_INVOKABLE void lineLess(qint64 lineId = 0) { invoke(QStringLiteral("lineLess"), {lineId}); }
    Q_INVOKABLE void repeatLine(qint64 lineId = 0) { invoke(QStringLiteral("repeatLine"), {lineId}); }
    // The touched item off the check (sent: a void, which may need a manager).
    Q_INVOKABLE void voidItem() { invoke(QStringLiteral("voidItem"), {}); }
    Q_INVOKABLE void errorCorrect() { invoke(QStringLiteral("errorCorrect"), {}); }
    Q_INVOKABLE void splitBySeat() { invoke(QStringLiteral("splitBySeat"), {}); }
    Q_INVOKABLE void printTableChecks() { invoke(QStringLiteral("printTableChecks"), {}); }
    Q_INVOKABLE void testPrinter(const QString &printerId, bool kickDrawer = false) { invoke(QStringLiteral("testPrinter"), {printerId, kickDrawer}); }
    // Manager -> Terminals: "This printer has the drawer" (Printers -> Cash drawer on, saved).
    Q_INVOKABLE void printerHasDrawer(const QString &printerId) { invoke(QStringLiteral("printerHasDrawer"), {printerId}); }
    Q_INVOKABLE void combineTableChecks() { invoke(QStringLiteral("combineTableChecks"), {}); }
    Q_INVOKABLE void anotherRound() { invoke(QStringLiteral("anotherRound"), {}); }
    Q_INVOKABLE void repeatRound() { invoke(QStringLiteral("repeatRound"), {}); }
    Q_INVOKABLE void sameAgain() { invoke(QStringLiteral("sameAgain"), {}); }
    Q_INVOKABLE void customDiscount(bool percent) { invoke(QStringLiteral("customDiscount"), {percent}); }
    // Time Clock: a PIN shows that person; then "in", "out" or "break"; Done forgets them.
    Q_INVOKABLE void timeClockStart(const QString &pin) { invoke(QStringLiteral("timeClockStart"), {pin}); }
    Q_INVOKABLE void timeClockAct(const QString &action) { invoke(QStringLiteral("timeClockAct"), {action}); }
    Q_INVOKABLE void clockOutPunch(qint64 punchId) { invoke(QStringLiteral("clockOutPunch"), {punchId}); }
    Q_INVOKABLE void timeClockRequestOff(const QString &date, const QString &reason) { invoke(QStringLiteral("timeClockRequestOff"), {date, reason}); }
    Q_INVOKABLE void timeClockGiveAway(qint64 shiftId) { invoke(QStringLiteral("timeClockGiveAway"), {shiftId}); }
    Q_INVOKABLE void timeClockTake(qint64 requestId) { invoke(QStringLiteral("timeClockTake"), {requestId}); }
    Q_INVOKABLE void timeClockCancelRequest(qint64 requestId) { invoke(QStringLiteral("timeClockCancelRequest"), {requestId}); }
    Q_INVOKABLE void tickChecklist(const QString &list, int index) { invoke(QStringLiteral("tickChecklist"), {list, index}); }
    Q_INVOKABLE void tickChecklistValue(const QString &list, int index, const QString &value) { invoke(QStringLiteral("tickChecklistValue"), {list, index, value}); }
    Q_INVOKABLE void saveHumidorReadings(const QVariantList &readings) { invoke(QStringLiteral("saveHumidorReadings"), {QVariant(readings)}); }
    Q_INVOKABLE void addSeparateDeposit(const QString &type, const QString &from, const QString &checkNumber, const QString &amount) { invoke(QStringLiteral("addSeparateDeposit"), {type, from, checkNumber, amount}); }
    Q_INVOKABLE void logDelivery(const QString &vendor, const QString &invoice, const QString &amount, const QString &paid) { invoke(QStringLiteral("logDelivery"), {vendor, invoice, amount, paid}); }
    Q_INVOKABLE void removeDelivery(qint64 id) { invoke(QStringLiteral("removeDelivery"), {id}); }
    Q_INVOKABLE void removeSeparateDeposit(qint64 id) { invoke(QStringLiteral("removeSeparateDeposit"), {id}); }
    Q_INVOKABLE void moveMenuItem(const QString &id, int by) { invoke(QStringLiteral("moveMenuItem"), {id, by}); }
    Q_INVOKABLE void addCustomColor(const QString &color) { invoke(QStringLiteral("addCustomColor"), {color}); }
    Q_INVOKABLE void setMenuItemColor(const QString &id, const QString &color) { invoke(QStringLiteral("setMenuItemColor"), {id, color}); }
    // The day's figures again (the dashboard, once a minute: labor keeps adding up).
    Q_INVOKABLE void refreshDay() { invoke(QStringLiteral("refreshDay"), {}); }
    // Phone orders: a regular's last order again; deliveries out with a driver, and back.
    // A card reader's connection token (answered in readerToken).
    Q_INVOKABLE void requestReaderToken() { invoke(QStringLiteral("requestReaderToken"), {}); }
    // A refund on a closed check (Find a Check): a manager's.
    Q_INVOKABLE void refundPayment(qint64 checkId, qint64 paymentId, qint64 cents, const QString &reason) { invoke(QStringLiteral("refundPayment"), {checkId, paymentId, cents, reason}); }
    Q_INVOKABLE void printReceiptOn(qint64 checkId, const QString &printerId) { invoke(QStringLiteral("printReceiptOn"), {checkId, printerId}); }
    Q_INVOKABLE void emailReceipt(qint64 checkId, const QString &email) { invoke(QStringLiteral("emailReceipt"), {checkId, email}); }
    Q_INVOKABLE void noReceipt() { invoke(QStringLiteral("noReceipt"), {}); }
    Q_INVOKABLE void cancelCounterCharge() { invoke(QStringLiteral("cancelCounterCharge"), {}); }
    Q_INVOKABLE void presentTestCard(bool decline) { invoke(QStringLiteral("presentTestCard"), {decline}); }
    Q_INVOKABLE void sameAsLastTime() { invoke(QStringLiteral("sameAsLastTime"), {}); }
    Q_INVOKABLE void sendOut(const QVariantList &checkIds, const QString &driverId) { invoke(QStringLiteral("sendOut"), {checkIds, driverId}); }
    Q_INVOKABLE void deliveryBack(qint64 checkId) { invoke(QStringLiteral("deliveryBack"), {checkId}); }
    // The host stand: seat a party (or walk-ins) at one or more tables, reserve
    // tables for a party, and mark tables clean or dirty.
    Q_INVOKABLE void seatPartyAt(qint64 partyId, const QStringList &tables, const QString &serverId = {}) { invoke(QStringLiteral("seatPartyAt"), {partyId, tables, serverId}); }
    Q_INVOKABLE void seatWalkIn(int size, const QStringList &tables, const QString &serverId = {}) { invoke(QStringLiteral("seatWalkIn"), {size, tables, serverId}); }
    Q_INVOKABLE void reserveTables(qint64 partyId, const QStringList &tables) { invoke(QStringLiteral("reserveTables"), {partyId, tables}); }
    Q_INVOKABLE void setTableState(const QString &table, const QString &state) { invoke(QStringLiteral("setTableState"), {table, state}); }
    Q_INVOKABLE void timeClockDone() { invoke(QStringLiteral("timeClockDone"), {}); }
    Q_INVOKABLE void undoLast() { invoke(QStringLiteral("undoLast"), {}); }
    Q_INVOKABLE void newTableCheck() { invoke(QStringLiteral("newTableCheck"), {}); }
    // Another open check made current, staying on this page (the table's checks).
    Q_INVOKABLE void switchCheck(qint64 checkId) { invoke(QStringLiteral("openCheck"), {checkId}); }
    Q_INVOKABLE void setCourse(int course) { invoke(QStringLiteral("setCourse"), {course}); }
    Q_INVOKABLE void fireCourse() { invoke(QStringLiteral("fireCourse")); }
    Q_INVOKABLE void fireCourseIn(int minutes) { invoke(QStringLiteral("fireCourseIn"), {minutes}); }
    Q_INVOKABLE void chooseOption(const QString &groupId, int index) { invoke(QStringLiteral("chooseOption"), {groupId, index}); }
    Q_INVOKABLE void chooseOptionAs(const QString &groupId, int index, const QString &qualifier) { invoke(QStringLiteral("chooseOptionAs"), {groupId, index, qualifier}); }
    Q_INVOKABLE void setChoice(const QString &groupId, int index, const QString &how) { invoke(QStringLiteral("setChoice"), {groupId, index, how}); }
    Q_INVOKABLE void saveCategory(const QVariantMap &record) { invoke(QStringLiteral("saveCategory"), {record}); }
    Q_INVOKABLE void moveCategory(const QString &id, int by) { invoke(QStringLiteral("moveCategory"), {id, by}); }
    Q_INVOKABLE void moveCategoryTo(const QString &id, int position) { invoke(QStringLiteral("moveCategoryTo"), {id, position}); }
    Q_INVOKABLE void moveMenuItemTo(const QString &id, int position) { invoke(QStringLiteral("moveMenuItemTo"), {id, position}); }
    Q_INVOKABLE void deleteCategory(const QString &id) { invoke(QStringLiteral("deleteCategory"), {id}); }
    Q_INVOKABLE void saveMenuItemCard(const QVariantMap &card) { invoke(QStringLiteral("saveMenuItemCard"), {card}); }
    Q_INVOKABLE void deleteMenuItemCard(const QString &id) { invoke(QStringLiteral("deleteMenuItemCard"), {id}); }
    Q_INVOKABLE void saveChoiceGroup(const QVariantMap &record) { invoke(QStringLiteral("saveChoiceGroup"), {record}); }
    Q_INVOKABLE void setItemSizes(const QString &itemId, const QVariantList &sizes) { invoke(QStringLiteral("setItemSizes"), {itemId, QVariant(sizes)}); }
    Q_INVOKABLE void setCategoryColors(const QVariantMap &colors) { invoke(QStringLiteral("setCategoryColors"), QVariantList{QVariant(colors)}); }
    Q_INVOKABLE void changeMenuItems(const QStringList &ids, const QVariantMap &changes) { invoke(QStringLiteral("changeMenuItems"), {ids, changes}); }
    Q_INVOKABLE void removeMenuItems(const QStringList &ids) { invoke(QStringLiteral("removeMenuItems"), QVariantList{QVariant(ids)}); }
    Q_INVOKABLE void schedulePrices(const QVariantList &prices, qint64 at, const QString &label) { invoke(QStringLiteral("schedulePrices"), {QVariant(prices), at, label}); }
    Q_INVOKABLE void cancelPriceChange(qint64 id) { invoke(QStringLiteral("cancelPriceChange"), {id}); }
    Q_INVOKABLE void setMenuPrices(const QVariantList &prices) { invoke(QStringLiteral("setMenuPrices"), QVariantList{QVariant(prices)}); }
    Q_INVOKABLE void duplicateMenuItem(const QString &id) { invoke(QStringLiteral("duplicateMenuItem"), {id}); }
    Q_INVOKABLE void applyMenuTemplate(const QString &id) { invoke(QStringLiteral("applyMenuTemplate"), {id}); }
    Q_INVOKABLE void cardForwarded(const QVariantMap &r) { invoke(QStringLiteral("cardForwarded"), {r}); }
    Q_INVOKABLE void seeCardAlert(const QString &ref) { invoke(QStringLiteral("seeCardAlert"), {ref}); }
    Q_INVOKABLE void reprintHeld(const QString &printerId) { invoke(QStringLiteral("reprintHeld"), {printerId}); }
    Q_INVOKABLE void undoMenuChange() { invoke(QStringLiteral("undoMenuChange")); }
    // The allergens, [{id, name}] in the screen's language; names of some ids.
    Q_INVOKABLE static QVariantList allergenList();
    static QStringList allergenNames(const std::vector<std::string> &ids);
    Q_INVOKABLE void setAllergies(const QStringList &ids) { invoke(QStringLiteral("setAllergies"), {ids}); }
    Q_INVOKABLE void importMenuFile(const QVariantMap &file) { invoke(QStringLiteral("importMenuFile"), {file}); }
    Q_INVOKABLE void importMenuRows(const QVariantList &rows, const QString &categoryId, bool updatePrices) { invoke(QStringLiteral("importMenuRows"), {rows, categoryId, updatePrices}); }
    Q_INVOKABLE void addMenuItemsFromText(const QString &categoryId, const QString &text) { invoke(QStringLiteral("addMenuItemsFromText"), {categoryId, text}); }
    Q_INVOKABLE void deleteChoiceGroup(const QString &id) { invoke(QStringLiteral("deleteChoiceGroup"), {id}); }
    Q_INVOKABLE void finishChoosing() { invoke(QStringLiteral("finishChoosing")); }
    Q_INVOKABLE void cancelChoosing() { invoke(QStringLiteral("cancelChoosing")); }
    Q_INVOKABLE void backupNow() { invoke(QStringLiteral("backupNow")); }
    Q_INVOKABLE void leaveSelfOrder(const QString &pin) { invoke(QStringLiteral("leaveSelfOrder"), {pin}); }
    // Hardware Configuration > Billboards: {enabled, mute, hours: [7, Monday first]} for one (managers).
    Q_INVOKABLE void setBillboard(const QString &name, const QVariantMap &settings) { invoke(QStringLiteral("setBillboard"), {name, settings}); }
    // Store Settings > Billboards: "deploy" ({pairPort, pairCode}), "restart" or "identify" one; remove one (a manager's PIN).
    Q_INVOKABLE void billboardAction(const QString &name, const QString &action, const QVariantMap &args = {}) { invoke(QStringLiteral("billboardAction"), {name, action, args}); }
    Q_INVOKABLE void removeBillboard(const QString &name, const QString &pin) { invoke(QStringLiteral("removeBillboard"), {name, pin}); }
    // Apply to...: its content copied to these billboards ("@guest": the guest screen).
    Q_INVOKABLE void applyBillboardContent(const QString &name, const QStringList &targets) { invoke(QStringLiteral("applyBillboardContent"), {name, targets}); }
    Q_INVOKABLE void clockInAs(const QString &role) { invoke(QStringLiteral("clockInAs"), {role}); }
    Q_INVOKABLE void setExpenseCategory(const QString &category) { invoke(QStringLiteral("setExpenseCategory"), {category}); }
    Q_INVOKABLE void receiveDelivery(const QVariantMap &delivery) { invoke(QStringLiteral("receiveDelivery"), {delivery}); }
    // {lines: [{ingredient, counted}]}: what's on the shelves.
    Q_INVOKABLE void saveStockCount(const QVariantMap &count) { invoke(QStringLiteral("saveStockCount"), {count}); }
    // {item | ingredient, qty, reason}: thrown away.
    Q_INVOKABLE void logWaste(const QVariantMap &waste) { invoke(QStringLiteral("logWaste"), {waste}); }
    // The bar: Link pours to bottles (and undo it), a shelf count in bottles ({lines: [{ingredient, count}]}),
    // Change keg ({line, keg, kicked, left}), a keg good ({beer, size, cost}), the keg allowance (%).
    Q_INVOKABLE void linkPours() { invoke(QStringLiteral("linkPours")); }
    Q_INVOKABLE void undoLinkPours() { invoke(QStringLiteral("undoLinkPours")); }
    // Bar & Kegs -> Import costs: a spreadsheet's text (CSV) read and shown (barInventory.costImport), then
    // applied or cancelled.
    Q_INVOKABLE void barCostImport(const QString &text) { invoke(QStringLiteral("barCostImport"), {text}); }
    Q_INVOKABLE void barCostImportApply() { invoke(QStringLiteral("barCostImportApply")); }
    Q_INVOKABLE void barCostImportCancel() { invoke(QStringLiteral("barCostImportCancel")); }
    Q_INVOKABLE void saveBarCount(const QVariantMap &count) { invoke(QStringLiteral("saveBarCount"), {count}); }
    Q_INVOKABLE void changeKeg(const QVariantMap &change) { invoke(QStringLiteral("changeKeg"), {change}); }
    Q_INVOKABLE void addKeg(const QVariantMap &keg) { invoke(QStringLiteral("addKeg"), {keg}); }
    Q_INVOKABLE void fillDraftLines() { invoke(QStringLiteral("fillDraftLines")); }
    Q_INVOKABLE void undoFillDraftLines() { invoke(QStringLiteral("undoFillDraftLines")); }
    Q_INVOKABLE void setKegAllowance(int percent) { invoke(QStringLiteral("setKegAllowance"), {percent}); }
    Q_INVOKABLE void problemsSeen() { invoke(QStringLiteral("problemsSeen")); }
    Q_INVOKABLE void alertsSeen() { invoke(QStringLiteral("alertsSeen")); }
    Q_INVOKABLE void coachNotNow(const QString &id) { invoke(QStringLiteral("coachNotNow"), {id}); }
    // Find My Printers: the printers on the store's network (printerSearch), a page on one of them saying
    // its address (to tell which is which), and one made the Receipts, Kitchen or Bar printer (kind
    // receipt | kitchen | bar; replace: yes to taking over that printer's place from another address).
    Q_INVOKABLE void findPrinters() { invoke(QStringLiteral("findPrinters")); }
    Q_INVOKABLE void printWhoAmI(const QString &host) { invoke(QStringLiteral("printWhoAmI"), {host}); }
    Q_INVOKABLE void useFoundPrinter(const QString &kind, const QString &host, bool replace = false)
    {
        invoke(QStringLiteral("useFoundPrinter"), {kind, host, replace});
    }
    // {ingredient | name, hours, count, note}.
    Q_INVOKABLE void printPrepLabels(const QVariantMap &labels) { invoke(QStringLiteral("printPrepLabels"), {labels}); }
    Q_INVOKABLE void findRetailLabels(const QString &query) { invoke(QStringLiteral("findRetailLabels"), {query}); }
    Q_INVOKABLE void findItems(const QString &text, int limit = 50) { invoke(QStringLiteral("findItems"), {text, limit}); }
    // What Menu Builder shows (builderItems): its open category, its search, the item on its card and
    // that item's parent UPC (its box or carton); `view`: {path, showItems, scope} (builderTree).
    Q_INVOKABLE void setBuilderView(const QString &categoryId, const QString &search, const QString &itemId,
                                    const QString &parentUpc, const QVariantMap &view = {})
    {
        if (view.isEmpty())   // (as older screens send it)
            invoke(QStringLiteral("setBuilderView"), {categoryId, search, itemId, parentUpc});
        else
            invoke(QStringLiteral("setBuilderView"), {categoryId, search, itemId, parentUpc, view});
    }
    Q_INVOKABLE void browseRetailLabels(const QStringList &path) { invoke(QStringLiteral("browseRetailLabels"), {path}); }
    // {template, items: [{upc, qty}]} (no items: qty of a label without product fields).
    Q_INVOKABLE void printRetailLabels(const QVariantMap &job) { invoke(QStringLiteral("printRetailLabels"), {job}); }
    Q_INVOKABLE void showRetailLabelItems(const QStringList &path) { invoke(QStringLiteral("showRetailLabelItems"), {path}); }
    Q_INVOKABLE void previewRetailLabel(const QVariantMap &job) { invoke(QStringLiteral("previewRetailLabel"), {job}); }
    Q_INVOKABLE void closeRetailLabelPreview() { invoke(QStringLiteral("closeRetailLabelPreview"), {}); }
    // Quick Label: the label rolls, a picture of the lines on a roll, printing them (copies 1-50), done.
    Q_INVOKABLE void quickLabelRolls() { invoke(QStringLiteral("quickLabelRolls")); }
    Q_INVOKABLE void quickLabelPreview(const QStringList &lines, const QString &roll)
    {
        invoke(QStringLiteral("quickLabelPreview"), {lines, roll});
    }
    Q_INVOKABLE void printQuickLabel(const QStringList &lines, const QString &roll, int copies)
    {
        invoke(QStringLiteral("printQuickLabel"), {lines, roll, copies});
    }
    Q_INVOKABLE void closeQuickLabel() { invoke(QStringLiteral("closeQuickLabel")); }
    // A TV button (directv command): the store's main computer works the TV; its answer comes as a notice.
    // ip and kind: the button's own TV (empty: the main computer's TV list has it).
    Q_INVOKABLE void directv(const QString &box, const QString &op, const QString &val, const QString &ip = {},
                             const QString &kind = {})
    {
        invoke(QStringLiteral("directv"), {box, op, val, ip, kind});
    }
    Q_INVOKABLE void searchChecks(const QString &query, int days = 365, int offset = 0) { invoke(QStringLiteral("searchChecks"), {query, days, offset}); }
    // Manager > Reports > Exceptions search (answers in exceptionSearch) and the End of Day archive.
    Q_INVOKABLE void searchExceptions(const QVariantMap &filter) { invoke(QStringLiteral("searchExceptions"), {filter}); }
    Q_INVOKABLE void moreExceptions() { invoke(QStringLiteral("moreExceptions")); }
    Q_INVOKABLE void printExceptionSearch() { invoke(QStringLiteral("printExceptionSearch")); }
    Q_INVOKABLE void checkEodArchive() { invoke(QStringLiteral("checkEodArchive")); }
    // Mass Updates (answers in massUpdate).
    Q_INVOKABLE void massView(const QVariantMap &view) { invoke(QStringLiteral("massView"), {view}); }
    Q_INVOKABLE void massClose() { invoke(QStringLiteral("massClose")); }
    Q_INVOKABLE void massChoose(const QStringList &ids, bool on) { invoke(QStringLiteral("massChoose"), {ids, on}); }
    Q_INVOKABLE void massChooseAll() { invoke(QStringLiteral("massChooseAll")); }
    Q_INVOKABLE void massChooseNone() { invoke(QStringLiteral("massChooseNone")); }
    Q_INVOKABLE void massChooseOnly(const QStringList &ids) { invoke(QStringLiteral("massChooseOnly"), {ids}); }
    Q_INVOKABLE void massPreview(const QVariantMap &action) { invoke(QStringLiteral("massPreview"), {action}); }
    Q_INVOKABLE void massPreviewPage(int page) { invoke(QStringLiteral("massPreviewPage"), {page}); }
    Q_INVOKABLE void massCancel() { invoke(QStringLiteral("massCancel")); }
    Q_INVOKABLE void massApply() { invoke(QStringLiteral("massApply")); }
    Q_INVOKABLE void massSetCell(const QString &itemId, const QString &field, const QString &value) { invoke(QStringLiteral("massSetCell"), {itemId, field, value}); }
    Q_INVOKABLE void massUndo() { invoke(QStringLiteral("massUndo")); }
    Q_INVOKABLE void massImport(const QVariantMap &file) { invoke(QStringLiteral("massImport"), {file}); }
    Q_INVOKABLE void massReviewWaiting() { invoke(QStringLiteral("massReviewWaiting")); }
    Q_INVOKABLE void massSetPriceZone(const QVariantMap &zone) { invoke(QStringLiteral("massSetPriceZone"), {zone}); }
    // Inventory transfers (answers in transfers).
    Q_INVOKABLE void storePriceDiscount() { invoke(QStringLiteral("storePriceDiscount")); }
    Q_INVOKABLE void transferOpen(const QString &tab) { invoke(QStringLiteral("transferOpen"), {tab}); }
    Q_INVOKABLE void transferClose() { invoke(QStringLiteral("transferClose")); }
    Q_INVOKABLE void transferScan(const QString &code) { invoke(QStringLiteral("transferScan"), {code}); }
    Q_INVOKABLE void transferFind(const QString &text) { invoke(QStringLiteral("transferFind"), {text}); }
    Q_INVOKABLE void transferAddItem(const QString &itemId, double qty) { invoke(QStringLiteral("transferAddItem"), {itemId, qty}); }
    Q_INVOKABLE void transferSetQty(int index, double qty, double loose = -1) { invoke(QStringLiteral("transferSetQty"), {index, qty, loose}); }
    Q_INVOKABLE void transferSetTo(const QString &store) { invoke(QStringLiteral("transferSetTo"), {store}); }
    Q_INVOKABLE void transferSetNote(const QString &note) { invoke(QStringLiteral("transferSetNote"), {note}); }
    Q_INVOKABLE void transferClear() { invoke(QStringLiteral("transferClear")); }
    Q_INVOKABLE void transferSend() { invoke(QStringLiteral("transferSend")); }
    Q_INVOKABLE void transferVoid(qint64 id) { invoke(QStringLiteral("transferVoid"), {id}); }
    Q_INVOKABLE void transferReprint(qint64 id) { invoke(QStringLiteral("transferReprint"), {id}); }
    Q_INVOKABLE void transferStartReceive(qint64 id) { invoke(QStringLiteral("transferStartReceive"), {id}); }
    Q_INVOKABLE void transferCount(int index, double qty, const QString &reason) { invoke(QStringLiteral("transferCount"), {index, qty, reason}); }
    Q_INVOKABLE void transferCheck(int index, bool on) { invoke(QStringLiteral("transferCheck"), {index, on}); }
    Q_INVOKABLE void transferAddMissing(int index, bool add) { invoke(QStringLiteral("transferAddMissing"), {index, add}); }
    Q_INVOKABLE void transferReceive() { invoke(QStringLiteral("transferReceive")); }
    Q_INVOKABLE void transferCancelReceive() { invoke(QStringLiteral("transferCancelReceive")); }
    Q_INVOKABLE void transferRange(const QString &from, const QString &until) { invoke(QStringLiteral("transferRange"), {from, until}); }
    // Retail on hand, a box / carton and its single as sealed + loose (answers in retailStockCard).
    Q_INVOKABLE void retailStockShow(const QString &itemId) { invoke(QStringLiteral("retailStockShow"), {itemId}); }
    Q_INVOKABLE void retailSetCount(const QString &itemId, double sealed, double loose) { invoke(QStringLiteral("retailSetCount"), {itemId, sealed, loose}); }
    Q_INVOKABLE void retailOpenParents(const QString &itemId, int count) { invoke(QStringLiteral("retailOpenParents"), {itemId, count}); }
    // Retail receiving (answers in retailReceiving).
    Q_INVOKABLE void recvOpen(const QString &tab) { invoke(QStringLiteral("recvOpen"), {tab}); }
    Q_INVOKABLE void recvClose() { invoke(QStringLiteral("recvClose")); }
    Q_INVOKABLE void recvSetHeader(const QVariantMap &header) { invoke(QStringLiteral("recvSetHeader"), {header}); }
    Q_INVOKABLE void recvScan(const QString &code) { invoke(QStringLiteral("recvScan"), {code}); }
    Q_INVOKABLE void recvFind(const QString &text) { invoke(QStringLiteral("recvFind"), {text}); }
    Q_INVOKABLE void recvSearch(const QString &text) { invoke(QStringLiteral("recvSearch"), {text}); }
    Q_INVOKABLE void recvAddItem(const QString &itemId, double perUom) { invoke(QStringLiteral("recvAddItem"), {itemId, perUom}); }
    Q_INVOKABLE void recvSetLine(int index, const QVariantMap &fields) { invoke(QStringLiteral("recvSetLine"), {index, fields}); }
    Q_INVOKABLE void recvRemoveLine(int index) { invoke(QStringLiteral("recvRemoveLine"), {index}); }
    Q_INVOKABLE void recvAddCharge(const QString &kind) { invoke(QStringLiteral("recvAddCharge"), {kind}); }
    Q_INVOKABLE void recvLinkStart(int index) { invoke(QStringLiteral("recvLinkStart"), {index}); }
    Q_INVOKABLE void recvLink(int index, const QString &itemId) { invoke(QStringLiteral("recvLink"), {index, itemId}); }
    Q_INVOKABLE void recvLeaveOut(int index, bool out) { invoke(QStringLiteral("recvLeaveOut"), {index, out}); }
    Q_INVOKABLE void recvQuickAdd(const QVariantMap &item) { invoke(QStringLiteral("recvQuickAdd"), {item}); }
    Q_INVOKABLE void recvClear() { invoke(QStringLiteral("recvClear")); }
    Q_INVOKABLE void recvSaveForLater() { invoke(QStringLiteral("recvSaveForLater")); }
    Q_INVOKABLE void recvReceive(bool anyway) { invoke(QStringLiteral("recvReceive"), {anyway}); }
    Q_INVOKABLE void recvConfirmCancel() { invoke(QStringLiteral("recvConfirmCancel")); }
    Q_INVOKABLE void recvOpenDraft(double id, bool takeOver) { invoke(QStringLiteral("recvOpenDraft"), {id, takeOver}); }
    Q_INVOKABLE void recvDeleteDraft(double id) { invoke(QStringLiteral("recvDeleteDraft"), {id}); }
    Q_INVOKABLE void recvShowReceived(double id) { invoke(QStringLiteral("recvShowReceived"), {id}); }
    Q_INVOKABLE void recvEditReceived(double id) { invoke(QStringLiteral("recvEditReceived"), {id}); }
    Q_INVOKABLE void recvAddToReceived(double id) { invoke(QStringLiteral("recvAddToReceived"), {id}); }
    Q_INVOKABLE void recvRange(const QString &from, const QString &until) { invoke(QStringLiteral("recvRange"), {from, until}); }
    Q_INVOKABLE void recvImportText(const QString &text, const QString &fileName) { invoke(QStringLiteral("recvImportText"), {text, fileName}); }
    Q_INVOKABLE void recvImportVendor(const QString &vendorId) { invoke(QStringLiteral("recvImportVendor"), {vendorId}); }
    Q_INVOKABLE void recvImportMap(const QString &field, int column) { invoke(QStringLiteral("recvImportMap"), {field, column}); }
    Q_INVOKABLE void recvImportMode(const QString &mode) { invoke(QStringLiteral("recvImportMode"), {mode}); }
    Q_INVOKABLE void recvImportShow(int invoice) { invoke(QStringLiteral("recvImportShow"), {invoice}); }
    Q_INVOKABLE void recvImportDecide(const QString &code, const QString &action, const QString &itemId) { invoke(QStringLiteral("recvImportDecide"), {code, action, itemId}); }
    Q_INVOKABLE void recvImportCommit() { invoke(QStringLiteral("recvImportCommit")); }
    Q_INVOKABLE void recvImportCancel() { invoke(QStringLiteral("recvImportCancel")); }
    // Buydowns / Promotions (answers in buydowns).
    Q_INVOKABLE void buydownsOpen(bool on) { invoke(QStringLiteral("buydownsOpen"), {on}); }
    Q_INVOKABLE void buydownNew(const QString &type) { invoke(QStringLiteral("buydownNew"), {type}); }
    Q_INVOKABLE void buydownEdit(const QString &id) { invoke(QStringLiteral("buydownEdit"), {id}); }
    Q_INVOKABLE void buydownCopy(const QString &id) { invoke(QStringLiteral("buydownCopy"), {id}); }
    Q_INVOKABLE void buydownSet(const QVariantMap &fields) { invoke(QStringLiteral("buydownSet"), {fields}); }
    Q_INVOKABLE void buydownAddItems(const QStringList &codes) { invoke(QStringLiteral("buydownAddItems"), {codes}); }
    Q_INVOKABLE void buydownAddChosen() { invoke(QStringLiteral("buydownAddChosen")); }
    Q_INVOKABLE void buydownAddStartingWith(const QString &text) { invoke(QStringLiteral("buydownAddStartingWith"), {text}); }
    Q_INVOKABLE void buydownRemoveItems(const QStringList &keys) { invoke(QStringLiteral("buydownRemoveItems"), {keys}); }
    Q_INVOKABLE void buydownSetPartCtn(const QString &key, double part) { invoke(QStringLiteral("buydownSetPartCtn"), {key, part}); }
    Q_INVOKABLE void buydownApply() { invoke(QStringLiteral("buydownApply")); }
    Q_INVOKABLE void buydownAbort() { invoke(QStringLiteral("buydownAbort")); }
    Q_INVOKABLE void buydownDelete(const QString &id) { invoke(QStringLiteral("buydownDelete"), {id}); }
    Q_INVOKABLE void buydownSetStoreTax(bool before) { invoke(QStringLiteral("buydownSetStoreTax"), {before}); }
    Q_INVOKABLE void buydownShowReport(const QString &kind, const QStringList &ids) { invoke(QStringLiteral("buydownShowReport"), {kind, ids}); }
    Q_INVOKABLE void buydownPrintReport() { invoke(QStringLiteral("buydownPrintReport")); }
    Q_INVOKABLE void buydownCloseReport() { invoke(QStringLiteral("buydownCloseReport")); }
    Q_INVOKABLE void buydownImport(const QVariantMap &file) { invoke(QStringLiteral("buydownImport"), {file}); }
    Q_INVOKABLE void buydownImportIlsa(const QVariantMap &file) { invoke(QStringLiteral("buydownImportIlsa"), {file}); }
    // System Discounts (answers in systemDiscounts).
    Q_INVOKABLE void sysDiscOpen(bool on) { invoke(QStringLiteral("sysDiscOpen"), {on}); }
    Q_INVOKABLE void sysDiscNew(const QString &kind = {}) { invoke(QStringLiteral("sysDiscNew"), {kind}); }
    Q_INVOKABLE void sysDiscEdit(const QString &id) { invoke(QStringLiteral("sysDiscEdit"), {id}); }
    Q_INVOKABLE void sysDiscCopy(const QStringList &ids, const QString &from, const QString &to, const QString &start, const QString &end) { invoke(QStringLiteral("sysDiscCopy"), {ids, from, to, start, end}); }
    Q_INVOKABLE void sysDiscSet(const QVariantMap &fields) { invoke(QStringLiteral("sysDiscSet"), {fields}); }
    Q_INVOKABLE void sysDiscSetLevel(int level, const QVariantMap &fields) { invoke(QStringLiteral("sysDiscSetLevel"), {level, fields}); }
    Q_INVOKABLE void sysDiscFind(const QString &text) { invoke(QStringLiteral("sysDiscFind"), {text}); }
    Q_INVOKABLE void sysDiscAddItems(const QStringList &codes) { invoke(QStringLiteral("sysDiscAddItems"), {codes}); }
    Q_INVOKABLE void sysDiscAddChosen() { invoke(QStringLiteral("sysDiscAddChosen")); }
    Q_INVOKABLE void sysDiscAddStartingWith(const QString &text) { invoke(QStringLiteral("sysDiscAddStartingWith"), {text}); }
    Q_INVOKABLE void sysDiscAddLinked() { invoke(QStringLiteral("sysDiscAddLinked")); }
    Q_INVOKABLE void sysDiscRemoveItems(const QStringList &keys) { invoke(QStringLiteral("sysDiscRemoveItems"), {keys}); }
    Q_INVOKABLE void sysDiscApply() { invoke(QStringLiteral("sysDiscApply")); }
    Q_INVOKABLE void sysDiscAbort() { invoke(QStringLiteral("sysDiscAbort")); }
    Q_INVOKABLE void sysDiscDelete(const QStringList &ids) { invoke(QStringLiteral("sysDiscDelete"), {ids}); }
    Q_INVOKABLE void sysDiscShowReport(const QStringList &ids) { invoke(QStringLiteral("sysDiscShowReport"), {ids}); }
    Q_INVOKABLE void sysDiscPrintReport() { invoke(QStringLiteral("sysDiscPrintReport")); }
    Q_INVOKABLE void sysDiscCloseReport() { invoke(QStringLiteral("sysDiscCloseReport")); }
    Q_INVOKABLE void sysDiscImport(const QVariantMap &file) { invoke(QStringLiteral("sysDiscImport"), {file}); }
    Q_INVOKABLE void sysDiscImportApply() { invoke(QStringLiteral("sysDiscImportApply")); }
    Q_INVOKABLE void sysDiscImportCancel() { invoke(QStringLiteral("sysDiscImportCancel")); }
    // Sampler kits (answers in kits).
    Q_INVOKABLE void kitsOpen(bool on) { invoke(QStringLiteral("kitsOpen"), {on}); }
    Q_INVOKABLE void kitEdit(const QString &itemId) { invoke(QStringLiteral("kitEdit"), {itemId}); }
    Q_INVOKABLE void kitFind(const QString &text) { invoke(QStringLiteral("kitFind"), {text}); }
    Q_INVOKABLE void kitAddParts(const QStringList &codes) { invoke(QStringLiteral("kitAddParts"), {codes}); }
    Q_INVOKABLE void kitAddChosen() { invoke(QStringLiteral("kitAddChosen")); }
    Q_INVOKABLE void kitSetQty(const QString &upc, const QString &qty) { invoke(QStringLiteral("kitSetQty"), {upc, qty}); }
    Q_INVOKABLE void kitSetPrint(bool on) { invoke(QStringLiteral("kitSetPrint"), {on}); }
    Q_INVOKABLE void kitApply() { invoke(QStringLiteral("kitApply")); }
    Q_INVOKABLE void kitAbort() { invoke(QStringLiteral("kitAbort")); }
    Q_INVOKABLE void kitUnmake(const QString &itemId) { invoke(QStringLiteral("kitUnmake"), {itemId}); }
    Q_INVOKABLE void printEodArchive(qint64 seq) { invoke(QStringLiteral("printEodArchive"), {seq}); }
    // Orders for later: ready at this time (ms since 1970; 0 = as soon as possible).
    Q_INVOKABLE void setDueAt(double at) { invoke(QStringLiteral("setDueAt"), {qint64(at)}); }
    Q_INVOKABLE void setKitchenStation(const QString &id) { invoke(QStringLiteral("setKitchenStation"), {id}); }
    // The setup guide's steps.
    Q_INVOKABLE void setupStore(const QString &name, const QString &lines) { invoke(QStringLiteral("setupStore"), {name, lines}); }
    Q_INVOKABLE void setupLogo(const QString &ref, bool onReceipts) { invoke(QStringLiteral("setupLogo"), {ref, onReceipts}); }
    Q_INVOKABLE void setupTaxes(double food, double alcohol) { invoke(QStringLiteral("setupTaxes"), {food, alcohol}); }
    Q_INVOKABLE void setupAddItem(const QString &name, double price, const QString &family)
    {
        invoke(QStringLiteral("setupAddItem"), {name, price, family});
    }
    Q_INVOKABLE void setupAddEmployee(const QString &name, const QString &role, const QString &pin)
    {
        invoke(QStringLiteral("setupAddEmployee"), {name, role, pin});
    }
    Q_INVOKABLE void setupRetireSamples() { invoke(QStringLiteral("setupRetireSamples")); }
    Q_INVOKABLE void setupFinish(bool done) { invoke(QStringLiteral("setupFinish"), {done}); }
    Q_INVOKABLE void selectFoundCheck(qint64 id) { invoke(QStringLiteral("selectFoundCheck"), {id}); }
    Q_INVOKABLE void reprintCheck(qint64 id, bool gift = false, bool withDob = false)
    {
        invoke(QStringLiteral("reprintCheck"), {id, gift, withDob});
    }
    Q_INVOKABLE void cancelClockIn() { invoke(QStringLiteral("cancelClockIn")); }
    Q_INVOKABLE void declareCashTips(const QString &amount) { invoke(QStringLiteral("declareCashTips"), {amount}); }
    Q_INVOKABLE void kioskStart(bool toGo) { invoke(QStringLiteral("kioskStart"), {toGo}); }
    Q_INVOKABLE void kioskAdd(const QString &itemId) { invoke(QStringLiteral("kioskAdd"), {itemId}); }
    Q_INVOKABLE void kioskRemove(qint64 lineId) { invoke(QStringLiteral("kioskRemove"), {lineId}); }
    Q_INVOKABLE void kioskFinish(const QVariantMap &guest) { invoke(QStringLiteral("kioskFinish"), {guest}); }
    Q_INVOKABLE void kioskCancel() { invoke(QStringLiteral("kioskCancel")); }
    Q_INVOKABLE void factoryReset(const QString &confirm) { invoke(QStringLiteral("factoryReset"), {confirm}); }
    Q_INVOKABLE void findCustomers(const QString &query) { invoke(QStringLiteral("findCustomers"), {query}); }
    Q_INVOKABLE void selectCustomer(const QString &id) { invoke(QStringLiteral("selectCustomer"), {id}); }
    Q_INVOKABLE void useCustomer(const QString &id = {}) { invoke(QStringLiteral("useCustomer"), {id}); }
    Q_INVOKABLE void forgetCustomer(const QString &id) { invoke(QStringLiteral("forgetCustomer"), {id}); }
    Q_INVOKABLE void saveCustomer(const QVariantMap &record) { invoke(QStringLiteral("saveCustomer"), {record}); }
    // TEMPORARY, remove when the corporate customer list exists (pos_customer_sync.cpp).
    Q_INVOKABLE void customerSyncSendAll() { invoke(QStringLiteral("customerSyncSendAll")); }
    Q_INVOKABLE void customerSyncResolve(const QString &key, const QString &choice) { invoke(QStringLiteral("customerSyncResolve"), {key, choice}); }
    Q_INVOKABLE void resolveCustomerDuplicate(const QString &choice, const QString &id = {}) { invoke(QStringLiteral("resolveCustomerDuplicate"), {choice, id}); }
    Q_INVOKABLE void sellGiftCard(const QString &number, qint64 amountCents = 0, const QString &purchasedBy = {}, const QString &issuedTo = {})
    {
        invoke(QStringLiteral("sellGiftCard"), {number, amountCents, purchasedBy, issuedTo});
    }
    Q_INVOKABLE void activateGiftCard(const QVariantMap &sale) { invoke(QStringLiteral("activateGiftCard"), {sale}); }
    Q_INVOKABLE void lookupGiftCard(const QString &number, bool ask = false) { invoke(QStringLiteral("lookupGiftCard"), {number, ask}); }
    Q_INVOKABLE void cashOutGiftCard() { invoke(QStringLiteral("cashOutGiftCard")); }
    Q_INVOKABLE void transferGiftCard(const QString &fromNumber, const QString &toNumber)
    {
        invoke(QStringLiteral("transferGiftCard"), {fromNumber, toNumber});
    }
    Q_INVOKABLE void payWithGiftCard(const QString &number = {}, qint64 amountCents = 0)
    {
        invoke(QStringLiteral("payWithGiftCard"), {number, amountCents});
    }
    Q_INVOKABLE void askForTip() { invoke(QStringLiteral("askForTip")); }
    Q_INVOKABLE void approve(const QString &pin) { invoke(QStringLiteral("approve"), {pin}); }
    // Ask the standby server to take over (a manager's PIN). Only screens
    // of a remote store have one.
    Q_INVOKABLE virtual void takeOver(const QString &pin) { Q_UNUSED(pin) }
    Q_INVOKABLE void sendMessage(const QString &to, const QString &text)
    {
        invoke(QStringLiteral("sendMessage"), {to, text});
    }
    // Posted until `until` (ms since 1970): shown to everyone it's for until then.
    Q_INVOKABLE void postMessage(const QString &to, const QString &text, double until)
    {
        invoke(QStringLiteral("sendMessage"), {to, text, qint64(until)});
    }
    Q_INVOKABLE void removeMessage(const QString &id) { invoke(QStringLiteral("removeMessage"), {id}); }
    // Find a Tablet: that tablet beeps and shows "Here I am" (about 2 minutes), or stops; this
    // screen was found (its "Here I am" tapped).
    Q_INVOKABLE void findTablet(const QString &terminalId) { invoke(QStringLiteral("findTablet"), {terminalId}); }
    Q_INVOKABLE void stopFindingTablet(const QString &terminalId) { invoke(QStringLiteral("stopFindingTablet"), {terminalId}); }
    Q_INVOKABLE void foundTablet() { invoke(QStringLiteral("foundTablet")); }
    Q_INVOKABLE void leaveHandoffNote(const QString &text) { invoke(QStringLiteral("leaveHandoffNote"), {text}); }
    Q_INVOKABLE void readHandoffNotes() { invoke(QStringLiteral("readHandoffNotes"), {}); }
    Q_INVOKABLE void cancelApproval() { invoke(QStringLiteral("cancelApproval")); }
    // The reason for the void or comp asked about (reasonAsk); empty: don't.
    Q_INVOKABLE void giveReason(const QString &reason) { invoke(QStringLiteral("giveReason"), {reason}); }
    // Edit mode saved: for the Changes report.
    void logPageEdits(const QStringList &added, const QStringList &removed, const QStringList &changed)
    {
        invoke(QStringLiteral("logPageEdits"), {added, removed, changed});
    }
    Q_INVOKABLE void setTraining(bool on) { invoke(QStringLiteral("setTraining"), {on}); }
    Q_INVOKABLE void redeemReward(int index) { invoke(QStringLiteral("redeemReward"), {index}); }
    Q_INVOKABLE void chargeHold(qint64 percentBp, qint64 tipCents) { invoke(QStringLiteral("chargeHold"), {percentBp, tipCents}); }
    Q_INVOKABLE void releaseHold() { invoke(QStringLiteral("releaseHold"), {}); }
    Q_INVOKABLE void applyCoupon(const QString &code) { invoke(QStringLiteral("applyCoupon"), {code}); }
    Q_INVOKABLE void removeCoupon(const QString &id) { invoke(QStringLiteral("removeCoupon"), {id}); }
    Q_INVOKABLE void customerJoin(const QString &phone, bool privacyAccepted = false) { invoke(QStringLiteral("customerJoin"), {phone, privacyAccepted}); }
    // Contests on the guest screen (pos_contest.cpp): entry {name, phone, email, guess, offers}.
    Q_INVOKABLE void contestEnter(const QString &contestId, qint64 checkId, const QVariantMap &entry) { invoke(QStringLiteral("contestEnter"), {contestId, checkId, entry}); }
    Q_INVOKABLE void contestLookup(const QString &contestId, qint64 checkId, const QString &phone, const QString &email) { invoke(QStringLiteral("contestLookup"), {contestId, checkId, phone, email}); }
    Q_INVOKABLE void contestOffer() { invoke(QStringLiteral("contestOffer")); }
    Q_INVOKABLE void contestPickWinner(const QString &contestId, bool again = false) { invoke(QStringLiteral("contestPickWinner"), {contestId, again}); }
    Q_INVOKABLE void contestClaimed(const QString &contestId) { invoke(QStringLiteral("contestClaimed"), {contestId}); }
    Q_INVOKABLE void printPrivacyNotice() { invoke(QStringLiteral("printPrivacyNotice")); }
    Q_INVOKABLE void verifyAgeScan(const QString &raw) { invoke(QStringLiteral("verifyAgeScan"), {raw}); }
    Q_INVOKABLE void verifyAgeHand(const QString &mmddyyyy, const QString &why) { invoke(QStringLiteral("verifyAgeHand"), {mmddyyyy, why}); }
    Q_INVOKABLE void cancelAgeCheck() { invoke(QStringLiteral("cancelAgeCheck")); }
    // Responsible service (the server decides; pos_over_service.cpp).
    Q_INVOKABLE void acknowledgeService() { invoke(QStringLiteral("acknowledgeService")); }
    Q_INVOKABLE void overrideService(const QString &pin, const QString &reason) { invoke(QStringLiteral("overrideService"), {pin, reason}); }
    Q_INVOKABLE void cancelService() { invoke(QStringLiteral("cancelService")); }
    Q_INVOKABLE void shareDrink(qint64 lineId, const QVariantList &seats) { invoke(QStringLiteral("shareDrink"), {lineId, seats}); }
    // The bar menu (pos_bar_menu.cpp): a pour rung with its notes (Neat, Rocks: their names); the mixer
    // asked for after a spirit (its index in the Mixers group, -1: no mixer) with the notes then.
    Q_INVOKABLE void orderPour(const QString &itemId, const QVariantList &notes) { invoke(QStringLiteral("orderPour"), {itemId, notes}); }
    Q_INVOKABLE void answerMixer(int index, const QVariantList &notes) { invoke(QStringLiteral("answerMixer"), {index, notes}); }
    Q_INVOKABLE void saveIdChecks(const QVariantMap &values) { invoke(QStringLiteral("saveIdChecks"), {values}); }
    // Menu Builder -> Price check: the store's cash discount % (Store Settings -> Taxes). Managers.
    Q_INVOKABLE void saveCashDiscount(double percent) { invoke(QStringLiteral("saveCashDiscount"), {percent}); }
    // Menu Builder -> Price check: what `price` comes to with the tax of `taxClass` (pricing()), and
    // back: the price for a round guest total (tax on top), or for `target` before tax (prices
    // include tax); `roundCents` 25/50/100 rounds. Retail with a cash discount (`cashPercent`, empty:
    // the store's): card and cash prices with tax, and a carton at 10 cash packs. With `cost`: the
    // margins before tax. Worked out here, in whole cents (core/price_check.hh), on any screen.
    Q_INVOKABLE QVariantMap priceFigures(const QString &price, const QString &taxClass, const QString &cost,
                                         const QString &target, int roundCents, bool retail,
                                         const QString &cashPercent = {}) const;
    Q_INVOKABLE void customerEmail(const QString &email, bool privacyAccepted = false) { invoke(QStringLiteral("customerEmail"), {email, privacyAccepted}); }
    Q_INVOKABLE void clockInHere(const QString &role) { invoke(QStringLiteral("clockInHere"), {role}); }
    Q_INVOKABLE void clockOutAfterClose(qint64 punchId) { invoke(QStringLiteral("clockOutAfterClose"), {punchId}); }
    Q_INVOKABLE void stillWorking() { invoke(QStringLiteral("stillWorking")); }
    Q_INVOKABLE void guestScreen(bool here) { invoke(QStringLiteral("guestScreen"), {here}); }
    Q_INVOKABLE void guestStep(const QString &step) { invoke(QStringLiteral("guestStep"), {step}); }
    Q_INVOKABLE void declinePhone() { invoke(QStringLiteral("declinePhone")); }
    Q_INVOKABLE void customerName(const QString &first, const QString &last) { invoke(QStringLiteral("customerName"), {first, last}); }
    Q_INVOKABLE void sendReceipt(const QString &how, const QString &to = {})
    {
        invoke(QStringLiteral("sendReceipt"), {how, to});
    }
    Q_INVOKABLE void expoBump(qint64 checkId, qint64 sentAt) { invoke(QStringLiteral("expoBump"), {checkId, sentAt}); }
    Q_INVOKABLE void expoRecall() { invoke(QStringLiteral("expoRecall")); }
    Q_INVOKABLE void requestForecast(int daysAhead) { invoke(QStringLiteral("requestForecast"), {daysAhead}); }
    // ILSA's sales history (PosService::requestLegacyReport...): answers in rangeReport.
    Q_INVOKABLE void requestLegacyReport(const QString &kind, const QString &from, const QString &to = {}, const QString &by = {},
                                         const QString &store = {})
    {
        invoke(QStringLiteral("requestLegacyReport"), {kind, from, to, by, store});
    }
    Q_INVOKABLE void printLegacyReport() { invoke(QStringLiteral("printLegacyReport")); }
    Q_INVOKABLE void setLegacyCashier(int sourceId, int number, const QString &employeeId, bool allStores = false)
    {
        invoke(QStringLiteral("setLegacyCashier"), {sourceId, number, employeeId, allStores});
    }
    Q_INVOKABLE void findLegacyReceipts(const QString &query, int offset = 0, const QString &store = {})
    {
        invoke(QStringLiteral("findLegacyReceipts"), {query, offset, store});
    }
    Q_INVOKABLE void selectLegacyReceipt(qint64 id) { invoke(QStringLiteral("selectLegacyReceipt"), {id}); }
    Q_INVOKABLE void reprintLegacyReceipt(qint64 id, bool withDob) { invoke(QStringLiteral("reprintLegacyReceipt"), {id, withDob}); }
    Q_INVOKABLE void requestRangeReport(const QString &id, const QString &period, const QString &from = {},
                                        const QString &to = {}, bool compare = false)
    {
        invoke(QStringLiteral("requestRangeReport"), {id, period, from, to, compare});
    }
    // Tobacco scan data (PosService::requestScanData...): answers in rangeReport.
    Q_INVOKABLE void requestScanData(const QString &weekEnding = {}) { invoke(QStringLiteral("requestScanData"), {weekEnding}); }
    Q_INVOKABLE void saveScanData(bool anyway = false) { invoke(QStringLiteral("saveScanData"), {anyway}); }
    Q_INVOKABLE void fillScanMakers(bool overwrite = false) { invoke(QStringLiteral("fillScanMakers"), {overwrite}); }
    Q_INVOKABLE void addShift(const QVariantMap &shift) { invoke(QStringLiteral("addShift"), {shift}); }
    Q_INVOKABLE void removeShift(qint64 id) { invoke(QStringLiteral("removeShift"), {id}); }
    Q_INVOKABLE void clockInEmployee(const QString &employeeId) { invoke(QStringLiteral("clockInEmployee"), {employeeId}); }
    Q_INVOKABLE void setScheduleWeek(int offset) { invoke(QStringLiteral("setScheduleWeek"), {offset}); }
    // kind: "percent" (value 1800 = 18%) | "amount" (cents) | "none"
    Q_INVOKABLE void customerTip(const QString &kind, qint64 value = 0)
    {
        invoke(QStringLiteral("customerTip"), {kind, value});
    }
    Q_INVOKABLE void addToWaitlist(const QVariantMap &party) { invoke(QStringLiteral("addToWaitlist"), {party}); }
    Q_INVOKABLE void addReservation(const QVariantMap &party) { invoke(QStringLiteral("addReservation"), {party}); }
    Q_INVOKABLE void updateParty(qint64 id, const QVariantMap &changes)
    {
        invoke(QStringLiteral("updateParty"), {id, changes});
    }
    Q_INVOKABLE void checkInParty(qint64 id) { invoke(QStringLiteral("checkInParty"), {id}); }
    Q_INVOKABLE void notifyParty(qint64 id) { invoke(QStringLiteral("notifyParty"), {id}); }
    Q_INVOKABLE void seatParty(qint64 id, const QString &table, const QString &serverId = {})
    {
        invoke(QStringLiteral("seatParty"), {id, table, serverId});
    }
    Q_INVOKABLE void partyGone(qint64 id, bool noShow = false) { invoke(QStringLiteral("partyGone"), {id, noShow}); }
    Q_INVOKABLE void payOnAccount(const QString &method, qint64 amountCents = 0)
    {
        invoke(QStringLiteral("payOnAccount"), {method, amountCents});
    }
    Q_INVOKABLE void chooseLine(qint64 lineId) { invoke(QStringLiteral("chooseLine"), {lineId}); }
    Q_INVOKABLE void setAvailable(const QString &itemId, bool available) { invoke(QStringLiteral("setAvailable"), {itemId, available}); }
    Q_INVOKABLE void transferCheck(const QString &employeeId) { invoke(QStringLiteral("transferCheck"), {employeeId}); }
    Q_INVOKABLE void moveCheck(const QString &table) { invoke(QStringLiteral("moveCheck"), {table}); }
    Q_INVOKABLE void mergeCheck(qint64 otherId) { invoke(QStringLiteral("mergeCheck"), {otherId}); }
    Q_INVOKABLE void reopenCheck(qint64 checkId) { invoke(QStringLiteral("reopenCheck"), {checkId}); }
    // percent: 15, 18, 20...; 0 = the keypad amount.
    Q_INVOKABLE void addTip(double percent) { invoke(QStringLiteral("addTip"), {qint64(percent * 100 + 0.5)}); }
    Q_INVOKABLE void setCashTip() { invoke(QStringLiteral("setCashTip"), {}); }
    Q_INVOKABLE void setGratuity(double percent) { invoke(QStringLiteral("setGratuity"), {qint64(percent * 100 + 0.5)}); }
    // kind: "payout" | "paidIn"
    Q_INVOKABLE void payout(const QString &kind) { invoke(QStringLiteral("payout"), {kind}); }
    Q_INVOKABLE void cashOutTips() { invoke(QStringLiteral("cashOutTips")); }
    Q_INVOKABLE void startPairing(bool standby = false) { invoke(QStringLiteral("startPairing"), {standby}); }
    Q_INVOKABLE void stopPairing() { invoke(QStringLiteral("stopPairing")); }
    // Tonight's floor plan for every screen (a manager; empty: back to the usual one).
    Q_INVOKABLE void setFloorPlan(const QString &pageId) { invoke(QStringLiteral("setFloorPlan"), {pageId}); }

signals:
    void answered(const QString &tag, const QVariant &result);
    void archivePageLoaded(qint64 seq, int page, int pages, const QString &url, const QString &error);
    void updateChanged();
    void sessionChanged();
    void entryChanged();
    void qualifierChanged();
    void checkChanged();
    void openChecksChanged();
    void kitchenChanged();
    void drawerChanged();
    void dayChanged();
    void adminChanged();
    void queriesChanged();
    void onlineChanged();
    void notice(const QString &message);
    void loggedInChanged(bool loggedIn);
    void checkClosed(qint64 checkId);
    // An item return left the sale owing the customer (a refund to give): the Retail screen goes to Pay.
    void refundToGive(qint64 checkId);
    // Another screen is looking for this one (Find a Tablet): {on, from (that screen), by (who),
    // seconds}. on false: stop.
    void findMe(const QVariantMap &info);

private:
    // tableStatus for every table at once: the open checks grouped by table
    // and the floor, made once (a floor plan asks for each of its tables),
    // until the open checks change or this burst of redrawing is done.
    struct TableData {
        QHash<QString, QVariantList> checks;   // dine-in checks by table
        QVariantMap floor;
        QHash<QString, QVariantMap> status;
    };
    mutable std::optional<TableData> tables_;
    int checksRevision_ = 0;
};

} // namespace vt::app
