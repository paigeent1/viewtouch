#pragma once

// PAX POSLink messages: what goes over the store network to a PAX terminal
// running PAX's own payment app (semi-integrated: the terminal reads the card,
// ViewTouch only sends amounts and gets the answer). Plain C++ so it can be
// tested without a terminal; net/pax_terminal.cpp does the talking.
//
// Taken from Global Payments' own PAX code (php-sdk src/Terminals/PAX: the
// T00/T02 layouts, the 1.35 version, HREF for follow-ups) and PAX's published
// result codes. Still to confirm against Global Payments' certification
// scripts: the version string, the ECR reference format, and batch close
// (not built: the SDK's B00 sends a malformed date).
//
// A message:  STX  field FS field FS ...  ETX  LRC
//   LRC = every byte after STX up to and including ETX, XORed together.
//   Inside a field, sub-fields are split by US.
// The terminal answers ACK, then its own framed message; we answer ACK
// (or NAK if its LRC is wrong: it sends again, up to three times).

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vt::net::poslink {

inline constexpr char STX = 0x02, ETX = 0x03, EOT = 0x04, ACK = 0x06, NAK = 0x15, FS = 0x1c, US = 0x1f;
inline constexpr std::string_view kVersion = "1.35";
inline constexpr int kDefaultPort = 10009;

// LRC over the bytes after STX through ETX.
inline char lrc(std::string_view afterStx)
{
    unsigned char x = 0;
    for (const char c : afterStx)
        x ^= static_cast<unsigned char>(c);
    return static_cast<char>(x);
}

inline std::string frame(const std::vector<std::string> &fields)
{
    std::string body;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i)
            body += FS;
        body += fields[i];
    }
    body += ETX;
    std::string out(1, STX);
    out += body;
    out += lrc(body);
    return out;
}

inline std::vector<std::string> split(std::string_view s, char by)
{
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == by) {
            out.emplace_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

// Sub-fields joined by US, trailing empty ones dropped (as the terminal expects).
inline std::string group(const std::vector<std::string> &parts)
{
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i)
            out += US;
        out += parts[i];
    }
    while (!out.empty() && out.back() == US)
        out.pop_back();
    return out;
}

// Amounts are cents, digits only, at least three ("005" is 5 cents).
inline std::string cents(std::int64_t c)
{
    if (c < 0)
        c = 0;
    std::string s = std::to_string(c);
    while (s.size() < 3)
        s.insert(s.begin(), '0');
    return s;
}

inline std::int64_t toCents(std::string_view s)
{
    std::int64_t v = 0;
    bool any = false;
    for (const char c : s) {
        if (c >= '0' && c <= '9') {
            v = v * 10 + (c - '0');
            any = true;
        }
    }
    return any ? v : 0;
}

// What came off the wire, from the front of what we've read so far.
enum class Got { Need, Message, BadLrc, Ack, Nak, Eot, Junk };
struct Taken {
    Got what = Got::Need;
    std::string body;        // Message: between STX and ETX
    std::size_t used = 0;    // bytes to drop from the front
};

inline Taken take(std::string_view buf)
{
    if (buf.empty())
        return {};
    switch (buf.front()) {
    case ACK: return {Got::Ack, {}, 1};
    case NAK: return {Got::Nak, {}, 1};
    case EOT: return {Got::Eot, {}, 1};
    case STX: break;
    default: {
        // Skip to the next control byte we know.
        std::size_t i = 1;
        while (i < buf.size() && buf[i] != STX && buf[i] != ACK && buf[i] != NAK && buf[i] != EOT)
            ++i;
        return {Got::Junk, {}, i};
    }
    }
    const std::size_t etx = buf.find(ETX, 1);
    if (etx == std::string_view::npos || etx + 1 >= buf.size())
        return {};   // the rest is still coming
    const std::string_view inner = buf.substr(1, etx);   // through ETX
    const bool ok = lrc(inner) == buf[etx + 1];
    return {ok ? Got::Message : Got::BadLrc, std::string(buf.substr(1, etx - 1)), etx + 2};
}

struct Request {
    std::string type;               // sale auth postauth void return
    std::int64_t amountCents = 0;   // the total, any tip included
    std::int64_t tipCents = 0;      // of that, the tip already chosen
    bool askTip = false;            // let the guest add a tip on the terminal
    bool debit = false;             // PIN debit (T02) in place of credit (T00)
    bool allowDuplicate = false;    // the cashier said yes, run it again
    std::string reference;          // postauth/void/return: the original's HREF
    std::string invoice;            // the check number
    std::string ecrRef;             // ours, new for every request
};

inline std::optional<std::string> txnType(std::string_view type)
{
    if (type == "sale") return "01";
    if (type == "return") return "02";
    if (type == "auth") return "03";
    if (type == "postauth") return "04";
    if (type == "void") return "16";
    return std::nullopt;
}

// The whole framed message, or nothing for a type the terminal doesn't do.
inline std::optional<std::string> build(const Request &r)
{
    const auto type = txnType(r.type);
    if (!type)
        return std::nullopt;
    const bool card = r.type == "sale" || r.type == "auth";
    const bool followUp = !r.reference.empty() && (r.type == "postauth" || r.type == "void" || r.type == "return");
    if ((r.type == "postauth" || r.type == "void") && r.reference.empty())
        return std::nullopt;
    // The terminal's amount leaves the tip out: it adds the tip itself.
    const std::int64_t tip = card ? std::max<std::int64_t>(0, r.tipCents) : 0;
    // A void names the original and sends no amount.
    const std::string amount = r.type == "void" ? std::string()
                                                : group({cents(r.amountCents - tip), tip ? cents(tip) : std::string()});
    const std::string account = group({"", "", "", "", "", r.allowDuplicate ? "1" : ""});
    const std::string trace = group({r.ecrRef, r.invoice});
    std::vector<std::string> ext;
    if (followUp)
        ext.push_back("HREF=" + r.reference);
    if (card && r.askTip && tip == 0)
        ext.emplace_back("TIPREQ=1");
    const std::string extData = group(ext);
    if (r.debit && r.type != "postauth")   // debit has no holds to finish
        return frame({"T02", std::string(kVersion), *type, amount, account, trace, "", extData});
    // credit: amount, account, trace, AVS, cashier, commercial, ecom, ext data
    return frame({"T00", std::string(kVersion), *type, amount, account, trace, "", "", "", "", extData});
}

// Stop whatever the terminal is waiting on (the guest's card, a PIN).
inline std::string cancelMessage()
{
    return frame({"A14", std::string(kVersion), ""});
}

struct Answer {
    bool approved = false;
    bool partial = false;           // approved for less: the rest is still due
    bool canceled = false;          // the guest or cashier stopped it
    bool duplicate = false;         // the terminal or the bank thinks it already ran
    std::string resultCode;         // the terminal's (000000 OK, 000100 declined...)
    std::string message;
    std::string hostCode;           // the bank's (00 approved, 10 partial)
    std::string authCode;
    std::string reference;          // HREF: what a void/return/postauth names
    std::string brand;              // visa mastercard amex discover...
    std::string last4;
    std::string entry;              // chip tap swipe manual fallback
    std::int64_t amountCents = 0;   // approved, any tip included
    std::int64_t dueCents = 0;      // partial: still to pay
    std::int64_t tipCents = 0;      // the tip on the terminal's answer
};

inline std::string cardBrand(std::string_view code)
{
    if (code == "01") return "visa";
    if (code == "02") return "mastercard";
    if (code == "03") return "amex";
    if (code == "04") return "discover";
    if (code == "05") return "diners";
    if (code == "07") return "jcb";
    return code.empty() ? std::string() : std::string("card");
}

inline std::string entryMode(std::string_view code)
{
    if (code == "0") return "manual";
    if (code == "1") return "swipe";
    if (code == "2") return "tap";
    if (code == "4") return "chip";
    if (code == "5") return "fallback";
    return {};
}

inline std::string at(const std::vector<std::string> &v, std::size_t i)
{
    return i < v.size() ? v[i] : std::string();
}

// The terminal's answer (between STX and ETX).
// status FS command FS version FS resultCode FS resultText FS host FS
// txnType FS amount FS account FS trace FS ... FS extData
inline Answer parse(std::string_view body)
{
    Answer a;
    const auto f = split(body, FS);
    const std::string command = at(f, 1);
    a.resultCode = at(f, 3);
    a.message = at(f, 4);
    const auto host = split(at(f, 5), US);
    a.hostCode = at(host, 0);
    if (!at(host, 1).empty())
        a.message = at(host, 1);
    a.authCode = at(host, 2);
    const auto amounts = split(at(f, 7), US);
    a.amountCents = toCents(at(amounts, 0));
    a.dueCents = toCents(at(amounts, 1));
    a.tipCents = toCents(at(amounts, 2));
    const auto account = split(at(f, 8), US);
    std::string number = at(account, 0);
    std::string digits;
    for (const char c : number)
        if (c >= '0' && c <= '9')
            digits += c;
    a.last4 = digits.size() >= 4 ? digits.substr(digits.size() - 4) : digits;
    a.entry = entryMode(at(account, 1));
    a.brand = cardBrand(at(account, 6));
    // Ext data: the last field (credit answers carry AVS, commercial and
    // ecom groups before it; debit answers don't).
    const std::size_t extAt = command == "T03" ? 10 : 13;
    for (const auto &kv : split(at(f, extAt), US)) {
        const auto eq = kv.find('=');
        if (eq == std::string::npos)
            continue;
        if (kv.substr(0, eq) == "HREF")
            a.reference = kv.substr(eq + 1);
    }
    if (a.reference.empty())
        a.reference = at(host, 3);

    if (a.resultCode == "000000" || a.resultCode == "000002") {
        a.approved = true;
        a.partial = a.resultCode == "000002" || a.hostCode == "10" || a.dueCents > 0;
    } else if (a.resultCode == "100002") {
        a.canceled = true;
    } else if (a.resultCode == "100011" || a.resultCode == "103000") {
        a.duplicate = true;
    }
    if (a.message.empty())
        a.message = a.resultCode.empty() ? std::string("no answer") : "code " + a.resultCode;
    return a;
}

} // namespace vt::net::poslink
