#include "net/pos_server.hh"

#include "app/i18n.hh"
#include "app/pos_service.hh"
#include "app/slow_log.hh"
#include "net/layout_hub.hh"
#include "net/pairing.hh"
#include "net/protocol.hh"

#include <QElapsedTimer>
#include <QMetaProperty>
#include <QDateTime>
#include "net/build_info.hh"
#include <QRegularExpression>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QDir>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QSslPreSharedKeyAuthenticator>
#include <QPointer>
#include <QSet>
#include <QSslSocket>
#include <QLocale>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(lcServer, "vt.server")

namespace vt::net {

struct PosServer::Connection {
    QSslSocket *socket = nullptr;
    QString terminalId;   // the paired device, from its key
    QString pairingCode;  // or: a device pairing with this code
    std::unique_ptr<LineChannel> channel;
    std::unique_ptr<app::PosService> session;   // after hello
    bool standby = false;                       // the store's standby server (key "r:")
    bool synced = false;                        // ...has its copy, gets every change
    qint64 since = 0;
    QVariantMap sent;                           // last state sent
    quint32 dirty = ~0u;                        // what may have changed since (StatePiece::bit)
    bool subscribes = false;                    // asks for the big things it shows (want)
    QSet<QString> wanted;
    QList<QJsonObject> events;                  // queued until the next flush
    QStringList notices;
    qint64 heard = 0;         // when it last sent anything
    int build = 0;            // what it runs (hello); 0: older than build numbers
    QString version, platform;
    bool answersPings = false;   // a terminal that says "pong" (older ones don't)
    // A billboard (Manager -> Terminals: Billboard): a TV showing the store's slides. It gets only
    // the billboard's pieces (forBillboard), no pages, no events, and may only fetch its pictures
    // and videos and check a manager's PIN. Never a check or a customer.
    bool billboard = false;
    bool fastUpdates = false;   // hello: "updates": 2 (fetches its update on a connection of its own)
    QString updateState;        // what its self-update is doing, as it last said (updateState)
    QVariantMap health;         // a tablet's battery, Wi-Fi, uptime, restarts (TabletCare: health)
    QVariantMap adb;            // its Wireless debugging, as it last said (adbState): grant, adb, wifiAdb, port...
    // An older screen's update, the old way: a part at a time, the next once the last has gone out.
    struct PacedUpdate {
        QFile file;
        int next = 0, parts = 0;
        qint64 size = 0;
        int build = 0;
        QString name, sha256;
    };
    std::unique_ptr<PacedUpdate> paced;
    // A download connection (no session): the update file's bytes, streamed from the disk.
    bool downloader = false;
    std::unique_ptr<QFile> download;
    qint64 downloadLeft = 0;
    qint64 downloadMoved = 0;   // when bytes last went out
};

namespace {

// A screen's state, piece by piece, and which change signal says each one
// may have changed (its property's NOTIFY, the same signal the screen on
// this computer redraws by). After a change only those pieces are made
// again; a piece without one is made every time.
struct StatePiece {
    QString key;
    QMetaProperty property;
    quint32 bit;
};
constexpr quint32 kAlways = 1u << 31;

// Big, and shown on few screens: sent only to a screen that asks (a screen
// too old to ask gets everything).
bool onRequest(const QString &key)
{
    // The closed checks, and the whole item list (a retail price book is tens of thousands of items):
    // scans and typed numbers ask the main computer (itemForCode), so only the screens that list the
    // items (Menu Builder, the menu grid, Sold Out) ask for it.
    // The Labels screen and Item Look Up (retailLabels) likewise: only to a screen showing one.
    // Menu Builder's own list (builderItems) and its tree (builderTree) too.
    // Find's answer (itemSearch) too.
    // Find a Tablet's list (tablets) too.
    // Mass Updates' grid (massUpdate) too, and its Buydowns (buydowns) and System Discounts (systemDiscounts).
    // Quick Label's (quickLabel, with its picture) too.
    return key == u"closedChecks" || key == u"menuItems" || key == u"retailLabels" || key == u"quickLabel" || key == u"builderItems" || key == u"builderTree" || key == u"itemSearch"
           || key == u"tablets" || key == u"exceptionSearch" || key == u"massUpdate" || key == u"buydowns" || key == u"systemDiscounts" || key == u"kits"
           || key == u"transfers" || key == u"retailReceiving" || key == u"retailStockCard";
}

// All a billboard is ever sent (the owner: signage only, never any customer or sale): who it is,
// the store's name and language, its own screen setting, and the slides, pictures and logo.
bool forBillboard(const QString &key)
{
    static const QSet<QString> keys = {u"terminalName"_s, u"storeName"_s, u"storeLanguage"_s, u"language"_s,
                                       u"screenMode"_s, u"adminRevision"_s, u"storeImages"_s, u"storeLogo"_s,
                                       u"billboard"_s};
    return keys.contains(key);
}

// What a billboard may ask the store for: its pictures (storeImage, only the slides' and the
// logo: see allowedForBillboard) and the manager's PIN that closes it.
bool billboardCall(const QString &method)
{
    return method == u"storeImage" || method == u"leaveBillboard";
}

// Videos are sent to billboards a part at a time, each asked for (memory stays small on both
// sides, however long the video).
constexpr qint64 kVideoChunk = 512 * 1024;

// Updates the old way: parts this big, the next only once less than kPacedWindow waits to go out, so a
// ping is never more than a few seconds behind, even on slow Wi-Fi (the old screens give up on a store
// silent 10 s, and the store on a screen that hasn't answered for 15 s).
constexpr qint64 kPacedChunk = 128 * 1024;
constexpr qint64 kPacedWindow = 256 * 1024;
// Downloads (their own connection): read from the disk this much at a time, at most this much waiting.
constexpr qint64 kDownloadChunk = 256 * 1024;
constexpr qint64 kDownloadWindow = 2 * 1024 * 1024;
// A download that has sent nothing this long is given up (the screen tries again from where it got to).
constexpr qint64 kDownloadStuckMs = 60'000;
constexpr qint64 kTicketMs = 24 * 3600 * 1000;

// What waits to go out on a connection: not yet encrypted, and encrypted but not yet sent (a QSslSocket's
// bytesToWrite() is only the first, which it empties into the second at once).
qint64 queued(const QSslSocket *s)
{
    return s->bytesToWrite() + s->encryptedBytesToWrite();
}

// Screens that ask for things (this version) get the open checks in two
// parts (the shared part made and sent once a round); older ones the list.
bool notFor(bool subscribes, const QString &key)
{
    return subscribes ? key == u"openChecks" : key == u"openChecksShared" || key == u"openChecksViewer";
}

const std::vector<StatePiece> &statePieces()
{
    static const std::vector<StatePiece> pieces = [] {
        std::vector<StatePiece> out;
        const QMetaObject &mo = app::PosSession::staticMetaObject;
        QList<int> signalIndexes;
        for (const QString &key : app::PosSession::stateKeys()) {
            const int i = mo.indexOfProperty(key.toLatin1().constData());
            Q_ASSERT(i >= 0);
            const QMetaProperty p = mo.property(i);
            quint32 bit = kAlways;
            if (p.hasNotifySignal()) {
                int at = int(signalIndexes.indexOf(p.notifySignalIndex()));
                if (at < 0) {
                    at = int(signalIndexes.size());
                    signalIndexes << p.notifySignalIndex();
                }
                bit = at < 31 ? 1u << at : kAlways;
            }
            out.push_back({key, p, bit});
        }
        return out;
    }();
    return pieces;
}

// The shared data a list or map's copies point at (the same in every copy
// of one value; null for small values, compared as usual).
const void *identity(const QVariant &v)
{
    switch (v.metaType().id()) {
    case QMetaType::QVariantList: {
        const auto &l = *static_cast<const QVariantList *>(v.constData());
        return l.isEmpty() ? nullptr : static_cast<const void *>(l.constData());
    }
    case QMetaType::QStringList: {
        const auto &l = *static_cast<const QStringList *>(v.constData());
        return l.isEmpty() ? nullptr : static_cast<const void *>(l.constData());
    }
    case QMetaType::QVariantMap: {
        const auto &m = *static_cast<const QVariantMap *>(v.constData());
        return m.isEmpty() ? nullptr : static_cast<const void *>(&*m.constBegin());
    }
    default:
        return nullptr;
    }
}

// A value as JSON text, through Qt's JSON classes (anything unusual).
QByteArray qtJsonText(const QVariant &v)
{
    const QJsonValue j = QJsonValue::fromVariant(v);
    if (j.isArray())
        return QJsonDocument(j.toArray()).toJson(QJsonDocument::Compact);
    if (j.isObject())
        return QJsonDocument(j.toObject()).toJson(QJsonDocument::Compact);
    const QByteArray wrapped = QJsonDocument(QJsonArray{j}).toJson(QJsonDocument::Compact);
    return wrapped.mid(1, wrapped.size() - 2);
}

void appendJsonString(QByteArray &out, const QString &s)
{
    out += '"';
    const QByteArray utf8 = s.toUtf8();
    qsizetype from = 0;
    for (qsizetype i = 0; i < utf8.size(); ++i) {
        const auto ch = static_cast<unsigned char>(utf8[i]);
        if (ch >= 0x20 && ch != '"' && ch != '\\')
            continue;
        out.append(utf8.constData() + from, i - from);
        from = i + 1;
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default: {
            char u[7];
            std::snprintf(u, sizeof u, "\\u%04x", ch);
            out += u;
        }
        }
    }
    out.append(utf8.constData() + from, utf8.size() - from);
    out += '"';
}

bool appendJson(QByteArray &out, const QVariant &v)
{
    switch (v.metaType().id()) {
    case QMetaType::UnknownType:
    case QMetaType::Nullptr:
        out += "null";
        return true;
    case QMetaType::Bool:
        out += v.toBool() ? "true" : "false";
        return true;
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::Long:
    case QMetaType::LongLong:
    case QMetaType::Short:
    case QMetaType::UShort:
        out += QByteArray::number(v.toLongLong());
        return true;
    case QMetaType::Double:
    case QMetaType::Float: {
        const double d = v.toDouble();
        if (!std::isfinite(d))
            out += "null";
        else if (d == std::trunc(d) && std::abs(d) < 1e15)
            out += QByteArray::number(qint64(d));
        else
            out += QByteArray::number(d, 'g', QLocale::FloatingPointShortest);
        return true;
    }
    case QMetaType::QString:
        appendJsonString(out, *static_cast<const QString *>(v.constData()));
        return true;
    case QMetaType::QStringList: {
        out += '[';
        bool first = true;
        for (const QString &s : *static_cast<const QStringList *>(v.constData())) {
            if (!std::exchange(first, false))
                out += ',';
            appendJsonString(out, s);
        }
        out += ']';
        return true;
    }
    case QMetaType::QVariantList: {
        out += '[';
        bool first = true;
        for (const QVariant &e : *static_cast<const QVariantList *>(v.constData())) {
            if (!std::exchange(first, false))
                out += ',';
            if (!appendJson(out, e))
                return false;
        }
        out += ']';
        return true;
    }
    case QMetaType::QVariantMap: {   // sorted by key, as QJsonObject writes it
        out += '{';
        bool first = true;
        const auto &m = *static_cast<const QVariantMap *>(v.constData());
        for (auto it = m.cbegin(); it != m.cend(); ++it) {
            if (!std::exchange(first, false))
                out += ',';
            appendJsonString(out, it.key());
            out += ':';
            if (!appendJson(out, it.value()))
                return false;
        }
        out += '}';
        return true;
    }
    default:
        return false;   // anything else: Qt's way
    }
}

} // namespace

// A value as JSON text: written straight from the data (the updates to every
// screen are mostly this), or Qt's way for anything unusual.
QByteArray jsonText(const QVariant &v)
{
    QByteArray out;
    out.reserve(256);
    return appendJson(out, v) ? out : qtJsonText(v);
}

namespace {

// The bit for a change signal (kAlways for one no piece names).
quint32 bitOfSignal(const QMetaMethod &signal)
{
    for (const StatePiece &p : statePieces())
        if (p.property.hasNotifySignal() && p.property.notifySignalIndex() == signal.methodIndex())
            return p.bit;
    return kAlways;
}

} // namespace

PosServer::PosServer(app::PosShared *shared, LayoutHub *layouts, QObject *parent)
    : QObject(parent)
    , shared_(shared)
    , layouts_(layouts)
{
    server_.setSslConfiguration(tlsConfiguration());
    connect(&server_, &QTcpServer::pendingConnectionAvailable, this, &PosServer::onNewConnection);
    connect(&server_, &QSslServer::preSharedKeyAuthenticationRequired, this, &PosServer::onPreSharedKey);
    connect(&server_, &QSslServer::errorOccurred, this, [](QSslSocket *socket, QAbstractSocket::SocketError e) {
        if (e == QAbstractSocket::SslHandshakeFailedError)
            qCInfo(lcServer).noquote() << "refused a device without a valid key from"
                                       << socket->peerAddress().toString();
    });
    connect(shared_, &app::PosShared::adminChanged, this, &PosServer::dropRevoked);
    // screens.json for the Pi's scripts: soon after a change, and once a minute.
    screensSoon_.setSingleShot(true);
    screensSoon_.setInterval(300);
    connect(&screensSoon_, &QTimer::timeout, this, &PosServer::writeScreensFile);
    screensTimer_.setInterval(60'000);
    connect(&screensTimer_, &QTimer::timeout, this, &PosServer::writeScreensFile);
    connect(this, &PosServer::terminalsChanged, this, &PosServer::screensChanged);
    // Find a Tablet: a message to one paired screen (not a billboard: a TV gets only its slides).
    shared_->sendToScreen = [this](const std::string &terminalId, const QJsonObject &message) {
        bool sent = false;
        for (auto &c : connections_)
            if (c->session && !c->billboard && !c->standby && c->terminalId.toStdString() == terminalId) {
                c->channel->send(message);
                sent = true;
            }
        return sent;
    };
    // Terminals find this server again by its id after an address change;
    // the standby connects with the store's server key.
    if (shared_->settings.serverId.empty() || shared_->settings.replicaKey.empty()) {
        if (shared_->settings.serverId.empty())
            shared_->settings.serverId = newDeviceId().toStdString();
        if (shared_->settings.replicaKey.empty())
            shared_->settings.replicaKey = newDeviceKey().toBase64().toStdString();
        shared_->saveSettings();
    }
    // Every 3 s: the standby knows the main is alive, and each terminal
    // that it still has the store. A terminal that answers pings and then
    // says nothing for 15 s is gone (out of Wi-Fi range: its socket never
    // closes by itself), so the check it had open is free again.
    pingTimer_.setInterval(3'000);
    connect(&pingTimer_, &QTimer::timeout, this, [this] {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        std::vector<Connection *> silent;
        std::vector<Connection *> stuck;
        for (auto &c : connections_) {
            if ((c->standby && c->synced) || c->session)
                c->channel->send({{u"t"_s, u"ping"_s}});
            if (c->session && c->answersPings && now - c->heard > silentMs_)
                silent.push_back(c.get());
            if (c->download && now - c->downloadMoved > kDownloadStuckMs)
                stuck.push_back(c.get());
        }
        for (Connection *c : silent) {
            qCWarning(lcServer) << "terminal stopped answering:" << c->session->terminalName();
            c->socket->abort();
            drop(c);
        }
        for (Connection *c : stuck) {
            qCWarning(lcServer) << "an update download stopped moving; closed (the screen picks it up again)";
            c->socket->abort();
            drop(c);
        }
    });
    pingTimer_.start();
    flushTimer_.setSingleShot(true);
    // Every screen's update at most every 80 ms (busy: many changes in one
    // round); the screen that made a change gets its own at once. A round
    // that took long (many screens, a big day) waits twice that before the
    // next, so the updates never take more than a third of this computer's
    // time and its own screen stays quick.
    flushTimer_.setInterval(80);
    connect(&flushTimer_, &QTimer::timeout, this, [this] {
        QElapsedTimer t;
        t.start();
        // Timed with its pieces (over 500 ms: a "slow: server update ..." line in the log).
        app::SlowLog slow(u"round"_s, u"server update to %1 screens"_s.arg(connections_.size()));
        shared_->beginMemo();
        inRound_ = true;
        for (auto &c : connections_)
            flush(c.get());
        inRound_ = false;
        roundJson_.clear();
        roundSame_.clear();
        shared_->endMemo();
        updateNsecs_ += t.nsecsElapsed();
        ++updateRounds_;
        flushTimer_.setInterval(std::clamp(int(2 * t.elapsed()), 80, 2000));
    });
    tickTimer_.setInterval(30'000);
    // Now and then everything (times that move on their own: minutes seated).
    connect(&tickTimer_, &QTimer::timeout, this, [this] {
        for (auto &c : connections_)
            c->dirty = ~0u;
        scheduleFlushAll();
    });
    tickTimer_.start();

    // Pages saved anywhere reach every other terminal.
    connect(layouts_, &LayoutHub::layoutChanged, this, [this](const layout::Layout &layout, const void *origin) {
        const QJsonObject msg{{u"t"_s, u"layout"_s}, {u"layout"_s, layout.toJson()}};
        for (auto &c : connections_) {
            if ((c->session && !c->billboard && c.get() != origin) || (c->standby && c->synced))
                c->channel->send(msg);
        }
    });
}

PosServer::~PosServer()
{
    shared_->sendToScreen = {};
    for (auto &c : connections_) {
        if (c->session && !c->terminalId.isEmpty()) {
            app::PosShared::ScreenLink &link = shared_->screenLinks[c->terminalId.toStdString()];
            link.links = std::max(0, link.links - 1);
            link.lastSeen = shared_->now();
        }
        c->socket->disconnect(this);
        c->socket->abort();
    }
}

bool PosServer::listen(const QHostAddress &address, quint16 port)
{
    if (!tlsAvailable(&error_))
        return false;
    error_.clear();
    listenAddress_ = address;
    listenPort_ = port;
    lastAccepted_ = QDateTime::currentMSecsSinceEpoch();
    // Room for every screen reconnecting at once, with some still in their handshake.
    server_.setMaxPendingConnections(256);
    if (!server_.listen(address, port))
        return false;
    // Each minute: when no connection has come in for two, the listener is closed and opened again
    // (screens already in keep their own connections). A listener that stopped taking connections
    // (Qt counting handshakes that never finished) comes back by itself instead of every screen
    // waiting on "Reconnecting" until ViewTouch is restarted.
    if (!listenTimer_.isActive()) {
        listenTimer_.setInterval(60'000);
        connect(&listenTimer_, &QTimer::timeout, this, [this] {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (!server_.isListening() || now - lastAccepted_ < 120'000)
                return;
            const qsizetype paired = std::ranges::count_if(shared_->settings.terminals,
                                                           [](const core::TerminalConfig &t) { return !t.key.empty(); });
            server_.close();
            if (!server_.listen(listenAddress_, listenPort_)) {
                qCWarning(lcServer).noquote() << "couldn't open the screens' port again:" << server_.errorString();
                return;
            }
            lastAccepted_ = now;
            if (terminalCount() < paired)
                qCInfo(lcServer) << "renewed the screens' port:" << terminalCount() << "of" << paired << "screens in";
        });
        listenTimer_.start();
    }
    return true;
}

void PosServer::onPreSharedKey(QSslSocket *socket, QSslPreSharedKeyAuthenticator *auth)
{
    const QByteArray identity = auth->identity();
    QByteArray key;
    if (identity == PairingIdentity) {
        if (const app::PosShared::Pairing *p = shared_->activePairing()) {
            if (!pairingKeys_.contains(p->code))
                pairingKeys_.insert(p->code, pairingKey(p->code));
            key = pairingKeys_.value(p->code);
            socket->setProperty("vtPairingCode", p->code);
        }
    } else if (identity.startsWith("r:")
               && QString::fromLatin1(identity.mid(2)) == QString::fromStdString(shared_->settings.serverId)) {
        key = QByteArray::fromBase64(QByteArray::fromStdString(shared_->settings.replicaKey));
        socket->setProperty("vtStandby", true);
    } else if (identity.startsWith("t:")) {
        const QString id = QString::fromLatin1(identity.mid(2));
        if (const core::TerminalConfig *t = shared_->settings.pairedTerminal(id.toStdString())) {
            key = QByteArray::fromBase64(QByteArray::fromStdString(t->key));
            socket->setProperty("vtTerminalId", id);
        }
    }
    // Unknown device or no pairing open: a key nobody has, so the handshake fails.
    auth->setPreSharedKey(key.isEmpty() ? newDeviceKey() : key);
}

int PosServer::terminalCount() const
{
    return int(std::ranges::count_if(connections_, [](const auto &c) { return c->session != nullptr; }));
}

void PosServer::onNewConnection()
{
    while (auto *socket = qobject_cast<QSslSocket *>(server_.nextPendingConnection())) {
        lastAccepted_ = QDateTime::currentMSecsSinceEpoch();
        auto c = std::make_unique<Connection>();
        c->socket = socket;
        c->terminalId = socket->property("vtTerminalId").toString();
        c->pairingCode = socket->property("vtPairingCode").toString();
        c->standby = socket->property("vtStandby").toBool();
        c->since = QDateTime::currentMSecsSinceEpoch();
        c->channel = std::make_unique<LineChannel>(socket);
        Connection *raw = c.get();
        connections_.push_back(std::move(c));
        connect(socket, &QTcpSocket::readyRead, this, [this, raw] { onReadyRead(raw); });
        // An update on its way goes on as the last of it leaves.
        // (Encrypted bytes leaving: what's queued shrank.)
        connect(socket, &QSslSocket::encryptedBytesWritten, this, [this, raw] {
            if (raw->paced)
                pumpPacedUpdate(raw);
            if (raw->download) {
                raw->downloadMoved = QDateTime::currentMSecsSinceEpoch();
                pumpDownload(raw);
            }
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, raw] { drop(raw); });
    }
}

void PosServer::onReadyRead(Connection *c)
{
    c->heard = QDateTime::currentMSecsSinceEpoch();
    bool overflow = false;
    const QList<QJsonObject> messages = c->channel->receive(&overflow);
    if (overflow) {
        qCWarning(lcServer) << "message too large; dropping terminal";
        c->socket->abort();
        return;
    }
    for (const QJsonObject &m : messages) {
        handle(c, m);
        // handle() may have dropped the connection.
        if (std::ranges::none_of(connections_, [c](const auto &x) { return x.get() == c; }))
            return;
    }
}

void PosServer::handle(Connection *c, const QJsonObject &m)
{
    const QString type = m.value(u"t").toString();

    if (!c->pairingCode.isEmpty()) {   // a device pairing: nothing else is allowed
        if (type == u"pair")
            pair(c, m);
        else
            c->socket->abort();
        return;
    }

    if (c->standby) {   // the store's standby: its copy, then every change
        if (type == u"hello" && !c->synced && snapshot_) {
            const QByteArray db = snapshot_();
            constexpr qsizetype chunk = 1 << 20;
            const int parts = int((db.size() + chunk - 1) / chunk);
            for (int i = 0; i < parts; ++i)
                c->channel->send({{u"t"_s, u"snap"_s}, {u"i"_s, i}, {u"n"_s, parts},
                                  {u"data"_s, QString::fromLatin1(db.mid(i * chunk, chunk).toBase64())}});
            c->channel->send({{u"t"_s, u"layout"_s}, {u"layout"_s, layouts_->layout().toJson()}});
            c->synced = true;
            qCInfo(lcServer) << "standby connected; sent the database," << db.size() << "bytes";
            emit standbyChanged();
        }
        return;
    }

    if (c->downloader)   // a download connection: nothing more to say
        return;
    if (type == u"download" && !c->session) {
        startDownload(c, m);
        return;
    }
    if (type == u"pong") {
        c->answersPings = true;
        return;
    }
    if (type == u"hello") {
        if (c->session)
            return;
        // The name the device was paired under, not what it says.
        const core::TerminalConfig *paired = shared_->settings.pairedTerminal(c->terminalId.toStdString());
        if (!paired) {
            c->socket->abort();
            return;
        }
        // Set up as a self-order kiosk or a time clock (vtmodern-setup): taken
        // when Manager -> Terminals has no screen for it yet.
        const std::string wanted = m.value(u"screen").toString().toStdString();
        if (paired->screen.empty() && (wanted == "selfOrder" || wanted == "timeClock" || wanted == "billboard"))
            for (core::TerminalConfig &t : shared_->settings.terminals)
                if (t.id == paired->id) {
                    t.screen = wanted;
                    shared_->saveSettings();
                    emit shared_->adminChanged();
                }
        const QString name = QString::fromStdString(paired->name);
        c->build = m.value(u"build").toInt();
        c->fastUpdates = m.value(u"updates").toInt() >= 2;
        if (const QString why = m.value(u"lastDrop").toString(); !why.isEmpty())   // why it was cut off before
            qCInfo(lcServer).noquote() << name << "is back; it had lost the store:" << why;
        c->version = m.value(u"version").toString();
        c->platform = m.value(u"platform").toString();
        c->session = std::make_unique<app::PosService>(shared_, name);
        app::PosService *s = c->session.get();
        c->billboard = paired->screen == "billboard";
        // Find a Tablet: connected now, and what it runs (kept, so a tablet that is off is still
        // listed). Saved quietly: no screen needs to hear of it (adminChanged would also have
        // every screen fetch the store's settings again).
        {
            app::PosShared::ScreenLink &link = shared_->screenLinks[paired->id];
            ++link.links;
            link.since = link.lastSeen = shared_->now();
            if (!c->platform.isEmpty() && c->platform.toStdString() != paired->platform)
                for (core::TerminalConfig &t : shared_->settings.terminals)
                    if (t.id == paired->id) {
                        t.platform = c->platform.toStdString();
                        if (shared_->sink)
                            shared_->sink->saveSettings(shared_->settings);
                    }
            QMetaObject::invokeMethod(shared_, &app::PosShared::networkChanged, Qt::QueuedConnection);
        }
        remember(c);
        if (c->billboard) {   // a TV with the store's slides: nothing else, ever
            welcomeBillboard(c);
            return;
        }
        if (paired->screen == "selfOrder")   // Manager -> Terminals: a kiosk for guests
            s->enableSelfOrder();
        // Any change to this session's state is sent out on the next flush
        // (the pieces that signal names).
        for (auto signal : {&app::PosSession::sessionChanged, &app::PosSession::entryChanged,
                            &app::PosSession::qualifierChanged, &app::PosSession::checkChanged,
                            &app::PosSession::openChecksChanged, &app::PosSession::kitchenChanged,
                            &app::PosSession::drawerChanged, &app::PosSession::dayChanged,
                            &app::PosSession::adminChanged}) {
            const quint32 bit = bitOfSignal(QMetaMethod::fromSignal(signal));
            connect(s, signal, this, [this, c, bit] {
                c->dirty |= bit;
                scheduleFlushAll();
            });
        }
        connect(s, &app::PosSession::notice, this, [this, c](const QString &text) {
            c->notices << text;
            if (c != calling_)
                scheduleFlushAll();   // a notice of its own (a TV's answer): sent with the next round
        });
        connect(s, &app::PosSession::checkClosed, this, [c](qint64 id) {
            c->events << QJsonObject{{u"t"_s, u"event"_s}, {u"e"_s, u"checkClosed"_s}, {u"v"_s, id}};
        });
        connect(s, &app::PosSession::refundToGive, this, [c](qint64 id) {
            c->events << QJsonObject{{u"t"_s, u"event"_s}, {u"e"_s, u"refundToGive"_s}, {u"v"_s, id}};
        });
        c->subscribes = m.value(u"subscribes").toBool();
        c->sent = s->snapshot();
        for (auto it = c->sent.begin(); it != c->sent.end();)
            it = (c->subscribes && onRequest(it.key())) || notFor(c->subscribes, it.key()) ? c->sent.erase(it) : std::next(it);
        c->dirty = 0;
        // What the store runs, and an update for this screen if it has one.
        const AppBuild me = appBuild();
        QJsonObject welcome{{u"t"_s, u"welcome"_s}, {u"protocol"_s, ProtocolVersion},
                            {u"version"_s, me.version}, {u"build"_s, me.number},
                            {u"layout"_s, layouts_->layout().toJson()},
                            {u"state"_s, QJsonObject::fromVariantMap(c->sent)}};
        if (const UpdateFile u = updateFor(c->platform, c->build); !u.path.isEmpty())
            welcome.insert(u"update"_s, QJsonObject{{u"name"_s, QFileInfo(u.path).fileName()}, {u"build"_s, u.build},
                                                    {u"size"_s, QFileInfo(u.path).size()}});
        c->channel->send(welcome);
        // An older screen whose update the old way was cut off shows "Getting the update... N%" for
        // good, with no Update Now (HCA 2026-11-15): this clears it. Also once to every older screen
        // with an update after this server starts (one cut off before it did is stuck the same way).
        if (!c->fastUpdates && welcome.contains(u"update"_s)
            && (cutUpdates_.remove(c->terminalId) || !toldOld_.contains(c->terminalId))) {
            toldOld_.insert(c->terminalId);
            c->channel->send({{u"t"_s, u"updateError"_s},
                              {u"text"_s, tr("A new version is ready: a manager can tap Update Now to get it.")}});
        }
        qCInfo(lcServer) << "terminal connected:" << name;
        emit terminalsChanged();
        return;
    }
    if (!c->session) {
        c->channel->send({{u"t"_s, u"error"_s}, {u"text"_s, u"say hello first"_s}});
        return;
    }
    if (c->billboard) {
        handleBillboard(c, m);
        return;
    }
    if (type == u"want") {
        // A screen showing (or not any more) something sent only on request.
        const QString key = m.value(u"k").toString();
        if (!onRequest(key))
            return;
        c->sent.remove(key);
        if (m.value(u"on").toBool()) {
            c->wanted.insert(key);
            c->dirty = ~0u;
            flush(c);
        } else {
            c->wanted.remove(key);
        }
        return;
    }
    if (type == u"getUpdate") {
        sendUpdate(c, m.value(u"fast").toBool(), m.value(u"auto").toBool());
        return;
    }
    if (type == u"updateState") {
        const QString state = m.value(u"state").toString().left(160);
        if (state != c->updateState) {
            c->updateState = state;
            remember(c);
            screensChanged();
        }
        return;
    }
    if (type == u"health") {
        // A tablet's health (TabletCare): numbers and yes/no only.
        const QJsonObject a = m.value(u"health").toObject();
        QVariantMap health;
        for (const auto key : {u"battery"_s, u"rssi"_s, u"uptime"_s, u"restarts"_s, u"reconnects"_s})
            if (a.contains(key))
                health.insert(key, qint64(a.value(key).toDouble()));
        if (a.contains(u"charging"_s))
            health.insert(u"charging"_s, a.value(u"charging").toBool());
        if (a.contains(u"lastRestart"_s))
            health.insert(u"lastRestart"_s, a.value(u"lastRestart").toString().left(120));
        if (health != c->health) {
            c->health = health;
            remember(c);
            screensChanged();
            emit terminalsChanged();
        }
        return;
    }
    if (type == u"tabletLog") {
        appendTabletLog(c->session->terminalName(), m.value(u"lines").toArray());
        return;
    }
    if (type == u"adbState") {
        // A tablet's Wireless debugging (HCA 2026-11-22: port 5555 never came back after a restart and the
        // Pi couldn't tell why): only these, as plain values.
        const QJsonObject a = m.value(u"adb").toObject();
        QVariantMap adb{{u"grant"_s, a.value(u"grant").toBool()}, {u"adb"_s, a.value(u"adb").toBool()},
                        {u"wifiAdb"_s, a.value(u"wifiAdb").toBool()}};
        for (const auto key : {u"port"_s, u"tlsPort"_s, u"tcpPort"_s}) {
            const int port = a.value(key).toInt();
            adb.insert(key, port > 0 && port < 65536 ? port : 0);
        }
        if (adb != c->adb) {
            c->adb = adb;
            remember(c);
            screensChanged();
            emit terminalsChanged();   // Manager > Network shows it
        }
        return;
    }

    if (type == u"call") {
        const qint64 id = m.value(u"id").toInteger();
        QVariant result;
        Connection *const outerCall = std::exchange(calling_, c);
        app::SlowLog slow(u"call"_s, u"%1 from %2"_s.arg(m.value(u"m").toString(), c->session->terminalName()));
        // A self-order kiosk, a time clock, a board: a screen anyone walks up to, nobody logged in. What
        // isn't theirs to do, it can't ask (upstream 74694b69).
        static const QSet<QString> notOnKiosks{u"kitchenSoldOut"_s, u"sendMessage"_s, u"openCheck"_s,
                                               u"adminSave"_s, u"adminDelete"_s, u"offlineChecks"_s};
        const core::TerminalConfig *pairedScreen = shared_->settings.pairedTerminal(c->terminalId.toStdString());
        const std::string screenKind = pairedScreen ? pairedScreen->screen : std::string();
        if ((screenKind == "selfOrder" || screenKind == "timeClock" || screenKind == "nowServing"
             || screenKind == "menuBoard")
            && notOnKiosks.contains(m.value(u"m").toString()))
            result = false;
        else
            c->session->invoke(m.value(u"m").toString(), m.value(u"a").toArray().toVariantList(),
                               [&result](const QVariant &r) { result = r; });
        slow.mark(u"call"_s);
        // State (and events) before the reply (nothing changes meanwhile: shared parts made once).
        shared_->beginMemo();
        inRound_ = true;
        flush(c);
        inRound_ = false;
        roundJson_.clear();
        roundSame_.clear();
        shared_->endMemo();
        calling_ = outerCall;
        c->channel->send({{u"t"_s, u"reply"_s}, {u"id"_s, id}, {u"r"_s, QJsonValue::fromVariant(result)}});
        for (const QString &n : std::exchange(c->notices, {}))
            c->channel->send({{u"t"_s, u"notice"_s}, {u"text"_s, n}});
        scheduleFlushAll();
        return;
    }

    if (type == u"saveLayout") {
        const qint64 id = m.value(u"id").toInteger();
        QStringList errors;
        QString error;
        bool ok = false;
        if (!c->session->can(u"layout.edit"_s)) {
            error = tr("%1 may not edit pages.").arg(c->session->userName());
        } else if (auto layout = layout::Layout::fromJson(m.value(u"layout").toObject(), &errors)) {
            ok = layouts_->save(*layout, &error, c);
        } else {
            error = errors.join(u'\n');
        }
        c->channel->send({{u"t"_s, u"reply"_s}, {u"id"_s, id},
                          {u"r"_s, QJsonObject{{u"ok"_s, ok}, {u"error"_s, error}}}});
        return;
    }
}

// --- billboards: TVs around the store with the guest-screen slides (signage only) -------------

void PosServer::welcomeBillboard(Connection *c)
{
    app::PosService *s = c->session.get();
    // Slides, pictures and the logo are the store's settings: they change with adminChanged (and
    // every 30 s anyway, for the billboard's hours). No check, kitchen or day signals at all.
    const quint32 bit = bitOfSignal(QMetaMethod::fromSignal(&app::PosSession::adminChanged));
    connect(s, &app::PosSession::adminChanged, this, [this, c, bit] {
        c->dirty |= bit;
        scheduleFlushAll();
    });
    connect(s, &app::PosSession::notice, this, [c](const QString &text) { c->notices << text; });
    c->subscribes = true;
    c->sent.clear();
    {
        const i18n::Scope language([s] { return s->language(); });
        for (const StatePiece &p : statePieces())
            if (forBillboard(p.key))
                c->sent.insert(p.key, p.property.read(s));
    }
    c->dirty = 0;
    // No pages (a billboard shows none) and no update offer (billboards are updated from the Pi).
    const AppBuild me = appBuild();
    c->channel->send(QJsonObject{{u"t"_s, u"welcome"_s}, {u"protocol"_s, ProtocolVersion},
                                 {u"version"_s, me.version}, {u"build"_s, me.number},
                                 {u"layout"_s, QJsonObject()}, {u"state"_s, QJsonObject::fromVariantMap(c->sent)}});
    qCInfo(lcServer) << "billboard connected:" << s->terminalName();
    emit terminalsChanged();
}

bool PosServer::allowedForBillboard(const QString &ref) const
{
    if (ref.isEmpty())
        return false;
    if (ref.toStdString() == shared_->settings.displayLogo)
        return true;
    const auto onList = [&](const std::vector<std::string> &list) {
        return std::ranges::any_of(list, [&](const std::string &sl) { return QString::fromStdString(sl) == u"image:"_s + ref; });
    };
    // The guest screen's slides, or a billboard's own (Store Settings > Billboards).
    if (onList(shared_->settings.displaySlides))
        return true;
    return std::ranges::any_of(shared_->settings.terminals, [&](const core::TerminalConfig &t) {
        return t.screen == "billboard" && t.billboardOwnSlides && onList(t.billboardSlides);
    });
}

void PosServer::handleBillboard(Connection *c, const QJsonObject &m)
{
    const QString type = m.value(u"t").toString();
    if (type == u"getVideo") {
        sendVideoPart(c, m.value(u"name").toString(), m.value(u"at").toInteger());
        return;
    }
    if (type == u"call") {
        const qint64 id = m.value(u"id").toInteger();
        const QString method = m.value(u"m").toString();
        const QVariantList args = m.value(u"a").toArray().toVariantList();
        QVariant result = false;
        if (!billboardCall(method) || (method == u"storeImage" && !allowedForBillboard(args.value(0).toString())))
            qCInfo(lcServer).noquote() << "a billboard may not" << method << "- refused";
        else
            c->session->invoke(method, args, [&result](const QVariant &r) { result = r; });
        Connection *const outerCall = std::exchange(calling_, c);
        flush(c);
        calling_ = outerCall;
        c->channel->send({{u"t"_s, u"reply"_s}, {u"id"_s, id}, {u"r"_s, QJsonValue::fromVariant(result)}});
        for (const QString &n : std::exchange(c->notices, {}))
            c->channel->send({{u"t"_s, u"notice"_s}, {u"text"_s, n}});
        return;
    }
    if (type == u"saveLayout")
        c->channel->send({{u"t"_s, u"reply"_s}, {u"id"_s, m.value(u"id").toInteger()},
                          {u"r"_s, QJsonObject{{u"ok"_s, false}, {u"error"_s, tr("A billboard has no pages.")}}}});
    // Anything else (want, getUpdate...): nothing for a billboard.
}

bool PosServer::sentToBillboard(const QString &key)
{
    return forBillboard(key);
}

QString PosServer::guestVideoFile(const QString &dir, const QString &name)
{
    // A plain file name: no folders, nothing hidden, no way up or out.
    if (dir.isEmpty() || name.isEmpty() || name.size() > 255 || name.contains(u'/') || name.contains(u'\\')
        || name.startsWith(u'.') || name.contains(QChar(0)))
        return {};
    const QString root = QFileInfo(dir).canonicalFilePath();
    if (root.isEmpty())
        return {};
    // The real file (links followed): it must be a video right in the folder itself.
    const QFileInfo f(QDir(root).filePath(name));
    const QString real = f.canonicalFilePath();
    if (real.isEmpty())
        return {};
    const QFileInfo r(real);
    const QString suffix = r.suffix().toLower();
    if (!r.isFile() || r.absolutePath() != root || !(suffix == u"mp4" || suffix == u"m4v" || suffix == u"mov"))
        return {};
    return real;
}

QString PosServer::billboardVideo(const QString &name) const
{
    const QString file = guestVideoFile(guestVideoDir_, name);
    if (file.isEmpty())
        return {};
    // Only a video the store has on its slides now (the guest screen's, or a billboard's own).
    std::vector<std::string> lists = shared_->settings.displaySlides;
    for (const core::TerminalConfig &t : shared_->settings.terminals)
        if (t.screen == "billboard" && t.billboardOwnSlides)
            lists.insert(lists.end(), t.billboardSlides.begin(), t.billboardSlides.end());
    for (const std::string &sl : lists) {
        QString line = QString::fromStdString(sl);
        if (!line.startsWith(u"video:"))
            continue;
        line = line.mid(6);
        if (line.endsWith(u"#sound"))
            line.chop(6);
        if (QFileInfo(line).canonicalFilePath() == file)
            return file;
    }
    return {};
}

void PosServer::sendVideoPart(Connection *c, const QString &name, qint64 at)
{
    const auto refuse = [c, &name](const QString &why) {
        c->channel->send({{u"t"_s, u"videoError"_s}, {u"name"_s, name}, {u"text"_s, why}});
    };
    const QString file = billboardVideo(name);
    if (file.isEmpty())
        return refuse(tr("%1 is not a video on the guest screen.").arg(name));
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return refuse(tr("Can't read %1: %2").arg(name, f.errorString()));
    const qint64 size = f.size();
    if (at < 0 || at > size || !f.seek(at))
        return refuse(tr("Can't read %1: %2").arg(name, tr("no such part")));
    const QByteArray data = f.read(kVideoChunk);
    c->channel->send({{u"t"_s, u"videoPart"_s}, {u"name"_s, name}, {u"at"_s, at}, {u"size"_s, size},
                      {u"modified"_s, QFileInfo(file).lastModified().toMSecsSinceEpoch()},
                      {u"data"_s, QString::fromLatin1(data.toBase64())}});
}

void PosServer::pair(Connection *c, const QJsonObject &m)
{
    // The code must still be the open one: used once, and not after it expired.
    const app::PosShared::Pairing *open = shared_->activePairing();
    const QString name = m.value(u"name").toString().trimmed();
    const bool asStandby = m.value(u"role").toString() == u"standby";
    if (open && open->code == c->pairingCode && asStandby && !open->standby) {
        // A standby gets a full copy of the data: only with a code opened for it.
        c->channel->send({{u"t"_s, u"error"_s},
                          {u"text"_s, tr("That code is for screens. For a standby computer: Manager -> Terminals -> Pair a Standby Computer.")}});
        c->socket->disconnectFromHost();
        return;
    }
    if (!open || open->code != c->pairingCode || name.isEmpty()) {
        c->channel->send({{u"t"_s, u"error"_s},
                          {u"text"_s, name.isEmpty() ? tr("The terminal needs a name.")
                                                     : tr("That pairing code is no longer open.")}});
        c->socket->disconnectFromHost();
        return;
    }
    // A device paired under an existing terminal's name takes its place (a
    // replaced tablet keeps that terminal's printer and drawer settings).
    auto &list = shared_->settings.terminals;
    auto it = std::ranges::find_if(list, [&](const core::TerminalConfig &t) { return t.name == name.toStdString(); });
    // ...but not a tablet that's connected right now under that name: two tablets given the same
    // name (the model's, "TB305FU") bumped each other back to pairing (HCA, 2026-11-14).
    if (it != list.end() && !asStandby) {
        const QString taken = QString::fromStdString(it->id);
        const bool inUse = std::ranges::any_of(connections_, [&](const auto &other) {
            return other.get() != c && other->session && other->terminalId == taken;
        });
        if (inUse) {
            c->channel->send({{u"t"_s, u"error"_s},
                              {u"text"_s, tr("\"%1\" is a terminal that's connected right now: give this one another "
                                             "name (or remove \"%1\" in Manager -> Terminals to replace it).").arg(name)}});
            c->socket->disconnectFromHost();
            return;
        }
    }
    if (it == list.end()) {
        list.push_back({});
        it = list.end() - 1;
    }
    it->name = name.toStdString();
    it->id = newDeviceId().toStdString();
    const QByteArray key = newDeviceKey();
    it->key = key.toBase64().toStdString();
    it->pairedAt = shared_->now();
    // Paired as a billboard (vt-add-billboard: --pair with --screen billboard): one from the start.
    if (!asStandby && m.value(u"screen").toString() == u"billboard")
        it->screen = "billboard";
    const QString id = QString::fromStdString(it->id);
    shared_->pairing.reset();   // one device per code
    pairingKeys_.clear();
    // A new standby: a new store key for it (upstream 74694b69). The one before (replaced, or gone with an
    // old computer) can't copy the store, or answer for it on the network, any more.
    if (asStandby) {
        shared_->settings.replicaKey = newDeviceKey().toBase64().toStdString();
        for (auto &other : connections_)
            if (other.get() != c && other->standby)
                QMetaObject::invokeMethod(other->socket, [s = QPointer<QSslSocket>(other->socket)] { if (s) s->abort(); },
                                          Qt::QueuedConnection);
    }
    shared_->saveSettings();

    QJsonObject paired{{u"t"_s, u"paired"_s}, {u"id"_s, id}, {u"key"_s, QString::fromLatin1(key.toBase64())},
                       {u"name"_s, name}, {u"serverId"_s, QString::fromStdString(shared_->settings.serverId)},
                       {u"serverName"_s, QString::fromStdString(shared_->settings.storeName)}};
    if (asStandby)   // the store's standby server
        paired.insert(u"replicaKey"_s, QString::fromStdString(shared_->settings.replicaKey));
    c->channel->send(paired);
    c->socket->disconnectFromHost();
    qCInfo(lcServer).noquote() << "paired a new device:" << name;
}

void PosServer::replicate(const QJsonObject &op)
{
    for (auto &c : connections_)
        if (c->standby && c->synced)
            c->channel->send(op);
}

int PosServer::standbyCount() const
{
    return int(std::ranges::count_if(connections_, [](const auto &c) { return c->standby && c->synced; }));
}

QVariantList PosServer::connections() const
{
    QVariantList out;
    for (const auto &c : connections_) {
        if (!c->session && !c->standby)
            continue;
        const int mine = appBuild().number;
        out.append(QVariantMap{{u"name"_s, c->standby ? tr("Standby server") : c->session->terminalName()},
                               {u"address"_s, c->socket->peerAddress().toString().remove(u"::ffff:"_s)},
                               {u"since"_s, c->since}, {u"standby"_s, c->standby}, {u"billboard"_s, c->billboard},
                               {u"user"_s, c->session ? c->session->userName() : QString()},
                               {u"build"_s, c->build}, {u"version"_s, c->version}, {u"platform"_s, c->platform},
                               {u"behind"_s, !c->standby && mine > 0 && c->build < mine},
                               {u"ahead"_s, !c->standby && mine > 0 && c->build > mine},
                               {u"hasUpdate"_s, !c->standby && !updateFor(c->platform, c->build).path.isEmpty()},
                               {u"updateState"_s, c->updateState}, {u"adb"_s, c->adb},
                               {u"health"_s, c->health}});
    }
    return out;
}

void PosServer::remember(const Connection *c)
{
    if (c->terminalId.isEmpty() || c->standby)
        return;
    Heard &h = heard_[c->terminalId];
    h.ip = c->socket->peerAddress().toString().remove(u"::ffff:"_s);
    h.version = c->version;
    h.platform = c->platform;
    h.build = c->build;
    h.updateState = c->updateState;
    h.adb = c->adb;
    h.health = c->health;
}

void PosServer::setScreensFile(const QString &path)
{
    screensFile_ = path;
    if (path.isEmpty()) {
        screensTimer_.stop();
        return;
    }
    writeScreensFile();
    screensTimer_.start();
}

void PosServer::screensChanged()
{
    if (!screensFile_.isEmpty() && !screensSoon_.isActive())
        screensSoon_.start();
}

QVariantList PosServer::screens() const
{
    QVariantList out;
    for (const core::TerminalConfig &t : shared_->settings.terminals) {
        if (t.id.empty())
            continue;   // set up by name only: never connects
        const QString id = QString::fromStdString(t.id);
        const Connection *c = nullptr;
        for (const auto &x : connections_)
            if (x->session && !x->standby && !x->downloader && x->terminalId == id)
                c = x.get();
        const Heard h = heard_.value(id);
        QVariantMap row{{u"name"_s, QString::fromStdString(t.name)}, {u"connected"_s, c != nullptr},
                        {u"ip"_s, h.ip}, {u"platform"_s, h.platform.isEmpty() ? QString::fromStdString(t.platform) : h.platform},
                        {u"appVersion"_s, h.version}, {u"build"_s, h.build}, {u"updateState"_s, h.updateState},
                        {u"billboard"_s, t.screen == "billboard"}};
        if (!h.adb.isEmpty())
            row.insert(u"adb"_s, h.adb);
        if (!h.health.isEmpty())
            row.insert(u"health"_s, h.health);
        if (const auto it = shared_->screenLinks.find(t.id); it != shared_->screenLinks.end())
            row.insert(u"lastSeen"_s, qint64(it->second.lastSeen));
        out.append(row);
    }
    return out;
}

QString PosServer::tabletLogName(const QString &screen)
{
    QString name;
    for (const QChar ch : screen.left(60))
        name += ch.isLetterOrNumber() || ch == u'-' || ch == u'_' || ch == u' ' ? ch : u'_';
    name = name.trimmed();
    return (name.isEmpty() ? u"screen"_s : name) + u".log"_s;
}

void PosServer::appendTabletLog(const QString &screen, const QJsonArray &lines)
{
    if (tabletLogDir_.isEmpty() || lines.isEmpty())
        return;
    QDir().mkpath(tabletLogDir_);
    const QString path = QDir(tabletLogDir_).filePath(tabletLogName(screen));
    if (QFileInfo(path).size() > kTabletLogBytes) {   // the older lines to .log.1 (one older file kept)
        QFile::remove(path + u".1"_s);
        QFile::rename(path, path + u".1"_s);
    }
    QFile f(path);
    if (!f.open(QIODevice::Append | QIODevice::Text))
        return;
    int n = 0;
    for (const QJsonValue &line : lines) {
        if (++n > 200)   // at most 200 a pass
            break;
        QString text = line.toString().left(500);
        text.replace(u'\n', u' ').replace(u'\r', u' ');
        f.write(text.toUtf8() + '\n');
    }
}

bool PosServer::writeScreensFile()
{
    if (screensFile_.isEmpty())
        return false;
    QDir().mkpath(QFileInfo(screensFile_).absolutePath());
    QSaveFile f(screensFile_);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(QJsonArray::fromVariantList(screens())).toJson(QJsonDocument::Indented));
    return f.commit();
}

// --- updates for the screens ---------------------------------------------------------

namespace {

// What a file is for, from its name: the app for a tablet's processor, or a
// package for a Linux screen's ("" if neither).
QString platformOf(const QString &name)
{
    const QString n = name.toLower();
    if (n.endsWith(u".apk"_s)) {
        if (n.contains(u"arm64-v8a"_s)) return u"android-arm64"_s;
        if (n.contains(u"armeabi-v7a"_s)) return u"android-arm"_s;
        if (n.contains(u"x86_64"_s)) return u"android-x86_64"_s;
        return {};
    }
    if (n.endsWith(u".deb"_s) || n.endsWith(u".rpm"_s)) {
        if (n.contains(u"x86_64"_s) || n.contains(u"amd64"_s)) return u"linux-x86_64"_s;
        if (n.contains(u"aarch64"_s) || n.contains(u"arm64"_s)) return u"linux-arm64"_s;
    }
    return {};
}

} // namespace

QList<PosServer::UpdateFile> PosServer::updateFiles() const
{
    QList<UpdateFile> out;
    if (updatesDir_.isEmpty())
        return out;
    static const QRegularExpression buildIn(uR"((?:^|[-_.])b(\d+)(?:[-_.]|$))"_s);
    for (const QFileInfo &f : QDir(updatesDir_).entryInfoList(QDir::Files, QDir::Name)) {
        const auto m = buildIn.match(f.completeBaseName());
        const QString platform = platformOf(f.fileName());
        if (m.hasMatch() && !platform.isEmpty())
            out.append({f.absoluteFilePath(), m.captured(1).toInt(), platform});
    }
    std::ranges::sort(out, [](const UpdateFile &a, const UpdateFile &b) { return a.build > b.build; });
    return out;
}

PosServer::UpdateFile PosServer::updateFor(const QString &platform, int build) const
{
    for (const UpdateFile &u : updateFiles())
        if (u.platform == platform && u.build > build)
            return u;   // newest first
    return {};
}

QString PosServer::fingerprint(const QString &path)
{
    const QFileInfo info(path);
    Fingerprint &f = fingerprints_[path];
    const qint64 modified = info.lastModified().toMSecsSinceEpoch();
    if (f.size == info.size() && f.modified == modified && !f.sha256.isEmpty())
        return f.sha256;
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) {
        fingerprints_.remove(path);
        return {};
    }
    f = {info.size(), modified, QString::fromLatin1(hash.result().toHex())};
    return f.sha256;
}

// The update for this screen. Managers only: installing it is theirs to decide. A screen that can
// (fast) gets a ticket and downloads it on a connection of its own; an older one gets it in parts here.
void PosServer::sendUpdate(Connection *c, bool fast, bool byItself)
{
    const auto refuse = [c](const QString &why) { c->channel->send({{u"t"_s, u"updateError"_s}, {u"text"_s, why}}); };
    // A paired device fetching the store's own update by itself (a tablet set up for ViewTouch puts it
    // in while nobody is signed in): no manager needed. It only ever gets the update for itself.
    const bool paired = fast && byItself && !c->terminalId.isEmpty();
    if (!paired && !c->session->can(QString::fromLatin1(core::perm::Manager)))
        return refuse(tr("Updating a screen needs a manager."));
    const UpdateFile u = updateFor(c->platform, c->build);
    if (u.path.isEmpty())
        return refuse(tr("The store has no newer version for this screen."));
    const QString name = QFileInfo(u.path).fileName();
    const QString sha256 = fingerprint(u.path);
    const qint64 size = QFileInfo(u.path).size();
    if (sha256.isEmpty())
        return refuse(tr("Can't read %1.").arg(name));
    if (fast && !c->terminalId.isEmpty()) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (auto it = tickets_.begin(); it != tickets_.end();)
            it = it->expires < now ? tickets_.erase(it) : std::next(it);
        const QString token = QString::fromLatin1(newDeviceKey().toHex());
        tickets_.insert(token, {c->terminalId, u.path, sha256, size, now + kTicketMs});
        c->channel->send({{u"t"_s, u"updateTicket"_s}, {u"token"_s, token}, {u"name"_s, name},
                          {u"build"_s, u.build}, {u"size"_s, size}, {u"sha256"_s, sha256}});
        qCInfo(lcServer) << "update" << name << "ready to download for" << c->session->terminalName();
        return;
    }
    auto p = std::make_unique<Connection::PacedUpdate>();
    p->file.setFileName(u.path);
    if (!p->file.open(QIODevice::ReadOnly))
        return refuse(tr("Can't read %1: %2").arg(name, p->file.errorString()));
    p->size = size;
    p->parts = std::max(1, int((size + kPacedChunk - 1) / kPacedChunk));
    p->build = u.build;
    p->name = name;
    p->sha256 = sha256;
    c->paced = std::move(p);
    qCInfo(lcServer) << "sending" << name << "to" << c->session->terminalName() << "(the old way, in parts)";
    pumpPacedUpdate(c);
}

void PosServer::pumpPacedUpdate(Connection *c)
{
    while (c->paced && queued(c->socket) < kPacedWindow) {
        Connection::PacedUpdate &p = *c->paced;
        const QByteArray data = p.file.read(kPacedChunk);
        if (data.isEmpty() && p.size > 0) {
            c->channel->send({{u"t"_s, u"updateError"_s}, {u"text"_s, tr("Can't read %1.").arg(p.name)}});
            c->paced.reset();
            return;
        }
        QJsonObject part{{u"t"_s, u"updatePart"_s}, {u"i"_s, p.next}, {u"n"_s, p.parts},
                         {u"data"_s, QString::fromLatin1(data.toBase64())}};
        const bool last = ++p.next >= p.parts;
        if (last)
            part.insert(u"done"_s, QJsonObject{{u"name"_s, p.name}, {u"build"_s, p.build},
                                               {u"size"_s, p.size}, {u"sha256"_s, p.sha256}});
        c->channel->send(part);
        if (last) {
            qCInfo(lcServer) << "sent" << p.name << "to" << (c->session ? c->session->terminalName() : QString());
            c->paced.reset();
        }
    }
}

// A download connection: the device's own ticket, then the file from where it got to.
void PosServer::startDownload(Connection *c, const QJsonObject &m)
{
    c->downloader = true;
    const auto fail = [c](const QString &why) {
        c->channel->send({{u"t"_s, u"downloadError"_s}, {u"text"_s, why}});
        c->socket->disconnectFromHost();
    };
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto it = tickets_.constFind(m.value(u"token").toString());
    if (c->terminalId.isEmpty() || it == tickets_.cend() || it->terminalId != c->terminalId || it->expires < now)
        return fail(tr("This download has run out. A manager can tap Update Now again."));
    auto file = std::make_unique<QFile>(it->path);
    if (!file->open(QIODevice::ReadOnly))
        return fail(tr("Can't read %1: %2").arg(QFileInfo(it->path).fileName(), file->errorString()));
    if (file->size() != it->size || fingerprint(it->path) != it->sha256)
        return fail(tr("The update on the store's computer has changed. A manager can tap Update Now again."));
    qint64 from = m.value(u"from").toInteger();
    if (from < 0 || from > it->size)
        from = 0;
    if (!file->seek(from))
        return fail(tr("Can't read %1.").arg(QFileInfo(it->path).fileName()));
    ++downloadsStarted_;
    if (from > 0)
        ++downloadsResumed_;
    c->channel->send({{u"t"_s, u"downloadStart"_s}, {u"size"_s, it->size}, {u"from"_s, from}, {u"sha256"_s, it->sha256}});
    c->download = std::move(file);
    c->downloadLeft = it->size - from;
    c->downloadMoved = now;
    qCInfo(lcServer).noquote() << "downloading" << QFileInfo(it->path).fileName() << "from byte" << from;
    pumpDownload(c);
}

void PosServer::pumpDownload(Connection *c)
{
    while (c->download && c->downloadLeft > 0 && queued(c->socket) < kDownloadWindow) {
        const QByteArray data = c->download->read(std::min(kDownloadChunk, c->downloadLeft));
        if (data.isEmpty()) {
            c->download.reset();
            c->socket->abort();
            return;
        }
        c->socket->write(data);
        c->downloadLeft -= data.size();
    }
    if (c->download && c->downloadLeft == 0) {
        c->download.reset();
        c->socket->disconnectFromHost();   // once the rest has gone out
    }
}

void PosServer::dropRevoked()
{
    // abort() can drop the connection at once: pick them out first.
    QList<QPointer<QSslSocket>> revoked;
    QList<QPointer<QSslSocket>> unpaired;   // told so first: the screen then asks to be paired again
    for (auto &c : connections_) {
        const core::TerminalConfig *t = c->terminalId.isEmpty() ? nullptr
                                                                : shared_->settings.pairedTerminal(c->terminalId.toStdString());
        if (!c->terminalId.isEmpty() && !t) {
            qCInfo(lcServer).noquote() << "device unpaired; disconnecting"
                                       << (c->session ? c->session->terminalName() : c->terminalId);
            c->channel->send({{u"t"_s, u"unpaired"_s}});
            unpaired << c->socket;
        } else if (t && c->session && c->billboard != (t->screen == "billboard")) {
            // Made a billboard, or a billboard no longer (Manager -> Terminals): it connects again
            // and gets the session for what it is now (a billboard never keeps a full session).
            qCInfo(lcServer).noquote() << "screen changed to or from a billboard; reconnecting" << c->session->terminalName();
            revoked << c->socket;
        }
    }
    for (const QPointer<QSslSocket> &s : revoked) {
        if (s)
            s->abort();
    }
    for (const QPointer<QSslSocket> &s : unpaired) {
        if (s) {
            s->flush();
            s->disconnectFromHost();   // once "unpaired" has gone out
        }
    }
}

void PosServer::flush(Connection *c)
{
    if (!c->session)
        return;
    // The pieces that may have changed, made again and compared.
    const quint32 dirty = std::exchange(c->dirty, 0) | kAlways;
    app::PosService *s = c->session.get();
    const i18n::Scope language([s] { return s->language(); });
    QByteArray changed;
    for (const StatePiece &p : statePieces()) {
        if (!(p.bit & dirty))
            continue;
        if (c->billboard && !forBillboard(p.key))
            continue;   // a billboard: the slides, pictures and logo only (never read, never sent)
        if ((c->subscribes && onRequest(p.key) && !c->wanted.contains(p.key)) || notFor(c->subscribes, p.key))
            continue;   // not shown there, or not this way
        // Each piece's time, for the round's slow line (made, compared, written).
        struct PieceTime {
            app::SlowLog *slow;
            const QString &key;
            QElapsedTimer t;
            PieceTime(app::SlowLog *s, const QString &k) : slow(s), key(k) { if (slow) t.start(); }
            ~PieceTime() { if (slow) slow->addInside(key, t.nsecsElapsed()); }
        } pieceTime(app::SlowLog::current(), p.key);
        const QVariant value = p.property.read(s);
        const void *id = inRound_ ? identity(value) : nullptr;
        auto it = c->sent.find(p.key);
        if (it != c->sent.end()) {
            const void *was = id ? identity(*it) : nullptr;
            bool same;
            if (id && was == id) {
                same = true;   // the very same data
            } else if (id && was) {
                const auto pair = qMakePair(was, id);   // compared once for every screen that had it
                const auto known = roundSame_.constFind(pair);
                same = known != roundSame_.cend() ? *known : *roundSame_.insert(pair, *it == value);
            } else {
                same = *it == value;
            }
            if (same)
                continue;
        }
        QByteArray text;
        if (id) {
            auto cached = roundJson_.constFind(id);
            text = cached != roundJson_.cend() ? *cached : *roundJson_.insert(id, jsonText(value));
        } else {
            text = jsonText(value);
        }
        changed += (changed.isEmpty() ? QByteArray() : QByteArray(",")) + '"' + p.key.toLatin1() + "\":" + text;
        c->sent.insert(p.key, value);
    }
    if (!changed.isEmpty())
        c->channel->sendRaw("{\"t\":\"state\",\"set\":{" + changed + "}}");
    for (const QJsonObject &e : std::exchange(c->events, {}))
        c->channel->send(e);
    // Notices that came on their own (after the call that started them was answered); a call's own
    // go out after its reply (the call's handler sends them).
    if (c != calling_)
        for (const QString &n : std::exchange(c->notices, {}))
            c->channel->send({{u"t"_s, u"notice"_s}, {u"text"_s, n}});
}

void PosServer::scheduleFlushAll()
{
    if (!flushTimer_.isActive())
        flushTimer_.start();
}

void PosServer::drop(Connection *c)
{
    const auto it = std::ranges::find_if(connections_, [c](const auto &x) { return x.get() == c; });
    if (it == connections_.end())
        return;
    if (c->session)
        qCInfo(lcServer) << "terminal disconnected:" << c->session->terminalName();
    if (c->standby && c->synced) {
        qCWarning(lcServer) << "the standby server disconnected";
        QMetaObject::invokeMethod(this, &PosServer::standbyChanged, Qt::QueuedConnection);
    }
    if (c->paced && !c->terminalId.isEmpty())
        cutUpdates_.insert(c->terminalId);   // told to tap Update Now again when it's back
    c->socket->disconnect(this);
    c->socket->deleteLater();
    // Destroying the session releases the check it had open; tell the rest.
    const bool hadSession = c->session != nullptr;
    if (hadSession && !c->terminalId.isEmpty()) {   // Find a Tablet: gone; last seen now
        app::PosShared::ScreenLink &link = shared_->screenLinks[c->terminalId.toStdString()];
        link.links = std::max(0, link.links - 1);
        link.lastSeen = shared_->now();
        emit shared_->networkChanged();
    }
    connections_.erase(it);
    if (hadSession)
        emit shared_->checksChanged();
    emit terminalsChanged();
    scheduleFlushAll();
}

} // namespace vt::net
