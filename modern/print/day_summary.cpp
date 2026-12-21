#include "print/day_summary.hh"

#include "print/cover_sheet.hh"

#include <QDateTime>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPageSize>
#include <QPainter>
#include <QPageLayout>
#include <QPdfWriter>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace vt::print {

namespace {

bool hasContent(const core::Report &r)
{
    return std::ranges::any_of(r.rows, [](const core::ReportRow &row) { return row.kind != core::ReportRow::Kind::Note; });
}

QString q(const std::string &s) { return QString::fromStdString(s); }

} // namespace

bool writeDaySummaryPdf(QIODevice *out, const QString &heading, const std::vector<core::Report> &reports,
                        const std::vector<QImage> &ticketPictures, const core::CoverSheet *coverSheet)
{
    QPdfWriter pdf(out);
    pdf.setPageSize(QPageSize(QPageSize::Letter));
    const QPageLayout portrait = pdf.pageLayout();
    if (coverSheet)   // page 1: the cover sheet, landscape (owner 2026-12-21)
        pdf.setPageLayout(QPageLayout(QPageSize(QPageSize::Letter), QPageLayout::Landscape, QMarginsF()));
    pdf.setResolution(150);
    pdf.setTitle(heading);
    pdf.setCreator(u"ViewTouch"_s);
    QPainter p;
    if (!p.begin(&pdf))
        return false;
    if (coverSheet) {
        p.save();
        p.scale(150.0 / kCoverDpi, 150.0 / kCoverDpi);
        drawCoverSheet(p, *coverSheet);
        p.restore();
        pdf.setPageLayout(portrait);
        pdf.newPage();
    }
    const int margin = 90;   // top and bottom: 0.6 in at 150 dpi
    const int side = 45;     // left and right: 0.3 in (owner 2026-12-18: narrower, more room for columns)
    const int width = pdf.width() - 2 * side;
    const int bottom = pdf.height() - margin;
    QFont body(u"DejaVu Sans"_s, 9);
    QFont bold = body;
    bold.setBold(true);
    QFont title = bold;
    title.setPointSize(13);
    QFont cover = bold;
    cover.setPointSize(17);
    const int lineH = QFontMetrics(body, &pdf).height() + 5;
    int y = margin;
    int page = 1;
    const auto footer = [&] {
        p.setFont(body);
        p.drawText(QRect(side, bottom, width, lineH), Qt::AlignRight | Qt::AlignVCenter,
                   heading + u" · page %1"_s.arg(page));
    };
    const auto newPage = [&] {
        footer();
        pdf.newPage();
        ++page;
        y = margin;
    };
    const auto room = [&](int h) {
        if (y + h > bottom)
            newPage();
    };

    // The store's name and the date on one line: smaller when it would run off the page (2026-12-15).
    while (cover.pointSize() > 10 && QFontMetrics(cover, &pdf).horizontalAdvance(heading) > width)
        cover.setPointSize(cover.pointSize() - 1);
    p.setFont(cover);
    p.drawText(QRect(side, y, width, lineH * 2), Qt::AlignLeft | Qt::AlignVCenter, heading);
    y += lineH * 2;
    p.setFont(body);
    p.drawText(QRect(side, y, width, lineH), Qt::AlignLeft | Qt::AlignVCenter,
               u"Made %1"_s.arg(QDateTime::currentDateTime().toString(u"yyyy-MM-dd h:mm AP"_s)));
    y += lineH * 2;

    // One report, its title over it, in a band of the page (x0, bandW). Two-column reports (a label and an
    // amount) split side by side at a section heading when they're alone on the full width.
    const QFontMetrics fmBody(body, &pdf), fmBold(bold, &pdf);
    const auto strongRow = [](const core::ReportRow &row) {
        return row.kind == core::ReportRow::Kind::Section || row.kind == core::ReportRow::Kind::Total;
    };
    const auto drawReport = [&](const core::Report &r, int x0, int bandW, bool paging) {
        const bool full = bandW >= width;
        std::size_t cols = r.columns.size();
        for (const core::ReportRow &row : r.rows)
            cols = std::max(cols, row.cells.size());
        const int numberCols = std::max(0, int(cols) - 1);

        // Each number column as wide as its widest amount (2026-12-18: "$3696…" and the Gross Profit table
        // were cut off when every column got the same share). A row's cells sit in the last columns (a
        // two-cell row's amount lines up under the last one). Headings wrap to two lines when narrower.
        std::vector<int> dataNeed(cols, 0), headNeed(cols, 0);
        int labelNeed = 0;
        for (const core::ReportRow &row : r.rows) {
            if (row.kind == core::ReportRow::Kind::Note || row.cells.empty())
                continue;
            const QFontMetrics &fm = strongRow(row) ? fmBold : fmBody;
            labelNeed = std::max(labelNeed, fm.horizontalAdvance(q(row.cells.front())) + 10);
            for (std::size_t j = 1; j < row.cells.size(); ++j) {
                const std::size_t c = cols - row.cells.size() + j;
                dataNeed[c] = std::max(dataNeed[c], fm.horizontalAdvance(q(row.cells[j])) + 14);
            }
        }
        // A heading's longest word: the narrowest its column can be (2026-12-18: "Discount" ran into "Retail").
        std::vector<int> headWord(cols, 0);
        for (std::size_t j = 1; j < r.columns.size(); ++j) {
            const std::size_t c = cols - r.columns.size() + j;
            headNeed[c] = fmBold.horizontalAdvance(q(r.columns[j])) + 14;
            for (const QString &word : q(r.columns[j]).split(u' ', Qt::SkipEmptyParts))
                headWord[c] = std::max(headWord[c], fmBold.horizontalAdvance(word) + 14);
        }
        const auto widthsFor = [&](int rw) {
            std::vector<int> w(cols, 0);
            if (numberCols == 0)
                return w;
            // As before when there's room: an even share, so a wide page doesn't crowd the amounts.
            const int share = rw >= width ? std::min(rw / 5, rw / (numberCols + 2)) : rw / (numberCols + 3);
            int sum = 0;
            for (std::size_t c = 1; c < cols; ++c)
                sum += (w[c] = std::max({dataNeed[c], headNeed[c], share}));
            if (labelNeed + sum > rw) {   // headings wrap: amounts only
                sum = 0;
                for (std::size_t c = 1; c < cols; ++c)
                    sum += (w[c] = std::max({dataNeed[c], headWord[c], std::min(headNeed[c], share)}));
            }
            if (labelNeed + sum > rw) {
                sum = 0;
                for (std::size_t c = 1; c < cols; ++c)
                    sum += (w[c] = std::max(dataNeed[c], headWord[c]));
            }
            const int most = rw - std::min(labelNeed, rw / 4);   // labels keep at least a quarter
            if (sum > most && sum > 0)   // still too wide: everyone gives up the same share ("…")
                for (std::size_t c = 1; c < cols; ++c)
                    w[c] = int(double(w[c]) * most / sum);
            return w;
        };
        const auto drawRowIn = [&](const std::vector<std::string> &cells, const QFont &font, int rx, int rw,
                                   bool header = false) {
            p.setFont(font);
            const QFontMetrics fm(font, &pdf);
            const std::vector<int> w = widthsFor(rw);
            int rest = 0;
            for (std::size_t j = 1; j < cells.size(); ++j)
                rest += w[cols - cells.size() + j];
            // A heading too wide for its column wraps: the row is as tall as its tallest heading.
            bool twoLines = false;
            int h = lineH;
            if (header)
                for (std::size_t j = 1; j < cells.size(); ++j) {
                    const int cw = w[cols - cells.size() + j] - 8;
                    if (fm.horizontalAdvance(q(cells[j])) > cw) {
                        twoLines = true;
                        h = std::max(h, fm.boundingRect(QRect(0, 0, cw, 10000), Qt::AlignRight | Qt::TextWordWrap,
                                                        q(cells[j])).height() + 4);
                    }
                }
            int x = rx;
            for (std::size_t j = 0; j < cells.size(); ++j) {
                const int cw = j == 0 ? rw - rest : w[cols - cells.size() + j];
                const QRect box(x, y, cw, h);
                if (j == 0)
                    p.drawText(box, Qt::AlignLeft | (twoLines ? Qt::AlignBottom : Qt::AlignVCenter),
                               fm.elidedText(q(cells[j]), Qt::ElideRight, cw - 10));
                else if (twoLines)
                    p.drawText(box.adjusted(4, 0, -4, 0), Qt::AlignRight | Qt::AlignBottom | Qt::TextWordWrap, q(cells[j]));
                // (a two-line heading's box is cw - 8 wide, as measured above)
                else
                    p.drawText(box.adjusted(0, 0, -4, 0), Qt::AlignRight | Qt::AlignVCenter,
                               fm.elidedText(q(cells[j]), Qt::ElideRight, cw - 8));
                x += cw;
            }
            y += h;
        };
        const auto headingH = [&](int rw) {
            if (r.columns.empty())
                return 0;
            const std::vector<int> w = widthsFor(rw);
            int h = lineH;
            for (std::size_t j = 1; j < r.columns.size(); ++j) {
                const int cw = w[cols - r.columns.size() + j] - 8;
                if (fmBold.horizontalAdvance(q(r.columns[j])) > cw)
                    h = std::max(h, fmBold.boundingRect(QRect(0, 0, cw, 10000), Qt::AlignRight | Qt::TextWordWrap,
                                                        q(r.columns[j])).height() + 4);
            }
            return h + 4;
        };
        // A note (one line of text under a report) wraps over the whole band instead of "…".
        const auto drawNote = [&](const core::ReportRow &row, int rx, int rw, bool page) {
            const QString text = row.cells.empty() ? QString() : q(row.cells.front());
            const int h = fmBody.boundingRect(QRect(0, 0, rw, 10000), Qt::TextWordWrap, text).height() + 5;
            if (page)
                room(h);
            p.setFont(body);
            p.drawText(QRect(rx, y, rw, h), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, text);
            y += h;
        };
        const auto heading = [&](int rx, int rw) {
            if (r.columns.empty())
                return;
            if (paging)
                room(headingH(rw) + lineH);
            drawRowIn(r.columns, bold, rx, rw, true);
            p.drawLine(rx, y, rx + rw, y);
            y += 4;
        };
        // (Side by side, notes are left for the whole width below.)
        const auto drawRows = [&](std::size_t from, std::size_t to, int rx, int rw, bool page, bool notes) {
            for (std::size_t i = from; i < to; ++i) {
                const core::ReportRow &row = r.rows[i];
                if (!notes && row.kind == core::ReportRow::Kind::Note)
                    continue;
                if (row.kind == core::ReportRow::Kind::Section && i != from)
                    y += lineH / 3;
                if (page)
                    room(lineH * 2);
                if (row.kind == core::ReportRow::Kind::Note && row.cells.size() <= 1) {
                    drawNote(row, rx, rw, page);
                    continue;
                }
                if (row.kind == core::ReportRow::Kind::Total) {
                    p.drawLine(rx + rw / 2, y, rx + rw, y);
                    y += 3;
                }
                drawRowIn(row.cells, strongRow(row) ? bold : body, rx, rw);
            }
        };
        const auto heightOf = [&](std::size_t from, std::size_t to) {
            int h = 0;
            for (std::size_t i = from; i < to; ++i)
                if (r.rows[i].kind != core::ReportRow::Kind::Note)
                    h += lineH + (r.rows[i].kind == core::ReportRow::Kind::Section && i != from ? lineH / 3 : 0)
                         + (r.rows[i].kind == core::ReportRow::Kind::Total ? 3 : 0);
            return h;
        };
        // Split in two only on the full width, only at a section heading with a quarter of the rows each side
        // (never in the middle of one drawer's count), and only when every label fits in half (no "…").
        const int gap = 40, half = (width - gap) / 2;
        int halfNumbers = 0;
        for (const int cw : widthsFor(half))
            halfNumbers += cw;
        const int halfLabelW = half - halfNumbers - 10;
        const bool labelsFit = std::ranges::all_of(r.rows, [&](const core::ReportRow &row) {
            if (row.cells.empty() || row.kind == core::ReportRow::Kind::Note)
                return true;
            return (strongRow(row) ? fmBold : fmBody).horizontalAdvance(q(row.cells.front())) <= halfLabelW;
        });
        std::size_t split = 0;
        if (full && cols <= 3 && r.columns.size() <= 3 && r.rows.size() >= 12 && labelsFit) {
            const std::size_t mid = r.rows.size() / 2;
            std::size_t best = 0;
            for (std::size_t i = 1; i < r.rows.size(); ++i)
                if (r.rows[i].kind == core::ReportRow::Kind::Section
                    && (best == 0 || (i > mid ? i - mid : mid - i) < (best > mid ? best - mid : mid - best)))
                    best = i;
            if (best >= r.rows.size() / 4 && r.rows.size() - best >= r.rows.size() / 4
                && std::max(heightOf(0, best), heightOf(best, r.rows.size())) + lineH + 4 <= bottom - margin - lineH * 4)
                split = best;
        }
        const int titleH = lineH * 2 + (r.subtitle.empty() ? 0 : lineH);
        const int tall = split > 0 ? std::max(heightOf(0, split), heightOf(split, r.rows.size())) + headingH(half) : 0;
        // The title goes with what's under it (2026-12-18: "Drawers" was left alone at the foot of a page).
        if (paging)
            room(split > 0 ? titleH + tall : titleH + headingH(bandW) + lineH * 3);
        p.setFont(title);
        p.drawText(QRect(x0, y, bandW, lineH * 2), Qt::AlignLeft | Qt::AlignVCenter, q(r.title));
        y += lineH * 2;
        if (!r.subtitle.empty()) {
            p.setFont(body);
            p.drawText(QRect(x0, y, bandW, lineH), Qt::AlignLeft | Qt::AlignVCenter, q(r.subtitle));
            y += lineH;
        }
        if (split > 0) {
            const int top = y;
            heading(x0, half);
            drawRows(0, split, x0, half, false, false);
            const int leftEnd = y;
            y = top;
            heading(x0 + half + gap, half);
            drawRows(split, r.rows.size(), x0 + half + gap, half, false, false);
            p.drawLine(x0 + half + gap / 2, top, x0 + half + gap / 2, std::max(y, leftEnd));
            y = std::max(y, leftEnd);
            for (const core::ReportRow &row : r.rows)
                if (row.kind == core::ReportRow::Kind::Note) {
                    if (row.cells.size() <= 1) {
                        drawNote(row, x0, bandW, paging);
                        continue;
                    }
                    if (paging)
                        room(lineH);
                    drawRowIn(row.cells, body, x0, bandW);
                }
        } else {
            heading(x0, bandW);
            drawRows(0, r.rows.size(), x0, bandW, paging, true);
        }
        y += lineH;
    };
    // Item Sales and Sales by Category in two columns side by side, page after page, in smaller type (owner
    // 2026-12-18: "mostly view by screen and can zoom"). Each page's columns come out even when what's left fits.
    // (Sales by Hour: one column, the small type only: shorter, owner 2026-12-18.)
    const auto drawFlowing = [&](const core::Report &r, int sides) {
        QFont small = body;
        small.setPointSizeF(7);
        QFont smallBold = small;
        smallBold.setBold(true);
        const QFontMetrics fmS(small, &pdf), fmSB(smallBold, &pdf);
        const int lh = fmS.height() + 3;
        const int gap = 40, colW = sides == 1 ? width * 3 / 5 : (width - gap) / 2;   // one: a compact table
        std::size_t cols = r.columns.size();
        for (const core::ReportRow &row : r.rows)
            cols = std::max(cols, row.cells.size());
        // Amount columns as wide as their widest amount or heading; the name takes the rest ("…" if longer).
        std::vector<int> w(cols, 0);
        for (const core::ReportRow &row : r.rows) {
            if (row.kind == core::ReportRow::Kind::Note)
                continue;
            for (std::size_t j = 1; j < row.cells.size(); ++j) {
                const std::size_t c = cols - row.cells.size() + j;
                w[c] = std::max(w[c], (strongRow(row) ? fmSB : fmS).horizontalAdvance(q(row.cells[j])) + 12);
            }
        }
        for (std::size_t j = 1; j < r.columns.size(); ++j) {
            const std::size_t c = cols - r.columns.size() + j;
            w[c] = std::max(w[c], fmSB.horizontalAdvance(q(r.columns[j])) + 12);
        }
        const auto drawCells = [&](const std::vector<std::string> &cells, const QFont &f, int x0) {
            p.setFont(f);
            const QFontMetrics fm(f, &pdf);
            int rest = 0;
            for (std::size_t j = 1; j < cells.size(); ++j)
                rest += w[cols - cells.size() + j];
            int x = x0;
            for (std::size_t j = 0; j < cells.size(); ++j) {
                const int cw = j == 0 ? colW - rest : w[cols - cells.size() + j];
                if (j == 0)
                    p.drawText(QRect(x, y, cw, lh), Qt::AlignLeft | Qt::AlignVCenter,
                               fm.elidedText(q(cells[j]), Qt::ElideRight, cw - 8));
                else
                    p.drawText(QRect(x, y, cw - 3, lh), Qt::AlignRight | Qt::AlignVCenter,
                               fm.elidedText(q(cells[j]), Qt::ElideRight, cw - 6));
                x += cw;
            }
            y += lh;
        };
        const int headH = r.columns.empty() ? 0 : lh + 4;
        const auto drawHead = [&](int x0) {
            if (r.columns.empty())
                return;
            drawCells(r.columns, smallBold, x0);
            p.drawLine(x0, y, x0 + colW, y);
            y += 4;
        };
        std::vector<std::size_t> rows;
        for (std::size_t i = 0; i < r.rows.size(); ++i)
            if (r.rows[i].kind != core::ReportRow::Kind::Note)
                rows.push_back(i);
        const auto rowH = [&](std::size_t k) {
            const core::ReportRow &row = r.rows[rows[k]];
            return lh + (row.kind == core::ReportRow::Kind::Section && k ? lh / 3 : 0)
                   + (row.kind == core::ReportRow::Kind::Total ? 3 : 0);
        };
        int left = 0;
        for (std::size_t k = 0; k < rows.size(); ++k)
            left += rowH(k);

        const int titleH = lineH * 2 + (r.subtitle.empty() ? 0 : lineH);
        room(titleH + headH + lh * 4);
        p.setFont(title);
        p.drawText(QRect(side, y, width, lineH * 2), Qt::AlignLeft | Qt::AlignVCenter, q(r.title));
        y += lineH * 2;
        if (!r.subtitle.empty()) {
            p.setFont(body);
            p.drawText(QRect(side, y, width, lineH), Qt::AlignLeft | Qt::AlignVCenter, q(r.subtitle));
            y += lineH;
        }
        std::size_t k = 0;
        while (k < rows.size()) {
            // One page: the left column, then the right one.
            const int top = y;
            const int avail = bottom - top - headH;
            // All that's left fits on this page: share it out evenly; otherwise fill the left column.
            const int target = sides == 1 ? avail : left <= 2 * avail ? (left + 1) / 2 : avail;
            int ends[2] = {top, top};
            for (int col = 0; col < sides && k < rows.size(); ++col) {
                const int x0 = side + col * (colW + gap);
                y = top;
                drawHead(x0);
                int used = 0;
                while (k < rows.size()) {
                    const int h = rowH(k);
                    const bool section = r.rows[rows[k]].kind == core::ReportRow::Kind::Section;
                    // Full, or a heading that would end the column with nothing under it: next column.
                    if (used > 0 && (y + h > bottom || (col == 0 && sides == 2 && used + h > target)
                                     || (section && y + h + lh > bottom)))
                        break;
                    const core::ReportRow &row = r.rows[rows[k]];
                    if (row.kind == core::ReportRow::Kind::Section && used > 0)
                        y += lh / 3;
                    if (row.kind == core::ReportRow::Kind::Total) {
                        p.drawLine(x0 + colW / 2, y, x0 + colW, y);
                        y += 3;
                    }
                    drawCells(row.cells, strongRow(row) ? smallBold : small, x0);
                    used += h;
                    left -= h;
                    ++k;
                }
                ends[col] = y;
            }
            if (ends[1] > top)
                p.drawLine(side + colW + gap / 2, top, side + colW + gap / 2, std::max(ends[0], ends[1]));
            y = std::max(ends[0], ends[1]);
            if (k < rows.size())
                newPage();
        }
        // Notes under it, the whole width.
        for (const core::ReportRow &row : r.rows)
            if (row.kind == core::ReportRow::Kind::Note && !row.cells.empty()) {
                const QString text = q(row.cells.front());
                const int h = fmS.boundingRect(QRect(0, 0, width, 10000), Qt::TextWordWrap, text).height() + 4;
                room(h);
                p.setFont(small);
                p.drawText(QRect(side, y, width, h), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, text);
                y += h;
            }
        y += lineH;
    };
    // How tall a report is in a half band (for Sales Summary beside Deposit).
    const auto halfHeight = [&](const core::Report &r) {
        int h = lineH * 2 + (r.subtitle.empty() ? 0 : lineH) + (r.columns.empty() ? 0 : lineH + 4) + lineH;
        for (std::size_t i = 0; i < r.rows.size(); ++i)
            h += lineH + (r.rows[i].kind == core::ReportRow::Kind::Section && i ? lineH / 3 : 0)
                 + (r.rows[i].kind == core::ReportRow::Kind::Total ? 3 : 0);
        return h;
    };

    for (std::size_t k = 0; k < reports.size(); ++k) {
        const core::Report &r = reports[k];
        if (!hasContent(r))
            continue;
        // The Sales Summary and Deposit and Balance side by side (owner 2026-12-15: "sales and deposits should
        // be side by side"), when both fit on the page that way.
        if (r.id == "sales" && k + 1 < reports.size() && reports[k + 1].id == "deposit" && hasContent(reports[k + 1])) {
            const core::Report &dep = reports[k + 1];
            const int gap = 40, half = (width - gap) / 2;
            const int tall = std::max(halfHeight(r), halfHeight(dep));
            if (tall <= bottom - margin) {
                if (y + tall > bottom)
                    newPage();
                const int top = y;
                drawReport(r, side, half, false);
                const int leftEnd = y;
                y = top;
                drawReport(dep, side + half + gap, half, false);
                p.drawLine(side + half + gap / 2, top + lineH * 2, side + half + gap / 2, std::max(y, leftEnd) - lineH);
                y = std::max(y, leftEnd);
                ++k;
                continue;
            }
        }
        if (r.id == "items" || r.id == "categories")
            drawFlowing(r, 2);
        else if (r.id == "hourly")
            drawFlowing(r, 1);
        else
            drawReport(r, side, width, true);
    }

    // The exception tickets, as printed (the store's copy).
    if (!ticketPictures.empty()) {
        newPage();
        p.setFont(title);
        p.drawText(QRect(side, y, width, lineH * 2), Qt::AlignLeft | Qt::AlignVCenter,
                   u"Exception tickets (%1)"_s.arg(qsizetype(ticketPictures.size())));
        y += lineH * 2;
        const int gap = 24, across = 3;
        const int colW = (width - gap * (across - 1)) / across;
        int x = 0, rowH = 0;
        for (const QImage &img : ticketPictures) {
            if (img.isNull())
                continue;
            int w = colW, h = int(img.height() * double(colW) / img.width());
            const int full = bottom - margin;
            if (h > full) {   // taller than a page: shrunk to fit
                w = int(w * double(full) / h);
                h = full;
            }
            if (x >= across) {
                x = 0;
                y += rowH + gap;
                rowH = 0;
            }
            if (y + h > bottom) {
                newPage();
                x = 0;
                rowH = 0;
            }
            p.drawImage(QRect(side + x * (colW + gap), y, w, h), img);
            rowH = std::max(rowH, h);
            ++x;
        }
    }
    footer();
    p.end();
    return true;
}

} // namespace vt::print
