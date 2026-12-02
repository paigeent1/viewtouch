#include "net/pax_terminal.hh"

#include <QTimer>

using namespace Qt::StringLiterals;

namespace vt::net {

PaxTerminal::PaxTerminal() = default;

PaxTerminal::~PaxTerminal() = default;   // context_ takes its timers with it

void PaxTerminal::send(const QString &address, const QVariantMap &request, Done done)
{
    if (busy_.contains(address)) {
        done({{u"approved"_s, false}, {u"message"_s, QObject::tr("The card terminal is busy with another card.")}});
        return;
    }
    if (address == u"simulated")
        return simulate(address, request, std::move(done));
    // A real terminal: waiting on Global Payments (POSLink or UPA decides the messages).
    done({{u"approved"_s, false},
          {u"message"_s, QObject::tr("ViewTouch can't talk to a real PAX terminal yet (%1). "
                                     "Use the simulated one for practice.").arg(address)}});
}

void PaxTerminal::cancel(const QString &address)
{
    const auto it = busy_.find(address);
    if (it == busy_.end())
        return;
    // Simulated: canceled before the "card" was read.
    answer(address, {{u"approved"_s, false}, {u"canceled"_s, true}, {u"message"_s, QObject::tr("Canceled on the terminal.")}});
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
    if (pending.done)
        pending.done(result);
}

} // namespace vt::net
