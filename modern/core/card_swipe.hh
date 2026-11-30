#pragma once

#include <cctype>
#include <string>

namespace vt::core {

// A magnetic stripe card swiped on a USB reader that types like a keyboard (owner 2026-11-30: gift cards):
// track 1 "%B<number>^NAME^...?" and / or track 2 ";<number>=...?" (a gift card often only ";<number>?").
// Returns the card number (digits), or "" when the text isn't a swipe. A reader that sends both tracks
// types two lines: both give the same number.
inline std::string cardFromSwipe(const std::string &raw)
{
    std::string s = raw;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.pop_back();
    std::size_t at = 0;
    while (at < s.size() && std::isspace(static_cast<unsigned char>(s[at])))
        ++at;
    s = s.substr(at);
    if (s.size() < 3)
        return {};
    std::size_t from = 0;
    char end1 = 0, end2 = 0;
    if (s[0] == '%') {   // track 1: %B (or %) then the number up to ^
        from = (s.size() > 1 && std::isalpha(static_cast<unsigned char>(s[1]))) ? 2 : 1;
        end1 = '^';
        end2 = '?';
    } else if (s[0] == ';') {   // track 2: ; then the number up to = or ?
        from = 1;
        end1 = '=';
        end2 = '?';
    } else {
        return {};
    }
    std::string number;
    for (std::size_t i = from; i < s.size(); ++i) {
        const char c = s[i];
        if (c == end1 || c == end2)
            break;
        if (c == ' ')
            continue;
        if (!std::isdigit(static_cast<unsigned char>(c)))
            return {};
        number += c;
    }
    return number.size() >= 4 && number.size() <= 24 ? number : std::string();
}

} // namespace vt::core
