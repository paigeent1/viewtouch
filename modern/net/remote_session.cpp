#include "net/remote_session.hh"
#include "net/update_download.hh"

#include "net/build_info.hh"

#include <QDateTime>
#if defined(Q_OS_ANDROID)
#include <QCoreApplication>
#include <QJniObject>
#endif
#include "net/standby.hh"

#include "net/protocol.hh"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QUrl>
#include <QJsonArray>
#include <QSslPreSharedKeyAuthenticator>
#include <QLoggingCategory>

#include <algorithm>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(lcRemote, "vt.remote")

namespace vt::net {

namespace {

constexpr int kReconnectMs = 2000;
// After 5 tries in a row that got nowhere, a little longer each time, up to
// 10 s: the store's computer back from a restart is found within seconds,
// one that is off isn't knocked on every 2 s all day.
constexpr int kReconnectMaxMs = 10000;
// A try that hasn't connected after this (an address nothing answers on)
// is given up, instead of waiting for the system's own minutes-long timeout.
constexpr int kConnectTimeoutMs = 10000;

// Which change signal each state key belongs to.
enum class Group { Session, Admin, Entry, Qualifier, Check, OpenChecks, Kitchen, Drawer, Day, None };

Group groupOf(const QString &key)
{
    static const QHash<QString, Group> groups = {
        {u"loggedIn"_s, Group::Session}, {u"userName"_s, Group::Session}, {u"userRole"_s, Group::Session},
        {u"permissions"_s, Group::Session}, {u"clockedIn"_s, Group::Session}, {u"clockedInSince"_s, Group::Session},
        {u"storeName"_s, Group::Admin}, {u"storeZip"_s, Group::Admin}, {u"topRibbonShowWeather"_s, Group::Admin}, {u"currencySymbol"_s, Group::Admin}, {u"customColors"_s, Group::Admin}, {u"priceChanges"_s, Group::Admin}, {u"adminRevision"_s, Group::Admin},
        {u"mealPeriods"_s, Group::Admin}, {u"pairing"_s, Group::Admin}, {u"screenMode"_s, Group::Admin}, {u"terminalLook"_s, Group::Admin}, {u"terminalKeyboard"_s, Group::Admin}, {u"terminalCustomerDisplay"_s, Group::Admin}, {u"terminalStartCategory"_s, Group::Admin}, {u"cardReader"_s, Group::Admin}, {u"readerToken"_s, Group::Session}, {u"counterCharge"_s, Group::Session}, {u"receiptOffer"_s, Group::Session},
        {u"closedChecks"_s, Group::Day}, {u"staff"_s, Group::Session}, {u"checkHistory"_s, Group::Check},
        {u"choosing"_s, Group::Check}, {u"weighing"_s, Group::Check}, {u"setup"_s, Group::Admin}, {u"onBreakSince"_s, Group::Session}, {u"customerCount"_s, Group::Day},
        {u"customers"_s, Group::Check}, {u"customer"_s, Group::Check}, {u"giftCard"_s, Group::Check}, {u"waitlist"_s, Group::Day}, {u"customerPrompt"_s, Group::Check}, {u"customerDuplicate"_s, Group::Check}, {u"customerSync"_s, Group::Check}, {u"ageAsk"_s, Group::Check}, {u"serviceAsk"_s, Group::Check}, {u"mixerAsk"_s, Group::Check}, {u"idChecks"_s, Group::Admin}, {u"pricing"_s, Group::Admin},
        {u"schedule"_s, Group::Session}, {u"nextShift"_s, Group::Session}, {u"rangeReport"_s, Group::Session}, {u"expoTickets"_s, Group::Kitchen}, {u"approval"_s, Group::Session}, {u"training"_s, Group::Session}, {u"autoLogoutMinutes"_s, Group::Admin}, {u"phoneLockSeconds"_s, Group::Admin}, {u"screenSaverMinutes"_s, Group::Admin}, {u"scanAddPermission"_s, Group::Admin}, {u"topRibbonEnabled"_s, Group::Admin}, {u"topRibbonShowTime"_s, Group::Admin}, {u"topRibbonShowBattery"_s, Group::Admin}, {u"topRibbonShowWifi"_s, Group::Admin}, {u"topRibbonShowCustomerCount"_s, Group::Admin}, {u"storeImages"_s, Group::Admin}, {u"storeLogo"_s, Group::Admin}, {u"kitchenStations"_s, Group::Admin}, {u"kitchenStation"_s, Group::Admin}, {u"messages"_s, Group::Day}, {u"handoff"_s, Group::Session}, {u"network"_s, Group::Day}, {u"tablets"_s, Group::Day}, {u"printerAlerts"_s, Group::Day}, {u"language"_s, Group::Session}, {u"userPrefs"_s, Group::Session}, {u"storeLanguage"_s, Group::Admin}, {u"storeFloorPlan"_s, Group::Admin}, {u"selfOrder"_s, Group::Check}, {u"kioskMenu"_s, Group::Admin}, {u"clockInJobs"_s, Group::Session}, {u"cashTipsAsk"_s, Group::Session}, {u"priceCheck"_s, Group::Session}, {u"itemReturn"_s, Group::Session}, {u"reasonAsk"_s, Group::Session}, {u"timeClock"_s, Group::Session}, {u"clockAsk"_s, Group::Session}, {u"receiving"_s, Group::Admin}, {u"stockCounting"_s, Group::Admin}, {u"wasteLog"_s, Group::Admin}, {u"barInventory"_s, Group::Admin}, {u"draftLines"_s, Group::Day}, {u"storeCheck"_s, Group::Day}, {u"prepLabels"_s, Group::Admin}, {u"retailLabels"_s, Group::Session}, {u"quickLabel"_s, Group::Session}, {u"checkSearch"_s, Group::Session}, {u"exceptionSearch"_s, Group::Session}, {u"massUpdate"_s, Group::Admin}, {u"buydowns"_s, Group::Session}, {u"systemDiscounts"_s, Group::Session}, {u"kits"_s, Group::Session}, {u"transfers"_s, Group::Admin}, {u"retailReceiving"_s, Group::Admin}, {u"retailStockCard"_s, Group::Admin}, {u"printerSearch"_s, Group::Session}, {u"itemSearch"_s, Group::Session}, {u"soldOut"_s, Group::Admin}, {u"menuItems"_s, Group::Admin}, {u"orderItems"_s, Group::Admin}, {u"builderItems"_s, Group::Admin}, {u"builderRevision"_s, Group::Admin}, {u"builderTree"_s, Group::Admin}, {u"menuCategories"_s, Group::Admin}, {u"choiceGroups"_s, Group::Admin}, {u"menuTemplates"_s, Group::Admin}, {u"menuProblems"_s, Group::Admin}, {u"menuUndoText"_s, Group::Admin}, {u"cardAlerts"_s, Group::Admin}, {u"billboard"_s, Group::Admin}, {u"soldOut"_s, Group::Admin}, {u"menuItems"_s, Group::Admin}, {u"orderItems"_s, Group::Admin}, {u"builderItems"_s, Group::Admin}, {u"builderRevision"_s, Group::Admin}, {u"builderTree"_s, Group::Admin}, {u"menuCategories"_s, Group::Admin}, {u"choiceGroups"_s, Group::Admin}, {u"menuTemplates"_s, Group::Admin}, {u"menuProblems"_s, Group::Admin}, {u"menuUndoText"_s, Group::Admin}, {u"cardAlerts"_s, Group::Admin},
        {u"pinLength"_s, Group::Entry}, {u"entry"_s, Group::Entry}, {u"entryAmount"_s, Group::Entry},
        {u"entryGuests"_s, Group::Entry}, {u"textEntry"_s, Group::Entry},
        {u"pendingQualifier"_s, Group::Qualifier}, {u"pendingQty"_s, Group::Qualifier},
        {u"pendingTable"_s, Group::Check}, {u"hasCheck"_s, Group::Check}, {u"check"_s, Group::Check}, {u"tableChecks"_s, Group::Check}, {u"undoText"_s, Group::Check},
        {u"lines"_s, Group::Check}, {u"totals"_s, Group::Check}, {u"payments"_s, Group::Check},
        {u"selectedLine"_s, Group::Check}, {u"selectedPayment"_s, Group::Check},
        {u"openChecks"_s, Group::OpenChecks}, {u"openChecksShared"_s, Group::OpenChecks}, {u"openChecksViewer"_s, Group::OpenChecks}, {u"floor"_s, Group::OpenChecks}, {u"deliveries"_s, Group::OpenChecks}, {u"drivers"_s, Group::OpenChecks}, {u"popularItems"_s, Group::OpenChecks}, {u"topSellers"_s, Group::OpenChecks}, {u"stockLeft"_s, Group::Day}, {u"dashboard"_s, Group::Day}, {u"lossAlerts"_s, Group::Day}, {u"coach"_s, Group::Session}, {u"checklists"_s, Group::Day}, {u"checkFilter"_s, Group::OpenChecks},
        {u"kitchenTickets"_s, Group::Kitchen}, {u"drawer"_s, Group::Drawer},
        {u"day"_s, Group::Day}, {u"days"_s, Group::Day}, {u"tipsOwed"_s, Group::Day},
    };
    return groups.value(key, Group::None);
}

} // namespace

RemoteSession::RemoteSession(QString terminalName, QObject *parent)
    : PosSession(parent)
    , terminal_(std::move(terminalName))
    , channel_(std::make_unique<LineChannel>(&socket_))
{
    offlineSince_ = QDateTime::currentMSecsSinceEpoch();
    socket_.setSslConfiguration(tlsConfiguration());
    connect(&socket_, &QSslSocket::preSharedKeyAuthenticationRequired, this, [this](QSslPreSharedKeyAuthenticator *a) {
        a->setIdentity(deviceIdentity(credentials_.terminalId));
        a->setPreSharedKey(credentials_.key);
    });
    connect(&socket_, &QSslSocket::encrypted, this, &RemoteSession::onConnected);
    connect(&socket_, &QSslSocket::readyRead, this, &RemoteSession::onReadyRead);
    connect(&socket_, &QSslSocket::disconnected, this, &RemoteSession::onDisconnected);
    connect(&socket_, &QSslSocket::errorOccurred, this, [this](QAbstractSocket::SocketError e) {
        // A refused key shows as a failed handshake: 4 tries in a row (about 8 s), any other failure (the
        // server not there: restarting) starting the count again. A server restarting closes handshakes too:
        // twice in a row unpaired BHDAN 1 overnight (owner 2026-12-01: "I did not remove BHDAN 1"). Removed
        // in Manager -> Terminals, the server says so ("unpaired"): no counting.
        const bool refused = e == QAbstractSocket::SslHandshakeFailedError
                             || (e == QAbstractSocket::RemoteHostClosedError && !encrypted_ && !welcomed_);
        if (!refused && !welcomed_)
            refusals_ = 0;
        if (refused && !welcomed_ && (host_ != trustedHost_ || port_ != trustedPort_)) {
            // (upstream 50cfaae5) an address only heard on the network didn't know our key: back to the paired one.
            qCWarning(lcRemote).noquote() << host_ << "doesn't know this terminal's key: back to" << trustedHost_;
            host_ = trustedHost_;
            port_ = trustedPort_;
            refusals_ = 0;
        } else if (refused && !welcomed_ && ++refusals_ >= 4) {
            qCWarning(lcRemote) << "the server refused this device's key";
            rejected_ = true;
            reconnect_.stop();
            emit notice(tr("This terminal is not paired with the server. Pair it again."));
            emit rejected();
            return;
        }
        // Can't reach the server: every third try, look for it on the
        // network in case its address changed.
        if (!welcomed_ && ++failures_ % 3 == 0 && !credentials_.serverId.isEmpty())
            finder_.search(discoveryPort_);
        if (!welcomed_ && !reconnect_.isActive()) {
            reconnect_.setInterval(failures_ < 5 ? kReconnectMs : std::min(kReconnectMaxMs, kReconnectMs * (failures_ - 3)));
            reconnect_.start();
        }
    });
    connect(&finder_, &ServerFinder::found, this, [this](const FoundServer &s) {
        if (s.role == u"standby") {   // the store's standby: ready to take over
            if (s.id == credentials_.serverId && !welcomed_ && standbyHost_ != s.host) {
                standbyHost_ = s.host;
                standbyPort_ = s.port;
                emit sessionChanged();
            }
            return;
        }
        // The server answers once per network it hears on: act on the first
        // answer, and not while that attempt is still under way.
        if (welcomed_ || s.id != credentials_.serverId || (s.host == host_ && s.port == port_)
            || socket_.state() != QAbstractSocket::UnconnectedState)
            return;
        qCInfo(lcRemote).noquote() << "the server may have moved to" << s.host;
        host_ = s.host;   // saved once it lets this terminal in
        port_ = s.port;
        reconnect_.stop();
        encrypted_ = false;
        connectingSince_ = QDateTime::currentMSecsSinceEpoch();
        socket_.connectToHostEncrypted(host_, port_);
    });
    // A server that pings and then says nothing for 10 s is out of reach
    // (Wi-Fi gone without the socket closing): say so, give up what was
    // waiting, and reconnect.
    // This app asleep (Android pauses it while the screen is off or another
    // app is in front) isn't the server gone quiet: woken, it waits for the
    // server's next ping (every 3 s) before deciding.
    watchdog_.setInterval(2000);
    connect(&watchdog_, &QTimer::timeout, this, [this] {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const bool woke = lastWatch_ > 0 && now - lastWatch_ > 3 * watchdog_.interval();
        lastWatch_ = now;
        if (woke) {
            heard_ = std::max(heard_, now);
            return;
        }
        // A try still under way after 10 s: given up (errorOccurred tries again).
        if (!welcomed_ && connectingSince_ > 0 && now - connectingSince_ > kConnectTimeoutMs
            && socket_.state() != QAbstractSocket::UnconnectedState) {
            qCInfo(lcRemote) << "no answer from the server; trying again";
            connectingSince_ = 0;
            socket_.abort();
            if (!reconnect_.isActive() && !rejected_)
                reconnect_.start();
            return;
        }
        if (welcomed_ && serverPings_ && now - heard_ > silentMs_) {
            qCWarning(lcRemote) << "the server stopped answering";
            lastDrop_ = u"the server was silent for %1 s"_s.arg((now - heard_) / 1000);
            socket_.abort();
            if (welcomed_)
                onDisconnected();
        }
    });
    watchdog_.start();
    reconnect_.setSingleShot(true);
    reconnect_.setInterval(kReconnectMs);
    connect(&reconnect_, &QTimer::timeout, this, [this] {
        if (socket_.state() == QAbstractSocket::UnconnectedState && !rejected_) {
            encrypted_ = false;
            connectingSince_ = QDateTime::currentMSecsSinceEpoch();
            socket_.connectToHostEncrypted(host_, port_);
        }
    });
}

QString RemoteSession::localImage(const QString &serverPath, const QString &cacheKey) const
{
    if (serverPath.isEmpty() || !(serverPath.startsWith(u'/') || serverPath.startsWith(u"store:")))
        return serverPath;   // a resource or web address: as it is
    const QString key = cacheKey.isEmpty() ? serverPath : cacheKey;
    const auto it = images_.constFind(key);
    if (it != images_.cend())
        return *it;
    images_.insert(key, QString());   // asked once per run (a changed picture has a new key)
    auto *self = const_cast<RemoteSession *>(this);
    self->invoke(u"storeImage"_s, {serverPath}, [self, serverPath, key](const QVariant &r) {
        const QByteArray data = QByteArray::fromBase64(r.toString().toLatin1());
        if (data.isEmpty())
            return;
        const QString dir = self->imageCache_.isEmpty()
                                ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + u"/images"_s
                                : self->imageCache_;
        QDir().mkpath(dir);
        const QString name = QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex())
                             + u'.' + QFileInfo(serverPath).suffix();
        QSaveFile f(QDir(dir).filePath(name));
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
            return;
        self->images_.insert(key, QDir(dir).filePath(name));
        ++self->imageRevision_;
        emit self->adminChanged();   // the kiosk's menu
        emit self->checkChanged();   // the customer display
    });
    return {};
}

QString RemoteSession::imageUrl(const QString &ref) const
{
    if (ref == u"logo:") {
        const QString logo = storeLogo();
        return logo == u"logo:" ? QString() : imageUrl(logo);
    }
    QString key = ref;
    if (ref.startsWith(u"store:")) {   // by its content: a replaced picture is fetched again
        for (const QVariant &v : this->v(u"storeImages").toList())
            if (v.toMap().value(u"ref"_s).toString() == ref)
                key = ref + u'#' + v.toMap().value(u"hash"_s).toString();
    } else if (ref.startsWith(u"qrc:") || ref.startsWith(u":/")) {
        return ref;   // the app's own
    } else if (!ref.startsWith(u'/')) {
        return {};    // a web address: never fetched by the screens
    }
    const QString local = localImage(ref, key);
    return local.isEmpty() ? QString() : QUrl::fromLocalFile(local).toString();
}

// --- billboard videos ------------------------------------------------------------------------

QString RemoteSession::videoDir() const
{
    return videoCache_.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + u"/videos"_s
                                 : videoCache_;
}

QString RemoteSession::videoFileFor(const QVariantMap &info) const
{
    const QString name = info.value(u"name"_s).toString();
    // By its name, size and date: a changed video is a new file here.
    const QString key = u"%1|%2|%3"_s.arg(name).arg(info.value(u"size"_s).toLongLong()).arg(info.value(u"modified"_s).toLongLong());
    return QDir(videoDir()).filePath(QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex())
                                     + u'.' + QFileInfo(name).suffix().toLower());
}

QString RemoteSession::billboardVideo(const QString &serverPath)
{
    const QVariantMap info = billboard().value(u"videos"_s).toMap().value(serverPath).toMap();
    const QString name = info.value(u"name"_s).toString();
    if (name.isEmpty() || info.value(u"size"_s).toLongLong() <= 0)
        return {};   // not on the server (yet)
    const QString file = videoFileFor(info);
    if (QFileInfo::exists(file))
        return file;
    const auto failed = videoFailed_.constFind(name);
    if (failed != videoFailed_.cend() && QDateTime::currentMSecsSinceEpoch() - *failed < 10 * 60 * 1000)
        return {};
    if (std::ranges::none_of(videoQueue_, [&](const VideoFetch &f) { return f.file == file; })) {
        videoQueue_.append({name, file, info.value(u"size"_s).toLongLong(), info.value(u"modified"_s).toLongLong()});
        fetchNextVideo();
    }
    return {};
}

int RemoteSession::videoProgress() const
{
    if (videoQueue_.isEmpty() || videoAt_ < 0 || videoQueue_.first().size <= 0)
        return -1;
    return int(std::min<qint64>(100, videoAt_ * 100 / videoQueue_.first().size));
}

void RemoteSession::fetchNextVideo()
{
    if (!welcomed_ || videoAt_ >= 0 || videoQueue_.isEmpty())
        return;
    const VideoFetch &v = videoQueue_.first();
    QDir().mkpath(videoDir());
    // Room for it (a TV stick has little): the copies no slide uses go first.
    pruneVideos();
    const QStorageInfo disk(videoDir());
    const qint64 have = QFileInfo(v.file + u".part"_s).size();
    if (disk.isValid() && disk.bytesAvailable() > 0 && disk.bytesAvailable() < v.size - have + 100 * 1024 * 1024) {
        qCWarning(lcRemote).noquote() << "no room on this device for the video" << v.name;
        emit notice(tr("No room on this screen for the video %1.").arg(v.name));
        videoFailed_.insert(v.name, QDateTime::currentMSecsSinceEpoch());
        videoQueue_.removeFirst();
        fetchNextVideo();
        return;
    }
    // Carry on from what came before the connection dropped.
    videoAt_ = have <= v.size ? have : 0;
    if (have > v.size)
        QFile::remove(v.file + u".part"_s);
    send({{u"t"_s, u"getVideo"_s}, {u"name"_s, v.name}, {u"at"_s, videoAt_}});
}

void RemoteSession::onVideoPart(const QJsonObject &m)
{
    if (videoQueue_.isEmpty() || videoAt_ < 0 || m.value(u"name").toString() != videoQueue_.first().name)
        return;
    VideoFetch v = videoQueue_.first();
    const qint64 at = m.value(u"at").toInteger();
    const QString part = v.file + u".part"_s;
    if (m.value(u"size").toInteger() != v.size || m.value(u"modified").toInteger() != v.modified || at != videoAt_) {
        // The video changed on the server meanwhile: the new one comes with the next slides.
        QFile::remove(part);
        videoQueue_.removeFirst();
        videoAt_ = -1;
        fetchNextVideo();
        return;
    }
    const QByteArray data = QByteArray::fromBase64(m.value(u"data").toString().toLatin1());
    QFile f(part);
    if (!f.open(at == 0 ? QIODevice::WriteOnly | QIODevice::Truncate : QIODevice::WriteOnly | QIODevice::Append)
        || f.write(data) != data.size()) {
        qCWarning(lcRemote).noquote() << "couldn't save the video" << v.name << ":" << f.errorString();
        f.close();
        QFile::remove(part);
        videoFailed_.insert(v.name, QDateTime::currentMSecsSinceEpoch());
        videoQueue_.removeFirst();
        videoAt_ = -1;
        fetchNextVideo();
        return;
    }
    f.close();
    videoAt_ = at + data.size();
    if (videoAt_ < v.size && !data.isEmpty()) {
        send({{u"t"_s, u"getVideo"_s}, {u"name"_s, v.name}, {u"at"_s, videoAt_}});
        emit videosChanged();   // the progress
        return;
    }
    videoQueue_.removeFirst();
    videoAt_ = -1;
    QFile::remove(v.file);
    if (QFileInfo(part).size() == v.size && QFile::rename(part, v.file)) {
        qCInfo(lcRemote).noquote() << "the video" << v.name << "is here";
        ++videoRevision_;
    } else {
        QFile::remove(part);
        videoFailed_.insert(v.name, QDateTime::currentMSecsSinceEpoch());
    }
    emit videosChanged();
    fetchNextVideo();
}

void RemoteSession::pruneVideos()
{
    QSet<QString> keep;
    const QVariantMap videos = billboard().value(u"videos"_s).toMap();
    for (auto it = videos.cbegin(); it != videos.cend(); ++it)
        keep.insert(QFileInfo(videoFileFor(it.value().toMap())).fileName());
    for (const VideoFetch &f : std::as_const(videoQueue_))
        keep.insert(QFileInfo(f.file).fileName() + u".part"_s);
    if (videos.isEmpty() && videoQueue_.isEmpty() && state_.isEmpty())
        return;   // nothing heard from the store yet: keep what's here
    for (const QFileInfo &f : QDir(videoDir()).entryInfoList(QDir::Files))
        if (!keep.contains(f.fileName()))
            QFile::remove(f.absoluteFilePath());
}

QVariantList RemoteSession::storeImages() const
{
    QVariantList out = v(u"storeImages").toList();
    for (QVariant &item : out) {
        QVariantMap m = item.toMap();
        m.insert(u"url"_s, imageUrl(m.value(u"ref"_s).toString()));
        item = m;
    }
    return out;
}


void RemoteSession::takeOver(const QString &pin)
{
    if (!standbyReady()) {
        emit notice(tr("No standby server is ready."));
        return;
    }
    auto *request = new TakeOverRequest(credentials_, standbyHost_, standbyPort_, pin, this);
    connect(request, &TakeOverRequest::finished, this, [this, request](bool ok, const QString &message) {
        emit notice(message);
        if (ok) {   // it serves the store from now on: look for it
            standbyHost_.clear();
            emit sessionChanged();
            QTimer::singleShot(1500, this, [this] { finder_.search(discoveryPort_); });
            QTimer::singleShot(4000, this, [this] { finder_.search(discoveryPort_); });
        }
        request->deleteLater();
    });
}

RemoteSession::~RemoteSession()
{
    socket_.disconnect(this);
    socket_.abort();
}

void RemoteSession::setCredentials(const Credentials &credentials)
{
    credentials_ = credentials;
    if (!credentials.terminalName.isEmpty())
        terminal_ = credentials.terminalName;
}

void RemoteSession::connectTo(const QString &host, quint16 port)
{
    host_ = trustedHost_ = host;
    port_ = trustedPort_ = port;
    rejected_ = false;
    encrypted_ = false;
    connectingSince_ = QDateTime::currentMSecsSinceEpoch();
    socket_.connectToHostEncrypted(host_, port_);
}

bool RemoteSession::waitForWelcome(int msec)
{
    if (welcomed_)
        return true;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &PosSession::onlineChanged, &loop, &QEventLoop::quit);
    connect(this, &RemoteSession::rejected, &loop, &QEventLoop::quit);
    timeout.start(msec);
    loop.exec();
    return welcomed_;
}

void RemoteSession::onConnected()
{
    encrypted_ = true;
    const AppBuild me = appBuild();
    QJsonObject hello{{u"t"_s, u"hello"_s}, {u"terminal"_s, terminal_}, {u"protocol"_s, ProtocolVersion},
                      {u"version"_s, me.version}, {u"build"_s, me.number}, {u"commit"_s, me.commit},
                      {u"platform"_s, me.platform},
                      // Big things (the closed checks) only while they're shown: see want().
                      {u"subscribes"_s, true},
                      // Updates on a connection of their own (updateTicket), not in parts on this one.
                      {u"updates"_s, 2}};
    if (!requestedScreen_.isEmpty())
        hello.insert(u"screen"_s, requestedScreen_);
    // Why it was cut off last time, for the store's log.
    if (!lastDrop_.isEmpty())
        hello.insert(u"lastDrop"_s, std::exchange(lastDrop_, {}));
    send(hello);
}

void RemoteSession::onReadyRead()
{
    bool overflow = false;
    for (const QJsonObject &m : channel_->receive(&overflow))
        handle(m);
    if (overflow)
        socket_.abort();
}

void RemoteSession::onDisconnected()
{
    const bool was = welcomed_;
    welcomed_ = false;
    // Nothing pending will be answered now.
    const auto pending = std::exchange(replies_, {});
    for (const Reply &r : pending) {
        if (r)
            r(QVariant(false));
    }
    if (was) {
        offlineSince_ = QDateTime::currentMSecsSinceEpoch();
        if (lastDrop_.isEmpty())
            lastDrop_ = socket_.error() != QAbstractSocket::UnknownSocketError ? socket_.errorString() : u"closed"_s;
        qCWarning(lcRemote).noquote() << "lost the server (" + lastDrop_ + "); reconnecting";
        emit onlineChanged();
        emit notice(tr("Lost the connection to the server. Reconnecting…"));
    }
    encrypted_ = false;
    // An update coming the old way (an older store) stops here: say so, so Update Now is back
    // (it used to show "Getting the update... N%" for good). A download on its own connection goes on.
    if (updateProgress_ >= 0 && !download_) {
        updateProgress_ = -1;
        updateData_.clear();
        updateError_ = tr("The update was cut off. A manager can tap Update Now to start it again.");
        emit updateChanged();
    }
    videoAt_ = -1;   // a video on its way: asked for again from where it got to, once back
    if (!rejected_)
        reconnect_.start();
}

void RemoteSession::send(const QJsonObject &m)
{
    channel_->send(m);
}

void RemoteSession::handle(const QJsonObject &m)
{
    const QString type = m.value(u"t").toString();
    heard_ = QDateTime::currentMSecsSinceEpoch();
    if (type == u"unpaired") {   // removed in Manager -> Terminals
        qCWarning(lcRemote) << "the server unpaired this device";
        rejected_ = true;
        welcomed_ = false;   // offline from here: no reconnecting with a key the server no longer takes
        reconnect_.stop();
        socket_.abort();
        emit onlineChanged();
        emit notice(tr("This terminal is not paired with the server. Pair it again."));
        emit rejected();
        return;
    }
    if (type == u"ping") {
        serverPings_ = true;
        send({{u"t"_s, u"pong"_s}});
        return;
    }
    if (type == u"welcome") {
        if (auto l = layout::Layout::fromJson(m.value(u"layout").toObject())) {
            layout_ = *l;
            emit layoutReceived(layout_);
        }
        applyState(m.value(u"state").toObject(), true);
        cache_.clear();
        storeBuild_ = m.value(u"build").toInt();
        storeVersion_ = m.value(u"version").toString();
        storeUpdate_ = m.value(u"update").toObject().toVariantMap();
        autoRefused_ = false;
        autoWhy_.clear();
        reportedUpdateState_.clear();   // a new connection: tell the store again
        reportedAdb_.clear();
        reportedHealth_.clear();
        offlineSince_ = 0;
        emit updateChanged();
        welcomed_ = true;
        if (host_ != trustedHost_ || port_ != trustedPort_) {   // it knew this terminal's key: it's the store
            trustedHost_ = credentials_.host = host_;
            trustedPort_ = credentials_.port = port_;
            emit credentialsChanged(credentials_);
        }
        for (auto it = wanted_.cbegin(); it != wanted_.cend(); ++it)
            if (it.value() > 0)
                send({{u"t"_s, u"want"_s}, {u"k"_s, it.key()}, {u"on"_s, true}});
        refusals_ = 0;
        failures_ = 0;
        connectingSince_ = 0;
        emit onlineChanged();
        fetchNextVideo();   // a billboard's video that was on its way
    } else if (type == u"state") {
        applyState(m.value(u"set").toObject(), false);
    } else if (type == u"updateTicket") {
        UpdateTicket t;
        t.token = m.value(u"token").toString();
        t.name = m.value(u"name").toString();
        t.sha256 = m.value(u"sha256").toString();
        t.build = m.value(u"build").toInt();
        t.size = m.value(u"size").toInteger();
        startDownload(t);
    } else if (type == u"updatePart") {
        // The store's update for this screen, a part at a time.
        if (m.value(u"i").toInt() == 0)
            updateData_.clear();
        updateData_ += QByteArray::fromBase64(m.value(u"data").toString().toLatin1());
        const int n = std::max(1, m.value(u"n").toInt());
        updateProgress_ = std::min(100, (m.value(u"i").toInt() + 1) * 100 / n);
        if (const QJsonObject done = m.value(u"done").toObject(); !done.isEmpty())
            finishUpdate(done);
        emit updateChanged();
    } else if (type == u"videoPart") {
        onVideoPart(m);
    } else if (type == u"videoError") {
        // That one can't come now (gone from the slides, unreadable): the rest go on.
        const QString name = m.value(u"name").toString();
        qCInfo(lcRemote).noquote() << "the store can't send the video" << name << ":" << m.value(u"text").toString();
        videoFailed_.insert(name, QDateTime::currentMSecsSinceEpoch());
        if (!videoQueue_.isEmpty() && videoQueue_.first().name == name) {
            QFile::remove(videoQueue_.first().file + u".part"_s);
            videoQueue_.removeFirst();
            videoAt_ = -1;
        }
        fetchNextVideo();
        emit videosChanged();
    } else if (type == u"updateError") {
        updateProgress_ = -1;
        if (std::exchange(autoUpdate_, false)) {
            // Asked by itself: nobody to tell. A manager's Update Now still works.
            autoRefused_ = true;
            autoWhy_ = m.value(u"text").toString();
            qCInfo(lcRemote).noquote() << "the store won't send the update by itself:" << autoWhy_;
        } else {
            updateError_ = m.value(u"text").toString();
            emit notice(updateError_);
        }
        emit updateChanged();
    } else if (type == u"reply") {
        const Reply r = replies_.take(m.value(u"id").toInteger());
        if (r)
            r(m.value(u"r").toVariant());
    } else if (type == u"notice") {
        emit notice(m.value(u"text").toString());
    } else if (type == u"event") {
        if (m.value(u"e").toString() == u"checkClosed")
            emit checkClosed(m.value(u"v").toInteger());
        else if (m.value(u"e").toString() == u"refundToGive")   // an item return: the Retail screen goes to Pay
            emit refundToGive(m.value(u"v").toInteger());
        else if (m.value(u"e").toString() == u"findMe")   // Find a Tablet: another screen looks for this one
            emit findMe(m.value(u"v").toObject().toVariantMap());
    } else if (type == u"layout") {
        if (auto l = layout::Layout::fromJson(m.value(u"layout").toObject())) {
            layout_ = *l;
            emit layoutReceived(layout_);
        }
    } else if (type == u"error") {
        emit notice(m.value(u"text").toString());
    }
}

QVariantList RemoteSession::openChecks() const
{
    // A store that sends the two parts (this one), or the whole list (older).
    if (!state_.contains(u"openChecksShared"_s))
        return v(u"openChecks").toList();
    if (!openMergedValid_) {
        openMerged_ = mergeOpenChecks(openChecksShared(), openChecksViewer());
        openMergedValid_ = true;
    }
    return openMerged_;
}

void RemoteSession::want(const QString &key, bool on)
{
    int &n = wanted_[key];
    const bool was = n > 0;
    n = std::max(0, n + (on ? 1 : -1));
    if ((n > 0) == was)
        return;
    if (n == 0)
        state_.remove(key);   // not kept up to date any more: nothing rather than old
    if (welcomed_)
        send({{u"t"_s, u"want"_s}, {u"k"_s, key}, {u"on"_s, n > 0}});
}

void RemoteSession::applyState(const QJsonObject &set, bool replaceAll)
{
    const bool wasLoggedIn = loggedIn();
    QSet<Group> changed;
    if (replaceAll) {
        state_.clear();
        for (int g = 0; g < int(Group::None); ++g)
            changed.insert(Group(g));
    }
    openMergedValid_ = openMergedValid_ && !replaceAll && !set.contains(u"openChecksShared"_s)
                       && !set.contains(u"openChecksViewer"_s);
    for (auto it = set.begin(); it != set.end(); ++it) {
        state_.insert(it.key(), it.value().toVariant());
        changed.insert(groupOf(it.key()));
    }

    // Live reports follow sales; admin answers follow admin changes.
    const bool salesMoved = changed.contains(Group::OpenChecks) || changed.contains(Group::Day)
                            || changed.contains(Group::Drawer);
    bool invalidated = false;
    for (auto it = cache_.begin(); it != cache_.end(); ++it) {
        if ((salesMoved && it.key().startsWith(u"report|")) ||
            (changed.contains(Group::Admin) && (it.key().startsWith(u"adminRecords|") || it.key().startsWith(u"adminFields|")))) {
            it->stale = true;
            invalidated = true;
        }
    }

    if (changed.contains(Group::Session)) emit sessionChanged();
    if (changed.contains(Group::Admin)) emit adminChanged();
    if (changed.contains(Group::Entry)) emit entryChanged();
    if (changed.contains(Group::Qualifier)) emit qualifierChanged();
    if (changed.contains(Group::Check)) emit checkChanged();
    if (changed.contains(Group::OpenChecks)) emit openChecksChanged();
    if (changed.contains(Group::Kitchen)) emit kitchenChanged();
    if (changed.contains(Group::Drawer)) emit drawerChanged();
    if (changed.contains(Group::Day)) emit dayChanged();
    if (invalidated) {
        ++queryRevision_;
        emit queriesChanged();
    }
    if (loggedIn() != wasLoggedIn)
        emit loggedInChanged(loggedIn());
}

void RemoteSession::invoke(const QString &method, const QVariantList &args, Reply reply)
{
    if (!welcomed_) {
        emit notice(tr("Not connected to the server."));
        if (reply)
            reply(QVariant(false));
        return;
    }
    const qint64 id = nextId_++;
    if (reply)
        replies_.insert(id, std::move(reply));
    send({{u"t"_s, u"call"_s}, {u"id"_s, id}, {u"m"_s, method}, {u"a"_s, QJsonArray::fromVariantList(args)}});
}

void RemoteSession::saveLayout(const layout::Layout &layout)
{
    if (!welcomed_) {
        emit layoutSaved(false, tr("Not connected to the server."));
        return;
    }
    const qint64 id = nextId_++;
    replies_.insert(id, [this, layout](const QVariant &r) {
        const QVariantMap m = r.toMap();
        const bool ok = m.value(u"ok"_s).toBool();
        if (ok)
            layout_ = layout;
        emit layoutSaved(ok, m.value(u"error"_s).toString());
    });
    send({{u"t"_s, u"saveLayout"_s}, {u"id"_s, id}, {u"layout"_s, layout.toJson()}});
}

QVariant RemoteSession::query(const QString &key, const QString &method, const QVariantList &args)
{
    Cached &c = cache_[key];
    if ((c.stale || !c.value.isValid()) && !c.inFlight && welcomed_) {
        c.inFlight = true;
        invoke(method, args, [this, key](const QVariant &r) {
            Cached &entry = cache_[key];
            entry.inFlight = false;
            entry.stale = false;
            entry.value = r;
            ++queryRevision_;
            emit queriesChanged();
        });
    }
    return c.value;
}

QVariantMap RemoteSession::report(const QString &id, qint64 dayId)
{
    return query(u"report|%1|%2"_s.arg(id).arg(dayId), u"report"_s, {id, dayId}).toMap();
}

QVariantList RemoteSession::adminFields(const QString &panel)
{
    return query(u"adminFields|"_s + panel, u"adminFields"_s, {panel}).toList();
}

QVariantList RemoteSession::adminRecords(const QString &panel)
{
    return query(u"adminRecords|"_s + panel, u"adminRecords"_s, {panel}).toList();
}

QVariantMap RemoteSession::adminNewRecord(const QString &panel)
{
    return query(u"adminNewRecord|"_s + panel, u"adminNewRecord"_s, {panel}).toMap();
}

// --- updates -----------------------------------------------------------------------

QVariantMap RemoteSession::updateInfo() const
{
    const AppBuild me = appBuild();
    QVariantMap out{{u"build"_s, me.number}, {u"version"_s, me.version}, {u"platform"_s, me.platform},
                    {u"text"_s, buildText(me.version, me.number, me.commit, me.modified)},
                    {u"storeBuild"_s, storeBuild_}, {u"storeText"_s, buildText(storeVersion_, storeBuild_)},
                    // Build 0: made without git (or a store older than build numbers): not compared.
                    {u"behind"_s, me.number > 0 && storeBuild_ > me.number},
                    {u"ahead"_s, me.number > 0 && storeBuild_ > 0 && storeBuild_ < me.number}};
    if (!storeUpdate_.isEmpty())
        out.insert(u"update"_s, storeUpdate_);
    if (updateProgress_ >= 0)
        out.insert(u"downloading"_s, updateProgress_);
    if (download_ && download_->waiting())
        out.insert(u"waiting"_s, true);   // cut off: picks up again by itself
    if (!updateReady_.isEmpty())
        out.insert(u"ready"_s, updateReady_);
    if (!updateError_.isEmpty())
        out.insert(u"error"_s, updateError_);
    if (silentInstall())
        out.insert(u"silent"_s, true);
    if (!autoWhy_.isEmpty())
        out.insert(u"autoWhy"_s, autoWhy_);
    return out;
}

void RemoteSession::getUpdate()
{
    autoUpdate_ = false;   // a manager asked (or Main.qml, to install it now): opened when it's here
    // Already here (Android asked to allow installs first): open it again.
    if (!updateReady_.isEmpty() && QFile::exists(updateReady_)) {
        openUpdate();
        return;
    }
    if (download_)   // on its way already
        return;
    if (!welcomed_ || storeUpdate_.isEmpty()) {
        emit notice(tr("The store has no newer version for this screen."));
        return;
    }
    updateError_.clear();
    updateReady_.clear();
    updateProgress_ = 0;
    emit updateChanged();
    // fast: a store that can sends a ticket to download it with; an older one, the parts.
    send({{u"t"_s, u"getUpdate"_s}, {u"fast"_s, true}});
}

void RemoteSession::reportUpdateState(const QString &state)
{
    // What this screen's self-update is doing, for the store's Network page (only when it changes).
    const QString s = state.left(160);
    if (!welcomed_ || s == reportedUpdateState_)
        return;
    reportedUpdateState_ = s;
    send({{u"t"_s, u"updateState"_s}, {u"state"_s, s}});
}

void RemoteSession::reportAdbState(const QVariantMap &state)
{
    // The tablet's Wireless debugging, for the store's Network page and the Pi's scripts (only when it
    // changes, and again on each new connection).
    if (!welcomed_ || state.isEmpty() || state == reportedAdb_)
        return;
    reportedAdb_ = state;
    send({{u"t"_s, u"adbState"_s}, {u"adb"_s, QJsonObject::fromVariantMap(state)}});
}

void RemoteSession::reportHealth(const QVariantMap &health)
{
    if (!welcomed_ || health.isEmpty() || health == reportedHealth_)
        return;
    reportedHealth_ = health;
    send({{u"t"_s, u"health"_s}, {u"health"_s, QJsonObject::fromVariantMap(health)}});
}

void RemoteSession::sendLog(const QStringList &lines)
{
    if (welcomed_ && !lines.isEmpty())
        send({{u"t"_s, u"tabletLog"_s}, {u"lines"_s, QJsonArray::fromStringList(lines)}});
}

void RemoteSession::reconnectFresh()
{
    if (rejected_)
        return;
    qCWarning(lcRemote) << "reconnecting from scratch";
    reconnect_.stop();
    lastDrop_ = u"reconnecting from scratch"_s;
    socket_.abort();
    if (welcomed_)
        onDisconnected();
    reconnect_.stop();
    failures_ = 0;
    if (!credentials_.serverId.isEmpty())
        finder_.search(discoveryPort_);
    encrypted_ = false;
    connectingSince_ = QDateTime::currentMSecsSinceEpoch();
    socket_.connectToHostEncrypted(host_, port_);
}

void RemoteSession::autoUpdate()
{
    if (download_ || updateProgress_ >= 0 || !updateReady_.isEmpty() || autoRefused_ || !welcomed_
        || storeUpdate_.isEmpty())
        return;
    autoUpdate_ = true;
    updateError_.clear();
    updateProgress_ = 0;
    emit updateChanged();
    send({{u"t"_s, u"getUpdate"_s}, {u"fast"_s, true}, {u"auto"_s, true}});
}

bool RemoteSession::silentInstall()
{
#if defined(Q_OS_ANDROID)
    static const bool silent = QJniObject::callStaticMethod<jboolean>(
        "org/viewtouch/pos/Updater", "silent", "(Landroid/content/Context;)Z",
        QNativeInterface::QAndroidApplication::context().object());
    return silent;
#else
    return false;
#endif
}

void RemoteSession::startDownload(const UpdateTicket &ticket)
{
    if (download_)
        return;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + u"/updates"_s;
    download_ = std::make_unique<UpdateDownload>(credentials_, host_, port_, ticket, dir, this);
    UpdateDownload *d = download_.get();
    const auto end = [this] {
        updateProgress_ = -1;
        if (download_)
            download_.release()->deleteLater();   // it's the one telling us
    };
    connect(d, &UpdateDownload::progress, this, [this](qint64 got, qint64 size) {
        const int percent = size > 0 ? int(std::min<qint64>(100, got * 100 / size)) : 100;
        if (percent != updateProgress_) {
            updateProgress_ = percent;
            emit updateChanged();
        }
    });
    connect(d, &UpdateDownload::waitingChanged, this, &RemoteSession::updateChanged);
    connect(d, &UpdateDownload::finished, this, [this, end](const QString &path) {
        end();
        updateReady_ = path;
        emit updateChanged();
        if (!autoUpdate_)
            openUpdate();
    });
    connect(d, &UpdateDownload::failed, this, [this, end](const QString &why) {
        end();
        if (std::exchange(autoUpdate_, false)) {
            autoRefused_ = true;   // tried again after the next connection
            autoWhy_ = why;
            qCInfo(lcRemote).noquote() << "the update by itself didn't come:" << why;
        } else {
            updateError_ = why;
            emit notice(why);
        }
        emit updateChanged();
    });
    d->start();
}

void RemoteSession::finishUpdate(const QJsonObject &done)
{
    updateProgress_ = -1;
    const QByteArray data = std::exchange(updateData_, {});
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
    if (data.size() != done.value(u"size").toInteger() || hash != done.value(u"sha256").toString()) {
        updateError_ = tr("The update didn't arrive whole. Try again.");
        emit notice(updateError_);
        return;
    }
    // Only a plain file name, kept in this app's own folder.
    const QString name = QFileInfo(done.value(u"name").toString()).fileName();
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + u"/updates"_s;
    QDir().mkpath(dir);
    QSaveFile f(dir + u'/' + name);
    if (name.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        updateError_ = tr("Couldn't save the update: %1").arg(f.errorString());
        emit notice(updateError_);
        return;
    }
    updateReady_ = f.fileName();
    if (!autoUpdate_)
        openUpdate();
}

void RemoteSession::openUpdate()
{
#if defined(Q_OS_ANDROID)
    // Android's installer asks whoever is here to install it.
    QJniObject::callStaticMethod<void>("org/viewtouch/pos/Updater", "install",
                                       "(Landroid/content/Context;Ljava/lang/String;)V",
                                       QNativeInterface::QAndroidApplication::context().object(),
                                       QJniObject::fromString(updateReady_).object<jstring>());
#else
    emit notice(tr("Update saved: %1").arg(updateReady_));
#endif
}

} // namespace vt::net
