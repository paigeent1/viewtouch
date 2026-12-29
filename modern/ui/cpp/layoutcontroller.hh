#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include "app/navigator.hh"
#include "app/pos_session.hh"
#include "cardreader.hh"
#include "editorcontroller.hh"
#include "layout/layout.hh"
#include "zonemodel.hh"

#include <QObject>
#include <QPointer>
#include <QSize>
#include <QTime>

#include <utility>
#include <QSet>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <memory>

namespace vt::storage { class LayoutStore; }
namespace vt::app { class IlsaSync; }

// Drives the page UI: owns the running layout and the navigator, publishes
// the current page to QML, and runs zone actions when touched. In edit mode
// it shows the editor's draft instead and ignores touches (the editor overlay
// handles them); the running layout only changes on saveEdits().
//
// Zone actions run in order through the POS session. A remote session
// answers later, so each action continues in its reply; a failed step, a
// page change, or entering edit mode ends the chain.
class LayoutController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by the application")

    Q_PROPERTY(QString pageId READ pageId NOTIFY pageChanged)
    Q_PROPERTY(QString pageName READ pageName NOTIFY pageChanged)
    Q_PROPERTY(QString pageKind READ pageKind NOTIFY pageChanged)
    Q_PROPERTY(QSize canvasSize READ canvasSize NOTIFY pageChanged)
    Q_PROPERTY(int pageGrid READ pageGrid NOTIFY pageChanged)
    Q_PROPERTY(QVariantMap background READ background NOTIFY pageChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY pageChanged)
    Q_PROPERTY(ZoneModel *zones READ zones CONSTANT)
    // The Customer Display page (id "customer-display"), for the guest's screen: its zones,
    // canvas and background, kept apart from the page this screen is showing.
    Q_PROPERTY(ZoneModel *guestZones READ guestZones CONSTANT)
    Q_PROPERTY(bool hasGuestPage READ hasGuestPage NOTIFY guestPageChanged)
    Q_PROPERTY(QSize guestCanvas READ guestCanvas NOTIFY guestPageChanged)
    Q_PROPERTY(QVariantMap guestBackground READ guestBackground NOTIFY guestPageChanged)
    // The cashier is working a sale here (Retail, an order page, Pay): only then does the guest's
    // screen show the check (not over the tables, Manager or Reports with a check still open).
    Q_PROPERTY(bool selling READ selling NOTIFY pageChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    // What a held button does: {title, text}; empty when nothing is explained.
    Q_PROPERTY(QVariantMap explanation READ explanation NOTIFY explanationChanged)
    Q_PROPERTY(bool editing READ editing NOTIFY editingChanged)
    // Screen saver: dimmed after no touches for a while (Store Settings).
    Q_PROPERTY(bool asleep READ asleep NOTIFY asleepChanged)
    Q_PROPERTY(int batteryLevel READ batteryLevel NOTIFY sysStatusChanged)
    Q_PROPERTY(bool batteryCharging READ batteryCharging NOTIFY sysStatusChanged)
    Q_PROPERTY(int wifiStrength READ wifiStrength NOTIFY sysStatusChanged)
    Q_PROPERTY(EditorController *editor READ editor NOTIFY editorChanged)
    Q_PROPERTY(vt::app::PosSession *pos READ pos NOTIFY posChanged)
    // This terminal's card reader (Manager -> Terminals -> Card reader).
    Q_PROPERTY(CardReader *cardReader READ cardReader CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // "phone": phone versions of pages (and phone-sized layouts) are shown;
    // "standard": pages as designed.
    Q_PROPERTY(QString formFactor READ formFactor NOTIFY formFactorChanged)
    // The screen stays on (tablets, registers); a phone's sleeps like a phone's.
    Q_PROPERTY(bool screenStaysOn READ screenStaysOn NOTIFY formFactorChanged)
    // Breakfast, lunch, dinner... now (zones can show only during one).
    Q_PROPERTY(QString mealPeriod READ mealPeriod NOTIFY mealPeriodChanged)
    // The theme's status colors (theme "status": tableMine, kitchenLate...).
    Q_PROPERTY(QVariantMap statusColors READ statusColors NOTIFY statusColorsChanged)
    // The menu category being shown (a self-filling menu with no category of
    // its own shows this one).
    Q_PROPERTY(QString menuCategory READ menuCategory WRITE setMenuCategory NOTIFY menuCategoryChanged)
    // The bar menu: only that category's items of this product group ("": those without one); undefined:
    // the whole category. Set with openCategoryGroup, cleared when the category changes.
    Q_PROPERTY(QVariant menuGroup READ menuGroup NOTIFY menuCategoryChanged)
    // The store's meal pages have category buttons placed by hand (new
    // items show up on none): the Menu Builder offers to switch them.
    Q_PROPERTY(bool menuScreensHandBuilt READ menuScreensHandBuilt NOTIFY menuScreensChanged)
    // Font families this screen can use: its own and the store's (installed here).
    Q_PROPERTY(QStringList fontFamilies READ fontFamilies NOTIFY fontsChanged)
    // The setup guide is showing (opens for managers until it's finished).
    Q_PROPERTY(bool setupOpen READ setupOpen NOTIFY setupOpenChanged)
    // The Choose Floor Plan window is showing (the chooseFloorPlan command).
    Q_PROPERTY(bool floorChooserOpen READ floorChooserOpen NOTIFY floorChooserChanged)
    // The Quick Label sheet is showing (the quickLabel command; the Labels screen's Quick Label button).
    Q_PROPERTY(bool quickLabelOpen READ quickLabelOpen NOTIFY quickLabelChanged)
    // The page has a × key (the retail register): what's typed shows in its empty space (QtyBox.qml).
    Q_PROPERTY(bool pageHasTimes READ pageHasTimes NOTIFY pageChanged)
    // This screen is ringing at the Retail register (its Pay screen included), not in hospitality.
    Q_PROPERTY(bool retailMode READ retailMode NOTIFY pageChanged)
    // Cashier Duty's Log Delivery / Separate Deposits sheet: "delivery", "deposit", or closed ("").
    Q_PROPERTY(QString dutySheet READ dutySheet NOTIFY dutySheetChanged)
    // The TV channel number pad is showing (the directvKeypad command; the DIRECTV pages' CH # key),
    // for which receiver (the button's box) and its title ("Channel for BAR 1").
    Q_PROPERTY(bool tvPadOpen READ tvPadOpen NOTIFY tvPadChanged)
    Q_PROPERTY(QString tvPadBox READ tvPadBox NOTIFY tvPadChanged)
    Q_PROPERTY(QString tvPadTitle READ tvPadTitle NOTIFY tvPadChanged)
    // Site Setup (sitesetup.cpp): goes up when this Pi's hardware settings or the last scan change.
    Q_PROPERTY(int siteRevision READ siteRevision NOTIFY siteChanged)

public:
    // --- Site Setup (sitesetup.cpp): this Pi's hardware, in ~/.config/viewtouch (vt-site) ---
    // {android, siteName, serverAddr, serverPort, thisAddress, scanner, scannerBaud,
    //  scannerPorts: [{path, label}], tablets: [{name, ip}], tvs: [{key, name, kind, ip}],
    //  guestDisplay, guestTouchPort, lastScan, lastScanAt}
    Q_INVOKABLE QVariantMap siteSettings() const;
    // Saves what's given (siteName, serverAddr, serverPort, scanner, scannerBaud, tablets). Admins.
    Q_INVOKABLE bool saveSiteSettings(const QVariantMap &values);
    // A program ViewTouch opened beside it (the Label Utility) is running: the register leaves the keyboard to it.
    Q_INVOKABLE bool labelUtilityOpen() const;
    // A site tool, in the background (the status line says how it went). Admins.
    //   check-tablets, push-tablets, scan-tvs, learn-touch, guest-on, guest-off, restart,
    //   touch-map (tie each touchscreen to its monitor again), register:<output> (that monitor is the
    //   register: vt-guest-display on <output>, ViewTouch restarts), best:<output> and
    //   mode:<output>:<WxH>:<rate> (that monitor's size and refresh rate, vt-screen-mode)
    Q_INVOKABLE void siteAction(const QString &action);
    // Screen check (Hardware Configuration > Screen check, sitesetup.cpp): what vt-screens --json last
    // found (outputs, register, guest, touch, problems; refreshScreens() looks again, then siteChanged)
    // plus what ViewTouch itself sees: qtScreens [{name, x, y, w, h, primary, model, windows: [title]}].
    Q_INVOKABLE QVariantMap screenCheck() const;
    Q_INVOKABLE void refreshScreens();
    // The screens checked by themselves: 20 s after start, then every 10 minutes (Pi only, when
    // vt-screens is there). A new problem puts "Screen check: ..." on the status line.
    void startScreenSelfCheck();
    // Guest screen pictures (Store Settings > Customer display > + Add a picture, sitesetup.cpp):
    // refreshGuestPictures() copies them from Dropbox > POS project > Guest Screen (vt-guest-pictures
    // list, in the background; siteChanged when done); guestPictures() is what it last found:
    // {folder, pictures: [{name, path, bytes, modified, where, kind: picture | video}], error, busy}.
    Q_INVOKABLE void refreshGuestPictures();
    Q_INVOKABLE QVariantMap guestPictures() const;
    // One of those pictures (a file in ~/.cache/vt-guest-pictures or ~/Pictures/Guest Screen, nowhere
    // else): made to fit 1920x1080, kept by the store as "guest-<name>.jpg" and added to the guest
    // screen's slides (Store Settings, saved as a manager's change). Returns its slide line
    // ("image:store:guest-<name>.jpg"), or "" (the status line says why). Managers.
    // A video (MP4, MOV, M4V) goes to addGuestVideo. onGuestList false (a billboard's own list,
    // Store Settings > Billboards): kept by the store, not added to the guest screen's slides.
    Q_INVOKABLE QString addGuestPicture(const QString &fileOrUrl, bool onGuestList = true);
    // A video from those folders (500 MB at most): copied as it is into ~/Pictures/Guest Screen (too
    // big for the store's pictures; in the background when it comes from the Dropbox copy) and added
    // to the slides as "video:<that path>", its sound off (guestslides.hh). Returns the line, or "".
    Q_INVOKABLE QString addGuestVideo(const QString &fileOrUrl, bool onGuestList = true);
    // A video slide's line with its sound on or off (Store Settings' Sound switch); others as they are.
    Q_INVOKABLE QString guestVideoSound(const QString &slide, bool sound) const;
    // The ILSA price book's automatic sync (Site Setup > ILSA price book; app/ilsa_sync.hh), on the
    // computer that serves the store (setIlsaSync from main): {available, on, busy, step, lastRun (ms),
    // result}; available false elsewhere. Sync now and On/Off: admins. siteChanged when it moves.
    Q_INVOKABLE QVariantMap ilsaSync() const;
    Q_INVOKABLE void ilsaSyncNow();
    Q_INVOKABLE void setIlsaSyncOn(bool on);
    Q_INVOKABLE QStringList ilsaSyncLog() const;
    void setIlsaSync(vt::app::IlsaSync *sync);
    int siteRevision() const { return siteRevision_; }

    // Persists a layout; false (with a message) when it could not.
    using Saver = std::function<bool(const vt::layout::Layout &, QString *error)>;

    explicit LayoutController(vt::layout::Layout layout, QObject *parent = nullptr);
    ~LayoutController() override;

    // Where saveEdits() goes. setStore() saves to a local database; a remote
    // terminal sends the layout to its server instead. Neither: edits apply
    // in memory only (tests, --layout).
    void setStore(vt::storage::LayoutStore *store);
    void setSaver(Saver saver) { saver_ = std::move(saver); }

    // Pages were changed elsewhere (another terminal saved): run them now.
    // While editing, the draft is kept; the new pages show when leaving
    // without saving.
    void replaceLayout(vt::layout::Layout layout);

    // The POS session that zone actions and widgets operate on. Not owned.
    // Without one, POS actions only show a status message (layout-only use).
    void setPos(vt::app::PosSession *pos);
    CardReader *cardReader() { return &cardReader_; }
    vt::app::PosSession *pos() const { return pos_; }

    QString pageId() const { return nav_.current(); }
    QString pageName() const;
    QString pageKind() const;
    QSize canvasSize() const;
    int pageGrid() const;
    QVariantMap background() const;
    bool canGoBack() const { return nav_.canGoBack(); }
    ZoneModel *zones() { return &zones_; }
    ZoneModel *guestZones() { return &guestZones_; }
    bool hasGuestPage() const { return guestCanvas_.isValid(); }
    QSize guestCanvas() const { return guestCanvas_; }
    QVariantMap guestBackground() const { return guestBackground_; }
    bool selling() const;
    QString statusText() const { return status_; }
    bool editing() const { return editing_; }
    bool asleep() const { return asleep_; }
    int batteryLevel() const { return batteryLevel_; }
    bool batteryCharging() const { return batteryCharging_; }
    int wifiStrength() const { return wifiStrength_; }
    Q_INVOKABLE void pollSysStatus();
    // The touch that wakes the screen does nothing else (Main.qml's dim layer takes it).
    Q_INVOKABLE void wake();
    // Find a Tablet: this screen is being looked for - loud beeps (a tablet: at alarm volume, the
    // screen woken) until off, or `seconds` (findalarm.cpp). FindMeOverlay.qml shows "Here I am".
    Q_INVOKABLE void findMeAlarm(bool on, int seconds = 120);
    // The guest screen asks something of them (their ID, a drawing): two soft notes (findalarm.cpp).
    Q_INVOKABLE void guestChime();
    void setScreenSaverForTesting(int ms) { sleepOverrideMs_ = ms; restartSleep(); }
    EditorController *editor() const { return editor_; }
    bool busy() const { return pending_ > 0; }

    // The running layout, and what is on screen (draft while editing).
    const vt::layout::Layout &layout() const { return layout_; }
    const vt::layout::Layout &activeLayout() const;

    // Meal period for index jumps. Follows the clock and the store's meal
    // periods (checked every minute) unless set here.
    void setMealPeriod(const QString &period);
    // With the built-in periods, or with a session's mealPeriods list.
    static QString mealPeriodAt(QTime time);
    static QString mealPeriodAt(const QVariantList &periods, QTime time);

    QString formFactor() const { return formFactor_; }
    bool screenStaysOn() const { return formFactor_ != u"phone"; }
    // The screen turned off (the app went to the background) and back on: a
    // phone whose screen was off phoneLockSeconds or more asks for a PIN again.
    void screenOff();
    void screenOn();
    QString mealPeriod() const { return nav_.mealPeriod(); }
    QVariantMap statusColors() const { return statusColors_; }
    QStringList fontFamilies() const;
    bool setupOpen() const { return setupOpen_; }
    // After the next login, this page instead of their start page ("setup":
    // the setup guide). The home screen of a ViewTouch computer opens
    // ViewTouch on Menu, Staff, Printers... this way.
    void setAfterLogin(const QString &pageId) { afterLogin_ = pageId; }
    Q_INVOKABLE void openSetup();
    Q_INVOKABLE void closeSetup();
    // The store's fonts that came in, installed for this screen.
    void installStoreFonts();
    // A zone's "showWhen" rules hold now (login, check, check type, meal period, screen).
    bool ruleShows(const QJsonObject &rule) const;
    // Force "phone" or "standard" (command line); empty: the terminal's
    // setting, else automatic.
    void setFormFactorOverride(const QString &formFactor);
    // Tests: the idle log-out after `ms` instead of the store's minutes.
    void setIdleTimeoutForTesting(int ms) { idleOverrideMs_ = ms; restartIdle(); }
    // Automatic: a window whose shorter side is under 600 (logical pixels,
    // Android's phone/tablet line) is a phone. On for Android.
    void setAutoFormFactor(bool on);
    Q_INVOKABLE void windowResized(qreal width, qreal height);
    // Every table in the pages, for the phone table list: [{name, seats}].
    Q_INVOKABLE QVariantList tables() const;
    // The floor plans with tables, [{id, name}]: the floor (role "tables")
    // first, then in the order of its tabs, then any others.
    Q_INVOKABLE QVariantList floorPlans() const;
    // Tonight's floor plan (the store's setting, PosSession::storeFloorPlan) when it is still a floor plan
    // page here; else the usual one (the page with role "tables"). Where "the floor plan" opens.
    QString floorHome() const;
    // The Choose Floor Plan window: "Normal (as built)" first (value ""), then every floor plan page
    // (kind "tables", not a phone or tablet version) by name: [{value, text, current}].
    Q_INVOKABLE QVariantList floorPlanChoices() const;
    bool floorChooserOpen() const { return floorChooserOpen_; }
    // A manager's touch in it: every screen uses that plan ("": the usual one); the window closes.
    Q_INVOKABLE void chooseFloorPlan(const QString &pageId);
    Q_INVOKABLE void closeFloorChooser();
    bool quickLabelOpen() const { return quickLabelOpen_; }
    Q_INVOKABLE void closeQuickLabel();
    bool pageHasTimes() const;
    bool retailMode() const { return retailMode_; }
    QString dutySheet() const { return dutySheet_; }
    Q_INVOKABLE void openDutySheet(const QString &which);   // "": closed
    // The TV channel number pad (owner at HCA 2026-11-21): up to kTvPadDigits digits, tuned with the
    // same directv command the channel buttons send (so a tablet's goes through the main computer).
    static constexpr int kTvPadDigits = 4;
    bool tvPadOpen() const { return tvPadOpen_; }
    QString tvPadBox() const { return tvPadBox_; }
    QString tvPadIp() const { return tvPadIp_; }
    QString tvPadKind() const { return tvPadKind_; }
    QString tvPadTitle() const { return tvPadTitle_; }
    // Tune: refused (false, said on the status line, the pad stays) for nothing typed, more than
    // kTvPadDigits digits or anything but digits; else sends directv tune and closes the pad.
    Q_INVOKABLE bool tvPadTune(const QString &digits);
    Q_INVOKABLE void closeTvPad();
    // The channel's name when it's one of the DIRECTV pages' channels ("206" -> "ESPN"), else "".
    Q_INVOKABLE QString tvChannelName(const QString &digits) const;
    // This screen's own build, for Store Settings -> About ("screen.version").
    Q_INVOKABLE QString screenBuild() const;
    // One plan's tables and pieces (walls, doors...), {x, y, w, h, zones:
    // [{kind, label, x, y, w, h, rot, shape, props}]}: the box they fill.
    Q_INVOKABLE QVariantMap floorPlan(const QString &pageId) const;

    // Save the report on screen as "csv" or "pdf" in the export folder.
    // A PDF is also shown on this screen (pdfView, PdfViewOverlay.qml).
    Q_INVOKABLE void exportReport(const QVariantMap &report, const QString &format);
    // The report PDF on screen: {file, title, pages: [file: urls], error}; empty: none.
    Q_PROPERTY(QVariantMap pdfView READ pdfView NOTIFY pdfViewChanged)
    QVariantMap pdfView() const { return pdfView_; }
    Q_INVOKABLE void closePdfView();
    Q_INVOKABLE void printPdfView();   // on the reports' printer (PosService::printPdfPages)
    // Print on Reports and in the End of Day archive. Going to a full-page printer, it first asks one or two
    // sides (printAsk, PrintSidesSheet.qml: {title, printer, sides: the usual}); a receipt printer prints at once.
    Q_INVOKABLE void printReport(const QString &id, double dayId, const QString &title);
    Q_INVOKABLE void printArchive(double seq, const QString &title);
    Q_PROPERTY(QVariantMap printAsk READ printAsk NOTIFY printAskChanged)
    QVariantMap printAsk() const { return printAsk_; }
    Q_INVOKABLE void answerPrintAsk(int sides);   // 1 or 2; 0: not printed after all
    // A menu to print (Menu Builder -> Print Menu…), from the menu as it is
    // now. options: {title, subtitle, categories: [ids] (empty: all),
    // columns, pictures, descriptions, soldOut (list them too), paper:
    // "letter" | "a4"}. Saved as a PDF in the exports folder; returns it.
    Q_INVOKABLE QString printMenu(const QVariantMap &options);
    // Its first page as a picture to look at (a file: url), and how many pages.
    Q_INVOKABLE QString menuPreview(const QVariantMap &options, int width);
    Q_INVOKABLE int menuPages(const QVariantMap &options);
    void setExportDirectory(const QString &dir) { exportDir_ = dir; }

    // Change the choices of an unsent item: opens the Choose page for it.
    Q_INVOKABLE void chooseLine(qint64 lineId);
    // Modifier choices done: back to the menu once the required ones are made.
    Q_INVOKABLE void finishChoosing();

    Q_INVOKABLE void activate(const QString &zoneId);
    // Order a menu item as an Add Item button would (menuGrid panels).
    // clearTyped: the typed text cleared too (the Find page, ready for the next).
    Q_INVOKABLE void orderItem(const QString &itemId, bool clearTyped = false);
    // The Draft page: a pour of itemId from a draft line (checked by the main computer, then as orderItem).
    Q_INVOKABLE void orderDraft(const QString &lineId, const QString &itemId);
    // Ready-made looks: [{id, name, colors: [background, buttons, panels, text, accent]}],
    // with two made from the store logo's colors when there is one.
    Q_INVOKABLE QVariantList looks() const;
    // Recolor the theme with a look: in edit mode one undo step (Save keeps
    // it); otherwise saved at once (managers: the setup guide).
    Q_INVOKABLE bool applyLook(const QString &id);
    // Small choices a panel keeps while pages are rebuilt (a menuGrid's family...).
    Q_INVOKABLE QVariant widgetState(const QString &key) const { return widgetState_.value(key); }
    Q_INVOKABLE void setWidgetState(const QString &key, const QVariant &value) { widgetState_.insert(key, value); }
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void jumpToPage(const QString &pageId);
    Q_INVOKABLE void goHome();
    Q_INVOKABLE bool jumpTo(const QString &pageId);
    // A category's items: the menu page (role "menu", else "menu-all") on it.
    Q_INVOKABLE bool openCategory(const QString &categoryId);
    // The bar menu's tiles: a category's items of one product group ("": those without one).
    Q_INVOKABLE bool openCategoryGroup(const QString &categoryId, const QString &group);
    // A pour from the bar's pour picker, rung as an Add Item button rings it, with its notes (Neat, Rocks).
    Q_INVOKABLE void orderPour(const QString &itemId, const QVariantList &notes);
    bool menuScreensHandBuilt() const;
    // The meal pages made self-filling, in the page editor (one step: look it
    // over, then Save, or Undo); false when there's nothing to switch or
    // this person may not edit pages.
    Q_INVOKABLE bool switchToSelfFillingMenu();
    // A spreadsheet saved as CSV, on this device: {items: [{row, name, price,
    // category, description, onIt}], problems, columns, error}.
    Q_INVOKABLE QVariantMap readMenuFile(const QUrl &file) const;
    // The whole menu as a file (Exports, or the folder set for them), for
    // Import... at another store.
    Q_INVOKABLE void exportMenu();
    // Mass Updates: a change set applied here as a file (Exports, or the folder set for them), for another
    // store's Store Updating > Import; and such a file read on this device ({error} or the file's contents).
    Q_INVOKABLE void exportChangeSet(const QString &id);
    Q_INVOKABLE QVariantMap readChangeSetFile(const QUrl &file) const;
    // Buydowns / Promotions: one definition as a file for another store (its UPCs), and reading one.
    Q_INVOKABLE void exportBuydown(const QString &id);
    Q_INVOKABLE QVariantMap readBuydownFile(const QUrl &file) const;
    // System Discounts: an import file (ILSA's running discounts, from vt-ilsa-sysdisc).
    Q_INVOKABLE QVariantMap readSystemDiscountFile(const QUrl &file) const;
    // A spreadsheet saved as CSV read on this device (Bar & Kegs -> Import costs): {text} or {error}.
    Q_INVOKABLE QVariantMap readCsvFile(const QUrl &file) const;
    // A ready-made picture for an item: the emoji drawn big into a PNG the
    // store keeps ("store:emoji-1f32e.png"); "" if it can't be.
    Q_INVOKABLE QString emojiPicture(const QString &emoji);
    // Pages of buttons placed by hand that an item's button can go on:
    // [{id, name, has}] (has: one for `itemId` is there already).
    Q_INVOKABLE QVariantList handBuiltPages(const QString &itemId) const;
    // A button for the item on that page, like its other item buttons, in
    // the next free place; saved like the page editor saves.
    Q_INVOKABLE bool addItemButton(const QString &pageId, const QString &itemId, const QString &label);
    // An item taken off the menu: its buttons on pages built by hand go too
    // (saved like the page editor saves). Returns how many.
    Q_INVOKABLE int removeItemButtons(const QString &itemId);
    // Something a panel keeps while this screen shows other pages (a card
    // not saved yet); take() hands it back once and forgets it.
    Q_INVOKABLE void keep(const QString &key, const QVariant &value) { if (value.isValid()) kept_.insert(key, value); else kept_.remove(key); }
    Q_INVOKABLE QVariant take(const QString &key) { return kept_.take(key); }
    QString menuCategory() const { return menuCategory_; }
    QVariant menuGroup() const { return menuGroup_; }
    void setMenuCategory(const QString &id);
    // Holding a button: what it does, in plain words, instead of doing it.
    Q_INVOKABLE void explain(const QString &zoneId);
    Q_INVOKABLE void clearExplanation();
    QVariantMap explanation() const { return explanation_; }
    QString describeAction(const vt::layout::Action &action) const;
    // Pages to start on, for the admin forms: [{value: id, text: name}], empty first.
    // Pages to choose from (an empty first entry); only "floor": the floor
    // plans (pages that show the tables, the seating screen too), not their
    // phone versions.
    Q_INVOKABLE QVariantList pageChoices(const QString &only = {}) const;
    // Where the screen rests with nobody logged in: the login page, or the
    // Time Clock on a terminal set to it.
    QString loginPage() const;
    void restAtLoginPage();
    // Switch pages without remembering the current one (editor page list).
    Q_INVOKABLE bool showPage(const QString &pageId);
    Q_INVOKABLE bool triggerHotkey(const QString &key);
    // On the order screen, a keyboard's digits then Enter ring in the item
    // with that number (Backspace, Escape). True: the key was used.
    Q_INVOKABLE bool numberKey(const QString &key);
    // What a barcode scanner read (keys too fast for a person, then Enter):
    // an item's barcode or number rings it in on the order screens; else a
    // coupon or a gift card (PosService::scanCode). A receipt's barcode ("R-5012") opens that check on
    // Find a check (PosService::openReceiptCode), never an item.
    bool takeCameraToField() { return std::exchange(cameraToField_, false); }
    Q_INVOKABLE void scanned(const QString &code);
    Q_INVOKABLE void openNewItemWithBarcode(const QString &code, const QString &itemType = QStringLiteral("retail"));
    Q_INVOKABLE void submitScanAddPin(const QString &pin, const QString &code, const QString &itemType = QStringLiteral("retail"));
    // A command by name, as a button would run it ("holdCard").
    Q_INVOKABLE void command(const QString &name, const QVariantMap &args = {}) { runCommand(name, args, [](bool) {}); }

    // Widget entry points.
    Q_INVOKABLE void selectTable(const QString &label);
    // The host stand's Pay This Table: the table's check, on the Pay screen
    // (several checks there: the list, to pick one).
    Q_INVOKABLE void payTable(const QString &label);
    Q_INVOKABLE void openCheck(qint64 checkId);
    Q_INVOKABLE void login();

    // F1 / "Edit Pages" / --edit: the only way in from the UI. Needs the
    // layout.edit permission when a POS session is attached.
    Q_INVOKABLE bool requestEditMode();
    // Unchecked, for C++ only (tests). Deliberately not Q_INVOKABLE, so no
    // page or widget can skip the permission check.
    void enterEditMode();
    // Persist the draft and make it the running layout; stays in edit mode.
    Q_INVOKABLE bool saveEdits();
    // Leave edit mode, saving first when `save` (and staying if saving fails).
    Q_INVOKABLE bool leaveEditMode(bool save);

signals:
    void pdfViewChanged();
    void printAskChanged();
    void pageChanged();
    void guestPageChanged();
    void formFactorChanged();
    // A manager asked to close ViewTouch (the closeApp command).
    void closeRequested();
    void unrecognizedBarcode(const QString &code);
    void statusChanged();
    void explanationChanged();
    void editingChanged();
    void asleepChanged();
    void sysStatusChanged();
    void mealPeriodChanged();
    void statusColorsChanged();
    void menuCategoryChanged();
    void menuScreensChanged();
    void fontsChanged();
    void setupOpenChanged();
    void floorChooserChanged();
    void quickLabelChanged();
    void dutySheetChanged();
    void tvPadChanged();
    void siteChanged();
    // The back of a license was scanned (the ID check has it).
    void idCardScanned();
    // A camera scan asked for by a search field (scanCameraField): the code goes to that field.
    void cameraCode(const QString &code);
    // A command for the widgets on the page (kitchenStation, kitchenAllDay...).
    void widgetCommand(const QString &name, const QVariantMap &args);
    void editorChanged();
    void posChanged();
    void busyChanged();
    void itemAdded(const QString &item);
    void commandRequested(const QString &name, const QVariantMap &args);

private:
    void notOnFile(const QString &code);   // after scanned(): no item has it
    using Done = std::function<void(bool ok)>;

    void runChain(QList<vt::layout::Action> actions, int index, QString startPage);
    void runAction(const vt::layout::Action &action, Done done);
    void runCommand(const QString &name, const QVariantMap &args, Done done);
    // invoke() on the session, counted as pending until answered.
    void call(const QString &method, const QVariantList &args, std::function<void(const QVariant &)> then);
    bool navigate(vt::app::Navigator::Mode mode, const QString &target = {});
    bool mayOpen(const QString &pageId);
    QString rolePage(const QString &role) const;
    void onLoggedInChanged(bool loggedIn);
    void onDraftChanged();
    void ensureCurrentPageExists();
    void refresh();
    void setStatus(const QString &text);
    const vt::layout::Page *currentPage() const { return activeLayout().page(nav_.current()); }
    // What this screen shows for the current page: its phone version, or
    // the phone template with the page's own zones laid out in its content
    // area (moved), or the page itself.
    struct Shown {
        QString pageId;
        QSize canvas;
        QList<vt::layout::Layout::PlacedZone> zones;
        QHash<const vt::layout::Zone *, QRect> moved;   // reflowed: rect on this screen
    };
    Shown shown() const;
    void updateFormFactor();
    QString formFactor_ = QStringLiteral("standard");
    QString formFactorOverride_;
    bool timeClockScreen_ = false;   // --screen timeClock
    bool autoFormFactor_ = false;
    bool phoneSizedWindow_ = false;
    QString exportDir_;
    void showPdf(const QString &file, const QString &title, bool bothSides);
    QVariantMap pdfView_;
    // Prints with `method` and `args` + the sides; asks for them first on a full-page printer.
    void printAsking(const QString &method, const QVariantList &args, const QString &title, int usual, bool archive);
    QVariantMap printAsk_;
    QString printMethod_;
    QVariantList printArgs_;
    std::shared_ptr<QTemporaryDir> pdfPages_;   // the drawn pages, while they're shown

    vt::layout::Layout layout_;
    vt::app::Navigator nav_;
    ZoneModel zones_;
    ZoneModel guestZones_;
    QSize guestCanvas_;
    QVariantMap guestBackground_;
    void refreshGuest();
    QString status_;
    int siteRevision_ = 0;
    QVariantMap screens_;        // vt-screens --json, last look
    bool screensBusy_ = false;
    QTimer screenCheckTimer_;
    QTimer *findAlarmEnd_ = nullptr;   // Find a Tablet: the beeping ends by itself
    QObject *chime_ = nullptr;         // guestChime
    QObject *findSound_ = nullptr;     // what plays it (findalarm.cpp)
    vt::app::IlsaSync *ilsaSync_ = nullptr;
    QString screenProblemsSaid_;   // the problems last put on the status line (said once each)
    QVariantMap guestPictures_;    // vt-guest-pictures list, last look
    bool guestPicturesBusy_ = false;
    QString lastScan_;
    qint64 lastScanAt_ = 0;
    qint64 lastIdScanAt_ = 0;
    QString lastSwipe_;       // a magnetic stripe card's number, and when (both tracks: once)
    qint64 lastSwipeAt_ = 0;
    bool cameraToField_ = false;   // the next camera scan fills a search field (cameraCode)
    // The pages in this terminal's own look (Manager -> Terminals), when it has one.
    std::optional<vt::layout::Layout> lookedLayout_;
    QString lookedId_;
    void updateTerminalLook();
    QVariantMap explanation_;
    QString typedNumber_;
    // While leaving edit mode the editor object outlives `editing_` briefly,
    // so QML panels unload before the editor they bind to goes away.
    QPointer<EditorController> editor_;
    bool editing_ = false;
    QTimer mealTimer_;
    // Idle log-out: restarted by every touch, key or click (eventFilter).
    QTimer idleTimer_;
    QElapsedTimer offSince_;
    QTimer sleepTimer_;
    QVariantMap statusColors_;
    QString menuCategory_;
    QVariant menuGroup_;
    QVariantMap widgetState_;
    bool setupOpen_ = false;
    bool floorChooserOpen_ = false;
    bool quickLabelOpen_ = false;
    QString dutySheet_;
    bool tvPadOpen_ = false;
    QString tvPadBox_;
    QString tvPadTitle_;
    // The pad button's own TV address and type (args ip, kind; empty: the main computer's TV list).
    QString tvPadIp_;
    QString tvPadKind_;
    // The floor plan this screen last took as home (floorHome()): a manager choosing another moves
    // home there, for a screen whose home it was (not one with its own start page).
    QString floorHomeId_;
    bool floorChosenHere_ = false;
    void followFloorPlan();
    QString afterLogin_;
    // This screen's mode the last time someone was logged in: the Retail register or hospitality (the
    // floor, the menus). A login lands back in it when the terminal has no Start screen (owner 2026-11-09).
    bool retailMode_ = false;
    void noteMode();
    QString retailPage() const;
    QSet<QString> installedFonts_;   // by content hash
    bool asleep_ = false;
    int batteryLevel_ = -1;
    bool batteryCharging_ = false;
    int wifiStrength_ = 100;
    int sleepOverrideMs_ = 0;
    void restartSleep();
    void sleepTimeout();
    int idleOverrideMs_ = 0;
    void restartIdle();
    void idleTimeout();
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
private:
    bool mealPeriodFixed_ = false;
    void updateMealPeriod();
    Saver saver_;
    QVariantMap kept_;
    CardReader cardReader_;
    int readerTokenSeq_ = 0;   // the last connection token handed to the reader
    void applyCustomerDisplay();
    void takeCard(const QString &tenderId, Done done);
    void cardTaken(const QVariantMap &result);
    // Cards approved while the store couldn't be reached: sent when it can.
    QList<QVariantMap> unsentCards_;
    void sendUnsentCards();
    void saveUnsentCards();
    void loadUnsentCards();
    vt::app::PosSession *pos_ = nullptr;
    int pending_ = 0;
};
