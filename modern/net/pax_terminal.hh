#pragma once

// A PAX payment terminal beside a register, run from the store's computer
// over the store's network ("semi-integrated": the guest taps, dips or swipes
// and enters a PIN on the terminal; card numbers never reach ViewTouch).
//
// The register's side (app/pos_cards.cpp, pos_holds.cpp, pos_refunds.cpp)
// only asks for a sale, a hold and so on and gets one answer back; how the
// terminal is spoken to lives here. Two kinds of address:
//   "simulated"        practice: approves after a few seconds (amounts whose
//                      cents end in 05 are declined), Cancel works meanwhile;
//   "host" "host:port" a real terminal on the store's network (PAX A920 MAX
//                      running POSLink, through Global Payments / Heartland;
//                      port 10009 if none is given). Messages: net/poslink.hh.
//
// Requests: {type: "sale" | "auth" | "postauth" | "void" | "return",
//            amountCents (the total, tip included), tipCents, reference
//            (postauth/void/return: the original's), invoice (the check
//            number), description, askTip (the guest may add a tip on the
//            terminal), debit (PIN debit), allowDuplicate}.
// Answers (exactly one per request): {approved, canceled, message, reference,
//            brand, last4, amountCents (approved, with any tip added on the
//            terminal), tipCents (added on the terminal), partial + dueCents
//            (approved for less than asked), duplicate, entry, authCode,
//            unavailable (the terminal couldn't be reached or is busy with
//            another screen's card: nothing was charged),
//            unknown (the request went out but no answer came back: the card
//            may have been charged, look at the terminal before running it
//            again)}.

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <map>

class QTcpSocket;
class QTimer;

namespace vt::net {

class PaxTerminal {
public:
    using Done = std::function<void(const QVariantMap &answer)>;

    PaxTerminal();
    ~PaxTerminal();

    void send(const QString &address, const QVariantMap &request, Done done);
    // The guest or the cashier gave up: the terminal stops waiting for a card
    // (its answer then says canceled, unless the card was already approved).
    void cancel(const QString &address);
    // Practice and tests: how long the simulated terminal takes.
    void setSimulatedDelay(int ms) { simulatedDelay_ = ms; }
    // Tests: how long a real terminal may take (a card: the guest's time;
    // anything else: the bank's), and how long to wait to connect.
    void setTimeouts(int cardMs, int otherMs, int connectMs)
    {
        cardTimeout_ = cardMs;
        otherTimeout_ = otherMs;
        connectTimeout_ = connectMs;
    }

    // "host" or "host:port" -> the two; false for anything else.
    static bool parseAddress(const QString &address, QString *host, quint16 *port);

private:
    struct Pending {
        QVariantMap request;
        Done done;
        QTimer *timer = nullptr;
        QTcpSocket *socket = nullptr;
        QByteArray message;      // what we sent (sent again on NAK)
        QByteArray buffer;       // what has come back so far
        bool sent = false;       // the request reached the terminal
        int naks = 0;            // its NAKs to us, our NAKs to it
        int badAnswers = 0;
    };
    void simulate(const QString &address, const QVariantMap &request, Done done);
    void talk(const QString &address, const QVariantMap &request, Done done);
    void readFrom(const QString &address);
    void lost(const QString &address, const QString &why);
    void answer(const QString &address, QVariantMap result);

    QObject context_;                    // owns the timers and sockets
    std::map<QString, Pending> busy_;    // address -> the request it's working on
    int simulatedDelay_ = 4000;
    int simulatedSeq_ = 0;
    int cardTimeout_ = 180000;
    int otherTimeout_ = 60000;
    int connectTimeout_ = 5000;
    unsigned ecrSeq_ = 0;
};

} // namespace vt::net
