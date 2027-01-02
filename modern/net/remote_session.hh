#pragma once

#include "app/pos_session.hh"
#include "layout/layout.hh"
#include "net/discovery.hh"
#include "net/pairing.hh"

#include <QHash>
#include <QJsonObject>
#include <QSslSocket>
#include <QTimer>

#include <memory>

namespace vt::net {

class LineChannel;
class UpdateDownload;
struct UpdateTicket;

// A terminal whose POS session lives on a server. Mirrors the session state
// the server sends, forwards operations, and reconnects on its own when the
// connection drops (the server then starts a fresh, logged-out session).
// It connects as a paired device (setCredentials); a server that refuses
// the key (the device was unpaired) ends the retrying with `rejected`.
class RemoteSession : public app::PosSession {
    Q_OBJECT

public:
    explicit RemoteSession(QString terminalName, QObject *parent = nullptr);
    // The server, silent this long (after pinging), is gone; checked every
    // `checkMs` (tests: short).
    void setWatchdog(qint64 silentMs, int checkMs) { silentMs_ = silentMs; watchdog_.setInterval(checkMs); }
    // What this screen is set up as (vtmodern-setup): "selfOrder" or "timeClock".
    // The server takes it when Manager -> Terminals hasn't said otherwise.
    void setRequestedScreen(const QString &screen) { requestedScreen_ = screen; }
    ~RemoteSession() override;

    void setCredentials(const Credentials &credentials);
    const Credentials &credentials() const { return credentials_; }
    void connectTo(const QString &host, quint16 port);
    bool isConnected() const { return welcomed_; }
    bool isRejected() const { return rejected_; }
    // Where to look for a server that moved (tests use their own port).
    void setDiscoveryPort(quint16 port) { discoveryPort_ = port; }
    // Wait (processing events) until the server has welcomed us.
    bool waitForWelcome(int msec);

    // Pages from the server (on connect and after other terminals save).
    const layout::Layout &layout() const { return layout_; }
    // Send edited pages to the server. The answer comes as layoutSaved.
    void saveLayout(const layout::Layout &layout);

    void invoke(const QString &method, const QVariantList &args = {}, Reply reply = {}) override;
    void want(const QString &key, bool on) override;

    // The name the server knows this device by (it was paired under it).
    QString terminalName() const override
    {
        const QString server = v(u"terminalName").toString();
        return server.isEmpty() ? terminal_ : server;
    }
    QVariantMap updateInfo() const override;
    void getUpdate() override;
    void autoUpdate() override;
    void reportUpdateState(const QString &state) override;
    void reportAdbState(const QVariantMap &state) override;
    // Tablet care (net/tablet_care.hh): the tablet's health ({battery, charging, rssi, uptime, restarts,
    // reconnects}) and its own log lines, for the store's Network page, screens.json and tablet-logs.
    void reportHealth(const QVariantMap &health);
    void sendLog(const QStringList &lines);
    // Since when this screen has been without the store (0: connected); from when it started if never.
    qint64 offlineSince() const { return welcomed_ ? 0 : offlineSince_; }
    // Give up the connection (or the try under way) and connect again from scratch, looking for the
    // store on the network too (Reconnecting for minutes).
    void reconnectFresh();
    bool online() const override { return welcomed_; }
    bool loggedIn() const override { return v(u"loggedIn").toBool(); }
    QString userName() const override { return v(u"userName").toString(); }
    QString userRole() const override { return v(u"userRole").toString(); }
    QStringList permissions() const override { return v(u"permissions").toStringList(); }
    bool clockedIn() const override { return v(u"clockedIn").toBool(); }
    QString clockedInSince() const override { return v(u"clockedInSince").toString(); }
    QString storeZip() const override { return QStringLiteral("06810"); }
    bool topRibbonShowWeather() const override { const QVariant x = v(u"topRibbonShowWeather"); return x.isValid() ? x.toBool() : true; }
    QString storeName() const override { return v(u"storeName").toString(); }
    QString currencySymbol() const override { return v(u"currencySymbol").toString(); }
    QStringList customColors() const override { return v(u"customColors").toStringList(); }
    QVariantList priceChanges() const override { return v(u"priceChanges").toList(); }
    int pinLength() const override { return v(u"pinLength").toInt(); }
    QString entry() const override { return v(u"entry").toString(); }
    QString entryAmount() const override { return v(u"entryAmount").toString(); }
    int entryGuests() const override { return v(u"entryGuests").toInt(); }
    QString textEntry() const override { return v(u"textEntry").toString(); }
    QString pendingQualifier() const override { return v(u"pendingQualifier").toString(); }
    int pendingQty() const override { return v(u"pendingQty").toInt(); }
    QString pendingTable() const override { return v(u"pendingTable").toString(); }
    bool hasCheck() const override { return v(u"hasCheck").toBool(); }
    QVariantMap checkInfo() const override { return v(u"check").toMap(); }
    QVariantList tableChecks() const override { return v(u"tableChecks").toList(); }
    QString undoText() const override { return v(u"undoText").toString(); }
    QVariantList lines() const override { return v(u"lines").toList(); }
    QVariantMap totals() const override { return v(u"totals").toMap(); }
    QVariantList payments() const override { return v(u"payments").toList(); }
    qint64 selectedLine() const override { return v(u"selectedLine").toLongLong(); }
    qint64 selectedPayment() const override { return v(u"selectedPayment").toLongLong(); }
    QVariantList openChecks() const override;
    QVariantList openChecksShared() const override { return v(u"openChecksShared").toList(); }
    QVariantMap openChecksViewer() const override { return v(u"openChecksViewer").toMap(); }
    QVariantMap floor() const override { return v(u"floor").toMap(); }
    QVariantList deliveries() const override { return v(u"deliveries").toList(); }
    QVariantList drivers() const override { return v(u"drivers").toList(); }
    QStringList popularItems() const override { return v(u"popularItems").toStringList(); }
    QStringList topSellers() const override { return v(u"topSellers").toStringList(); }
    QVariantMap stockLeft() const override { return v(u"stockLeft").toMap(); }
    QVariantMap dashboard() const override { return v(u"dashboard").toMap(); }
    QVariantList lossAlerts() const override { return v(u"lossAlerts").toList(); }
    QVariantMap coach() const override { return v(u"coach").toMap(); }
    QVariantMap checklists() const override { return v(u"checklists").toMap(); }
    QString checkFilter() const override { return v(u"checkFilter").toString(); }
    QVariantList kitchenTickets() const override { return v(u"kitchenTickets").toList(); }
    QVariantMap drawerInfo() const override { return v(u"drawer").toMap(); }
    QVariantMap dayInfo() const override { return v(u"day").toMap(); }
    QVariantList days() const override { return v(u"days").toList(); }
    int adminRevision() const override { return v(u"adminRevision").toInt(); }
    QString tipsOwed() const override { return v(u"tipsOwed").toString(); }
    QVariantList mealPeriods() const override { return v(u"mealPeriods").toList(); }
    QVariantMap pairingInfo() const override { return v(u"pairing").toMap(); }
    QString screenMode() const override { return v(u"screenMode").toString(); }
    QString terminalLook() const override { return v(u"terminalLook").toString(); }
    QString terminalKeyboard() const override { return v(u"terminalKeyboard").toString(); }
    QString terminalCustomerDisplay() const override { return v(u"terminalCustomerDisplay").toString(); }
    QString terminalStartCategory() const override { return v(u"terminalStartCategory").toString(); }
    QString terminalCardReader() const override { return v(u"cardReader").toString(); }
    QVariantMap readerToken() const override { return v(u"readerToken").toMap(); }
    QVariantMap counterCharge() const override { return v(u"counterCharge").toMap(); }
    QVariantMap receiptOffer() const override { return v(u"receiptOffer").toMap(); }
    QVariantList closedChecks() const override { return v(u"closedChecks").toList(); }
    QVariantList staff() const override { return v(u"staff").toList(); }
    QVariantList checkHistory() const override { return v(u"checkHistory").toList(); }
    QVariantMap choosingInfo() const override { return v(u"choosing").toMap(); }
    QVariantMap weighingInfo() const override { return v(u"weighing").toMap(); }
    QVariantMap setupInfo() const override { return v(u"setup").toMap(); }
    QString onBreakSince() const override { return v(u"onBreakSince").toString(); }
    int customerCount() const override { return v(u"customerCount").toInt(); }
    QVariantList customerResults() const override { return v(u"customers").toList(); }
    QVariantMap customerInfo() const override { return v(u"customer").toMap(); }
    QVariantMap giftCardInfo() const override { return v(u"giftCard").toMap(); }
    QVariantMap waitlistInfo() const override { return v(u"waitlist").toMap(); }
    QVariantMap scheduleInfo() const override { return v(u"schedule").toMap(); }
    QString nextShift() const override { return v(u"nextShift").toString(); }
    QVariantMap rangeReport() const override { return v(u"rangeReport").toMap(); }
    QVariantList expoTickets() const override { return v(u"expoTickets").toList(); }
    QVariantMap approvalInfo() const override { return v(u"approval").toMap(); }
    bool training() const override { return v(u"training").toBool(); }
    int autoLogoutMinutes() const override { return v(u"autoLogoutMinutes").toInt(); }
    int phoneLockSeconds() const override
    {
        const QVariant x = v(u"phoneLockSeconds");
        return x.isValid() ? x.toInt() : 30;   // an older server: the default
    }
    QString imageUrl(const QString &ref) const override;
    QVariantList storeImages() const override;
    QString storeLogo() const override { return v(u"storeLogo").toString(); }
    QVariantMap kioskMenu() const override { return v(u"kioskMenu").toMap(); }
    QVariantMap billboard() const override { return v(u"billboard").toMap(); }
    // A billboard's video (a slide's path on the server): this device's copy, fetched once a part
    // at a time and kept until the file changes. Empty while it's on its way (or the server can't
    // send it); videosChanged when one arrives. Copies no slide uses any more are deleted.
    QString billboardVideo(const QString &serverPath);
    int videoRevision() const { return videoRevision_; }
    // How much of the video being fetched has arrived (0-100), or -1.
    int videoProgress() const;
    // Where the videos are kept (tests set it).
    void setVideoCache(const QString &dir) { videoCache_ = dir; }
    QVariantMap customerPrompt() const override { return v(u"customerPrompt").toMap(); }
    QVariantMap customerDuplicate() const override { return v(u"customerDuplicate").toMap(); }
    QVariantMap customerSync() const override { return v(u"customerSync").toMap(); }   // (temporary)
    QVariantMap ageAsk() const override { return v(u"ageAsk").toMap(); }
    QVariantMap serviceAsk() const override { return v(u"serviceAsk").toMap(); }
    QVariantMap mixerAsk() const override { return v(u"mixerAsk").toMap(); }
    QVariantMap idChecks() const override { return v(u"idChecks").toMap(); }
    QVariantMap pricing() const override { return v(u"pricing").toMap(); }
    int imageRevision() const override { return adminRevision() + imageRevision_; }
    int screenSaverMinutes() const override { return v(u"screenSaverMinutes").toInt(); }
    QString scanAddPermission() const override { const QString s = v(u"scanAddPermission").toString(); return s.isEmpty() ? QStringLiteral("manager") : s; }
    bool topRibbonEnabled() const override { const QVariant x = v(u"topRibbonEnabled"); return x.isValid() ? x.toBool() : true; }
    bool topRibbonShowTime() const override { const QVariant x = v(u"topRibbonShowTime"); return x.isValid() ? x.toBool() : true; }
    bool topRibbonShowBattery() const override { const QVariant x = v(u"topRibbonShowBattery"); return x.isValid() ? x.toBool() : true; }
    bool topRibbonShowWifi() const override { const QVariant x = v(u"topRibbonShowWifi"); return x.isValid() ? x.toBool() : true; }
    bool topRibbonShowCustomerCount() const override { const QVariant x = v(u"topRibbonShowCustomerCount"); return x.isValid() ? x.toBool() : true; }
    QVariantList kitchenStations() const override { return v(u"kitchenStations").toList(); }
    QString kitchenStation() const override { return v(u"kitchenStation").toString(); }
    QVariantList messages() const override { return v(u"messages").toList(); }
    QVariantList handoff() const override { return v(u"handoff").toList(); }
    bool standbyReady() const override { return !welcomed_ && !standbyHost_.isEmpty(); }
    QVariantMap networkInfo() const override { return v(u"network").toMap(); }
    QVariantList tablets() const override { return v(u"tablets").toList(); }
    QVariantList printerAlerts() const override { return v(u"printerAlerts").toList(); }
    QString language() const override { return v(u"language").toString(); }
    QVariantMap userPrefs() const override { return v(u"userPrefs").toMap(); }
    QString storeLanguage() const override { return v(u"storeLanguage").toString(); }
    QString storeFloorPlan() const override { return v(u"storeFloorPlan").toString(); }
    QVariantMap selfOrderInfo() const override { return v(u"selfOrder").toMap(); }
    QVariantMap clockInJobs() const override { return v(u"clockInJobs").toMap(); }
    QVariantMap cashTipsAsk() const override { return v(u"cashTipsAsk").toMap(); }
    QVariantMap reasonAsk() const override { return v(u"reasonAsk").toMap(); }
    QVariantMap priceCheck() const override { return v(u"priceCheck").toMap(); }
    QVariantMap itemReturn() const override { return v(u"itemReturn").toMap(); }
    QVariantMap timeClock() const override { return v(u"timeClock").toMap(); }
    QVariantMap clockAsk() const override { return v(u"clockAsk").toMap(); }
    QVariantMap receiving() const override { return v(u"receiving").toMap(); }
    QVariantMap stockCounting() const override { return v(u"stockCounting").toMap(); }
    QVariantMap wasteLog() const override { return v(u"wasteLog").toMap(); }
    QVariantMap barInventory() const override { return v(u"barInventory").toMap(); }
    QVariantMap draftLines() const override { return v(u"draftLines").toMap(); }
    QVariantMap storeCheck() const override { return v(u"storeCheck").toMap(); }
    QVariantMap prepLabels() const override { return v(u"prepLabels").toMap(); }
    QVariantMap retailLabels() const override { return v(u"retailLabels").toMap(); }
    QVariantMap quickLabel() const override { return v(u"quickLabel").toMap(); }
    QVariantMap checkSearch() const override { return v(u"checkSearch").toMap(); }
    QVariantMap exceptionSearch() const override { return v(u"exceptionSearch").toMap(); }
    QVariantMap massUpdate() const override { return v(u"massUpdate").toMap(); }
    QVariantMap buydowns() const override { return v(u"buydowns").toMap(); }
    QVariantMap systemDiscounts() const override { return v(u"systemDiscounts").toMap(); }
    QVariantMap kits() const override { return v(u"kits").toMap(); }
    QVariantMap transfers() const override { return v(u"transfers").toMap(); }
    QVariantMap retailReceiving() const override { return v(u"retailReceiving").toMap(); }
    QVariantMap retailStockCard() const override { return v(u"retailStockCard").toMap(); }
    QVariantMap itemSearch() const override { return v(u"itemSearch").toMap(); }
    QVariantMap printerSearch() const override { return v(u"printerSearch").toMap(); }
    // Where pictures from the server are kept on this device (tests set it).
    void setImageCache(const QString &dir) { imageCache_ = dir; }
    void takeOver(const QString &pin) override;
    QStringList soldOut() const override { return v(u"soldOut").toStringList(); }
    QVariantList menuItems() const override { return v(u"menuItems").toList(); }
    QVariantList orderItems() const override { return v(u"orderItems").toList(); }
    QVariantList builderItems() const override { return v(u"builderItems").toList(); }
    QString builderRevision() const override { return v(u"builderRevision").toString(); }
    QVariantMap builderTree() const override { return v(u"builderTree").toMap(); }
    QVariantList menuCategories() const override { return v(u"menuCategories").toList(); }
    QVariantList choiceGroups() const override { return v(u"choiceGroups").toList(); }
    QVariantList menuTemplates() const override { return v(u"menuTemplates").toList(); }
    QVariantList menuProblems() const override { return v(u"menuProblems").toList(); }
    QString menuUndoText() const override { return v(u"menuUndoText").toString(); }
    QVariantList cardAlerts() const override { return v(u"cardAlerts").toList(); }
    int queryRevision() const override { return queryRevision_; }

    // Answered from a cache; fetched from the server when missing or stale.
    QVariantMap report(const QString &id, qint64 dayId = 0) override;
    QVariantList adminFields(const QString &panel) override;
    QVariantList adminRecords(const QString &panel) override;
    QVariantMap adminNewRecord(const QString &panel) override;

signals:
    void layoutReceived(const vt::layout::Layout &layout);
    void layoutSaved(bool ok, const QString &error);
    // The server does not accept this device's key (unpaired, or another store).
    void rejected();
    // A billboard video arrived (billboardVideo has it now), or one is on its way.
    void videosChanged();
    // The server was found at a new address (its id answered from there);
    // save the credentials so the next start goes straight there.
    void credentialsChanged(const vt::net::Credentials &credentials);

private:
    QVariant v(QStringView key) const { return state_.value(key.toString()); }
    void onConnected();
    void onReadyRead();
    void onDisconnected();
    void handle(const QJsonObject &m);
    void applyState(const QJsonObject &set, bool replaceAll);
    void send(const QJsonObject &m);
    // Cached query: returns what is known now and asks the server if needed.
    QVariant query(const QString &key, const QString &method, const QVariantList &args);

    QString terminal_;
    QString requestedScreen_;
    QString host_;
    quint16 port_ = 0;
    // Where this terminal knows the server is (it was paired there, or was
    // let in there): an address only heard on the network isn't saved, and
    // its refusing the key isn't the server unpairing this terminal (anyone
    // on the network can answer a search).
    QString trustedHost_;
    quint16 trustedPort_ = 0;
    QSslSocket socket_;
    Credentials credentials_;
    bool rejected_ = false;
    int refusals_ = 0;
    int failures_ = 0;       // connection attempts in a row that got nowhere
    qint64 connectingSince_ = 0;   // when the try under way began
    qint64 offlineSince_ = 0;      // when it last lost (or never had) the store
    QVariantMap reportedHealth_;
    ServerFinder finder_;    // to find the server again after an address change
    QString standbyHost_;    // the store's standby, heard while the server was out of reach
    quint16 standbyPort_ = 0;
    quint16 discoveryPort_ = DiscoveryPort;
    bool encrypted_ = false;
    std::unique_ptr<LineChannel> channel_;
    QTimer reconnect_;
    QTimer watchdog_;            // the server gone quiet: reconnect
    // The store's build, and the update it has for this screen (welcome).
    int storeBuild_ = 0;
    QString storeVersion_;
    QVariantMap storeUpdate_;
    // An update being fetched: its parts so far, then the file.
    QByteArray updateData_;
    int updateParts_ = 0;
    int updateProgress_ = -1;
    QString updateReady_;
    QString updateError_;
    bool autoUpdate_ = false;    // this one fetched by itself: not opened when it's here
    bool autoRefused_ = false;
    QString autoWhy_;               // why the store said no / the download failed (updateInfo "autoWhy")
    QVariantMap reportedAdb_;   // last debugging state told to the store (reportAdbState)
    QString reportedUpdateState_;   // last self-update state told to the store (reportUpdateState)   // the store said no (an older store: managers only): not till next time
    void finishUpdate(const QJsonObject &done);
    // A store that can (updateTicket): the update on a connection of its own, picked up where it got to.
    std::unique_ptr<UpdateDownload> download_;
    void startDownload(const UpdateTicket &ticket);
    void openUpdate();
    static bool silentInstall();   // Android, the device owner (Updater.kt): installs asking no one
    // A server that pings, heard from no longer than this: gone. 30 s (was 10): BHDAN goes quiet ~10 s each time
    // the guest screen starts a video, and dropped BHDAN 1 ~20% of those times (owner 2026-12-01).
    qint64 silentMs_ = 30'000;
    qint64 heard_ = 0;           // when the server last said anything
    qint64 lastWatch_ = 0;       // the watchdog's last look (a long gap: this app was asleep)
    QString lastDrop_;           // why the connection was lost (told to the server on the way back)
    bool serverPings_ = false;   // it pings (older servers don't)
    bool welcomed_ = false;
    qint64 nextId_ = 1;
    QHash<qint64, Reply> replies_;
    QVariantMap state_;
    QHash<QString, int> wanted_;   // what's asked for, by how many on the screen
    mutable QVariantList openMerged_;   // the open checks put together (until either part changes)
    mutable bool openMergedValid_ = false;
    layout::Layout layout_;

    struct Cached {
        QVariant value;
        bool stale = true;
        bool inFlight = false;
    };
    QHash<QString, Cached> cache_;
    // The store's pictures are files on the server: fetched once, kept here.
    // Returns the local file, or empty until it has arrived.
    QString localImage(const QString &serverPath, const QString &cacheKey = {}) const;
    QString imageCache_;
    mutable QHash<QString, QString> images_;   // server path -> local file ("" while fetching)
    int imageRevision_ = 0;                     // pictures that have arrived
    int queryRevision_ = 0;

    // Billboard videos: one fetched at a time, each part asked for when the last has arrived.
    struct VideoFetch {
        QString name;        // the file's name on the server (in its guest-screen folder)
        QString file;        // where it goes here
        qint64 size = 0;
        qint64 modified = 0;
    };
    QString videoDir() const;
    QString videoFileFor(const QVariantMap &info) const;
    void fetchNextVideo();
    void onVideoPart(const QJsonObject &m);
    void pruneVideos();
    QString videoCache_;
    QList<VideoFetch> videoQueue_;       // the first is under way when videoAt_ >= 0
    qint64 videoAt_ = -1;
    QHash<QString, qint64> videoFailed_; // name -> when (tried again 10 minutes later)
    int videoRevision_ = 0;
};

} // namespace vt::net
