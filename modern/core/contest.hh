#pragma once

// An entry in a contest on the guest screen (PosSettings::Contest; app/pos_contest.cpp). Plain C++: no Qt.

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace vt::core {

struct ContestEntry {
    std::int64_t id = 0;
    std::string contestId;
    std::int64_t at = 0;
    std::int64_t checkId = 0;   // the sale it came with; 0: entered without buying
    std::string customerId;
    std::string name;
    std::string phone;
    std::string email;
    std::string guess;          // as typed ("412", "12.5"); empty: a drawing
    bool offers = false;        // said yes to offers
    std::string by;             // the cashier signed in then ("" none)
    // A drawing with tickets: the numbers on the ones printed for this sale (or the free one). Cancelled: the
    // sale was reopened (until it closes again) or refunded; its numbers can't win.
    std::vector<std::string> numbers;
    bool cancelled = false;
    bool operator==(const ContestEntry &) const = default;
};

// A ticket (or, `sign`, the winning number for the counter) as printed: print/tickets.cpp lays it out.
struct DrawingTicket {
    std::string drawing;        // the drawing's name
    std::string prize;
    std::string name;           // the guest's first name
    std::vector<std::string> numbers;
    std::int64_t checkId = 0;   // 0: a free one
    std::string drawDay;        // "Jan 31, 2027"; empty: not said
    std::string claimDay;
    std::string rules;
    std::string code;           // its barcode ("DT482913"): scanned at the register, it says whether it won
    bool sign = false;
};

// "412" or "12.5"; nullopt: not a number of 0 or more.
inline std::optional<double> contestNumber(const std::string &text)
{
    if (text.empty() || text.size() > 12 || text.find_first_not_of("0123456789.") != std::string::npos)
        return std::nullopt;
    char *end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end == nullptr || *end != '\0' || end == text.c_str() || !std::isfinite(v))
        return std::nullopt;
    return v;
}

// The closest guess to `answer` (with `noOver`, not above it); the earliest wins a tie. Its place in `entries`; -1: none.
inline int contestClosest(const std::vector<ContestEntry> &entries, double answer, bool noOver)
{
    int best = -1;
    double off = 0;
    for (int i = 0; i < int(entries.size()); ++i) {
        const auto g = contestNumber(entries[i].guess);
        if (!g || (noOver && *g > answer))
            continue;
        const double d = std::fabs(*g - answer);
        if (best < 0 || d < off || (d == off && (entries[i].at < entries[best].at
                                                 || (entries[i].at == entries[best].at && entries[i].id < entries[best].id)))) {
            best = i;
            off = d;
        }
    }
    return best;
}

} // namespace vt::core
