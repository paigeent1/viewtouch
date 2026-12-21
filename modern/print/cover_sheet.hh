#pragma once

#include "core/cover_sheet.hh"

#include <QIODevice>

class QPainter;

namespace vt::print {

// The cover sheet drawn on a landscape Letter page at 200 dpi (2200 x 1700), inside the envelope window:
// 1.5 in left and right, 1/4 in top, 3/4 in bottom (owner 2026-12-21). `guide`: the window's outline, dashed
// (the test print only). Long lists get smaller type until they fit.
void drawCoverSheet(QPainter &p, const core::CoverSheet &c, bool guide = false);
// The cover sheet by itself as a one-page PDF (printed at End of Day). False: it couldn't be written.
bool writeCoverPdf(QIODevice *out, const core::CoverSheet &c);

inline constexpr int kCoverDpi = 200;

} // namespace vt::print
