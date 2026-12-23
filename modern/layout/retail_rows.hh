#pragma once
// The retail register's two rows of keys (LOG ON/OFF … ×, Lighter Refill … MISC FOOD) moved up under the top
// row, leaving room right over the keypad for the number typed (QtyBox.qml), as the Pay screen has it. Owner
// 2026-12-23: "Move buttons over keypad up and put box with numbers above."
#include "layout/page.hh"

namespace vt::layout {

// The rows as they were given (tops 260 and 364, right of the check, over a keypad at 468), whatever the store
// changed in them: up by 156, each key's size and place in its row kept. Not when something of the store's is in
// the empty space above. True: moved.
inline bool raiseRetailRows(Page &page)
{
    constexpr int kUp = 156;
    const QRect rows(664, 252, 1256, 204), space(664, 96, 1256, 156);
    const auto inRows = [&](const Zone &z) { return z.kind != u"decor" && rows.contains(z.rect); };
    int first = 0, second = 0;
    for (const Zone &z : page.zones) {
        if (z.kind == u"decor")
            continue;
        if (inRows(z)) {
            if (z.rect.top() == 260)
                ++first;
            else if (z.rect.top() == 364)
                ++second;
            else
                return false;   // the store has its own rows
        } else if (z.rect.intersects(space) || z.rect.intersects(rows)) {
            return false;
        }
    }
    if (first == 0 || second == 0)
        return false;
    for (Zone &z : page.zones)
        if (inRows(z))
            z.rect.translate(0, -kUp);
    return true;
}

} // namespace vt::layout
