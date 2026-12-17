#include "net/pax_terminal.hh"

#include "net/poslink.hh"

#include <QDateTime>
#include <QTcpSocket>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace vt::net {

namespace {

QByteArray bytes(const std::string &s) { return QByteArray(s.data(), qsizetype(s.size())); }

} // namespace

PaxTerminal::PaxTerminal() = default;

PaxTerminal::~PaxTerminal()
{
    // context_ takes its timers and sockets with it; nobody is answered.
    for (auto &[address, pending] : busy_)
        if (pending.socket)
            pending.socket->disconnect(&context_);
}

bool PaxTerminal::parseAddress(const QString &address, QString *host, quint16 *port)
{
    const QString a = address.trimmed();
    if (a.isEmpty() || a == u"simulated")
        return false;
    const qsizetype colon = a.lastIndexOf(u':');
    QString h = a;
    int p = poslink::kDefaultPort;
    if (colon > 0) {
        bool ok = false;
        p = a.mid(colon + 1).toInt(&ok);
        if (!ok || p <= 0 || p > 65535)
            return false;
        h = a.left(colon);
    }
    if (h.isEmpty() || h.contains(u' '))
        return false;
    *host = h;
    *port = quint16(p);
    return true;
}

void PaxTerminal::send(const QString &address, const QVariantMap &request, Done done)
{
    if (busy_.contains(address)) {
        done({{u"approved"_s, false}, {u"unavailable"_s, true},
              {u"message"_s, QObject::tr("The card terminal is busy with another card.")}});
        return;
    }
    if (address == u"simulated")
        return simulate(address, request, std::move(done));
    talk(address, request, std::move(done));
}

void PaxTerminal::cancel(const QString &address)
{
    const auto it = busy_.find(address);
    if (it == busy_.end())
        return;
    if (address == u"simulated") {
        // Simulated: canceled before the "card" was read.
        answer(address, {{u"approved"_s, false}, {u"canceled"_s, true}, {u"message"_s, QObject::tr("Canceled on the terminal.")}});
        return;
    }
    if (!it->second.sent) {
        // Nothing reached the terminal yet: nothing to stop there.
        answer(address, {{u"approved"_s, false}, {u"canceled"_s, true}, {u"message"_s, QObject::tr("Canceled.")}});
        return;
    }
    // The terminal is waiting on the card: tell it to stop, on the same
    // connection (as Global Payments' own PAX code does). The request's own
    // answer then says aborted, or approved if the card was already read.
    it->second.socket->write(bytes(poslink::cancelMessage()));
}

void PaxTerminal::talk(const QString &address, const QVariantMap &request, Done done)
{
    QString host;
    quint16 port = 0;
    if (!parseAddress(address, &host, &port)) {
        done({{u"approved"_s, false}, {u"unavailable"_s, true},
              {u"message"_s, QObject::tr("\"%1\" isn't a card terminal address: give it as 192.168.1.50 or 192.168.1.50:10009.").arg(address)}});
        return;
    }
    poslink::Request r;
    r.type = request.value(u"type"_s).toString().toStdString();
    r.amountCents = request.value(u"amountCents"_s).toLongLong();
    r.tipCents = request.value(u"tipCents"_s).toLongLong();
    r.askTip = request.value(u"askTip"_s).toBool();
    r.debit = request.value(u"debit"_s).toBool();
    r.allowDuplicate = request.value(u"allowDuplicate"_s).toBool();
    r.reference = request.value(u"reference"_s).toString().toStdString();
    r.invoice = request.value(u"invoice"_s).toString().toStdString();
    // Ours for this request, new every time: the time of day plus a count.
    r.ecrRef = QString::number(QDateTime::currentMSecsSinceEpoch() / 1000 % 100000 * 100 + (++ecrSeq_ % 100)).toStdString();
    const auto message = poslink::build(r);
    if (!message) {
        done({{u"approved"_s, false},
              {u"message"_s, r.reference.empty() && (r.type == "void" || r.type == "postauth")
                                 ? QObject::tr("The card terminal needs the original card payment's reference for that.")
                                 : QObject::tr("The card terminal doesn't do \"%1\".").arg(QString::fromStdString(r.type))}});
        return;
    }

    const bool needsCard = r.type == "sale" || r.type == "auth";
    auto *socket = new QTcpSocket(&context_);
    auto *timer = new QTimer(&context_);
    timer->setSingleShot(true);
    Pending &p = busy_[address];
    p = Pending{request, std::move(done), timer, socket, bytes(*message)};

    QObject::connect(timer, &QTimer::timeout, &context_, [this, address] {
        const auto it = busy_.find(address);
        if (it == busy_.end())
            return;
        lost(address, it->second.sent ? QObject::tr("The card terminal didn't answer in time.")
                                       : QObject::tr("Can't reach the card terminal at %1.").arg(address));
    });
    QObject::connect(socket, &QTcpSocket::connected, &context_, [this, address, needsCard] {
        const auto it = busy_.find(address);
        if (it == busy_.end())
            return;
        it->second.socket->write(it->second.message);
        it->second.sent = true;
        it->second.timer->start(needsCard ? cardTimeout_ : otherTimeout_);
    });
    QObject::connect(socket, &QTcpSocket::readyRead, &context_, [this, address] { readFrom(address); });
    QObject::connect(socket, &QTcpSocket::errorOccurred, &context_, [this, address](QAbstractSocket::SocketError) {
        // Anything it said before hanging up counts.
        readFrom(address);
        const auto it = busy_.find(address);
        if (it == busy_.end())
            return;
        lost(address, it->second.sent ? QObject::tr("Lost the connection to the card terminal.")
                                      : QObject::tr("Can't reach the card terminal at %1: %2").arg(address, it->second.socket->errorString()));
    });
    timer->start(connectTimeout_);
    socket->connectToHost(host, port);
}

void PaxTerminal::readFrom(const QString &address)
{
    auto it = busy_.find(address);
    if (it == busy_.end())
        return;
    Pending &p = it->second;
    p.buffer += p.socket->readAll();
    for (;;) {
        const auto t = poslink::take(std::string_view(p.buffer.constData(), std::size_t(p.buffer.size())));
        if (t.what == poslink::Got::Need)
            return;
        p.buffer.remove(0, qsizetype(t.used));
        switch (t.what) {
        case poslink::Got::Ack:
        case poslink::Got::Junk:
        case poslink::Got::Need:
            break;
        case poslink::Got::Nak:
            // The terminal didn't read our message right: send it again.
            if (++p.naks >= 3) {
                p.socket->write(QByteArray(1, poslink::EOT));
                return answer(address, {{u"approved"_s, false},
                                        {u"message"_s, QObject::tr("The card terminal couldn't read the request.")}});
            }
            p.socket->write(p.message);
            break;
        case poslink::Got::Eot:
            return lost(address, QObject::tr("The card terminal ended the conversation."));
        case poslink::Got::BadLrc:
            // Garbled on the way: ask for it again.
            if (++p.badAnswers >= 3) {
                p.socket->write(QByteArray(1, poslink::EOT));
                return lost(address, QObject::tr("The card terminal's answer came garbled."));
            }
            p.socket->write(QByteArray(1, poslink::NAK));
            break;
        case poslink::Got::Message: {
            p.socket->write(QByteArray(1, poslink::ACK));
            p.socket->flush();
            const poslink::Answer a = poslink::parse(t.body);
            QVariantMap out{{u"approved"_s, a.approved},
                            {u"canceled"_s, a.canceled},
                            {u"message"_s, QString::fromStdString(a.message)},
                            {u"resultCode"_s, QString::fromStdString(a.resultCode)}};
            if (a.duplicate)
                out.insert(u"duplicate"_s, true);
            if (a.approved) {
                const QVariantMap &req = p.request;
                const QString type = req.value(u"type"_s).toString();
                const bool card = type == u"sale" || type == u"auth";
                out.insert(u"reference"_s, a.reference.empty() ? req.value(u"reference"_s).toString()
                                                               : QString::fromStdString(a.reference));
                out.insert(u"brand"_s, QString::fromStdString(a.brand));
                out.insert(u"last4"_s, QString::fromStdString(a.last4));
                out.insert(u"entry"_s, QString::fromStdString(a.entry));
                out.insert(u"authCode"_s, QString::fromStdString(a.authCode));
                out.insert(u"amountCents"_s, qint64(a.amountCents > 0 ? a.amountCents : req.value(u"amountCents"_s).toLongLong()));
                // Only a tip the guest added on the terminal: the one we sent is ours already.
                const qint64 added = card ? qMax<qint64>(0, a.tipCents - req.value(u"tipCents"_s).toLongLong()) : 0;
                out.insert(u"tipCents"_s, added);
                if (a.partial) {
                    out.insert(u"partial"_s, true);
                    out.insert(u"dueCents"_s, qint64(a.dueCents));
                }
            }
            return answer(address, out);
        }
        }
    }
}

void PaxTerminal::lost(const QString &address, const QString &why)
{
    const auto it = busy_.find(address);
    if (it == busy_.end())
        return;
    const QString type = it->second.request.value(u"type"_s).toString();
    if (!it->second.sent) {
        // Never reached it: nothing was charged; the cashier finishes elsewhere.
        answer(address, {{u"approved"_s, false}, {u"unavailable"_s, true}, {u"message"_s, why}});
        return;
    }
    if (type == u"void" || type == u"return") {
        // Nothing is charged by these: say so plainly.
        answer(address, {{u"approved"_s, false}, {u"message"_s, why}});
        return;
    }
    // The request reached the terminal and no answer came: the card may
    // have been charged. Don't let the register say "declined".
    answer(address, {{u"approved"_s, false}, {u"unknown"_s, true},
                     {u"message"_s, QObject::tr("%1 Look at the terminal's screen before running the card again: "
                                                "it may have gone through.").arg(why)}});
}

void PaxTerminal::simulate(const QString &address, const QVariantMap &request, Done done)
{
    const QString type = request.value(u"type"_s).toString();
    const qint64 cents = request.value(u"amountCents"_s).toLongLong();
    // Voids, returns and post-auths need no card: answered right away.
    const bool needsCard = type == u"sale" || type == u"auth";
    auto *timer = new QTimer(&context_);
    timer->setSingleShot(true);
    busy_[address] = Pending{request, std::move(done), timer};
    QObject::connect(timer, &QTimer::timeout, &context_, [this, address, type, cents] {
        const auto it = busy_.find(address);
        if (it == busy_.end())
            return;
        const QVariantMap req = it->second.request;
        if (type == u"sale" || type == u"auth" || type == u"postauth") {
            if (cents <= 0 || cents % 100 == 5)
                return answer(address, {{u"approved"_s, false}, {u"message"_s, QObject::tr("Declined (practice: cents ending in 05)")}});
        }
        if (type != u"sale" && type != u"auth" && type != u"postauth" && type != u"void" && type != u"return")
            return answer(address, {{u"approved"_s, false}, {u"message"_s, QObject::tr("The terminal doesn't know \"%1\".").arg(type)}});
        // A sale or a hold gets a new reference; the others answer for the original.
        const QString reference = type == u"sale" || type == u"auth"
                                      ? u"paxsim-%1"_s.arg(++simulatedSeq_)
                                      : req.value(u"reference"_s).toString();
        answer(address, {{u"approved"_s, true}, {u"message"_s, QObject::tr("Approved (practice)")},
                         {u"reference"_s, reference}, {u"brand"_s, u"visa"_s}, {u"last4"_s, u"1234"_s},
                         {u"amountCents"_s, cents}, {u"tipCents"_s, qint64(0)}});
    });
    timer->start(needsCard ? simulatedDelay_ : 300);
}

void PaxTerminal::answer(const QString &address, QVariantMap result)
{
    const auto it = busy_.find(address);
    if (it == busy_.end())
        return;
    Pending pending = std::move(it->second);
    busy_.erase(it);
    if (pending.timer) {
        pending.timer->stop();
        pending.timer->deleteLater();
    }
    if (pending.socket) {
        pending.socket->disconnect(&context_);
        pending.socket->disconnectFromHost();
        pending.socket->deleteLater();
    }
    if (pending.done)
        pending.done(result);
}

} // namespace vt::net
