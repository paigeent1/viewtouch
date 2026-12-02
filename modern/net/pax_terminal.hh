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
//   "host:port"        a real terminal on the store's network. Not spoken to
//                      yet: the message format depends on which payment app
//                      Global Payments loads on it (PAX POSLink or UPA).
//
// Requests: {type: "sale" | "auth" | "postauth" | "void" | "return",
//            amountCents, tipCents, reference (postauth/void/return: the
//            original's), invoice (the check number), description}.
// Answers (exactly one per request): {approved, canceled, message, reference,
//            brand, last4, amountCents (approved, with any tip added on the
//            terminal), tipCents (added on the terminal)}.

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <map>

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

private:
    struct Pending {
        QVariantMap request;
        Done done;
        QTimer *timer = nullptr;
    };
    void simulate(const QString &address, const QVariantMap &request, Done done);
    void answer(const QString &address, QVariantMap result);

    QObject context_;                    // owns the timers
    std::map<QString, Pending> busy_;    // address -> the request it's working on
    int simulatedDelay_ = 4000;
    int simulatedSeq_ = 0;
};

} // namespace vt::net
