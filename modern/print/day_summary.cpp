#include "print/day_summary.hh"

#include <QDateTime>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPageSize>
#include <QPainter>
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
                        const std::vector<QImage> &ticketPictures)
{
    QPdfWriter pdf(out);
    pdf.setPageSize(QPageSize(QPageSize::Letter));
    pdf.setResolution(150);
    pdf.setTitle(heading);
    pdf.setCreator(u"ViewTouch"_s);
    QPainter p;
    if (!p.begin(&pdf))
        return false;
    const int margin = 90;   // 0.6 in at 150 dpi
    const int width = pdf.width() - 2 * margin;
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
        p.drawText(QRect(margin, bottom, width, lineH), Qt::AlignRight | Qt::AlignVCenter,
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

    p.setFont(cover);
    p.drawText(QRect(margin, y, width, lineH * 2), Qt::AlignLeft | Qt::AlignVCenter, heading);
    y += lineH * 2;
    p.setFont(body);
    p.drawText(QRect(margin, y, width, lineH), Qt::AlignLeft | Qt::AlignVCenter,
               u"Made %1"_s.arg(QDateTime::currentDateTime().toString(u"yyyy-MM-dd h:mm AP"_s)));
    y += lineH * 2;

    for (const core::Report &r : reports) {
        if (!hasContent(r))
            continue;
        room(lineH * 6);   // a title with nothing under it: on the next page
        p.setFont(title);
        p.drawText(QRect(margin, y, width, lineH * 2), Qt::AlignLeft | Qt::AlignVCenter, q(r.title));
        y += lineH * 2;
        if (!r.subtitle.empty()) {
            p.setFont(body);
            p.drawText(QRect(margin, y, width, lineH), Qt::AlignLeft | Qt::AlignVCenter, q(r.subtitle));
            y += lineH;
        }
        // Columns: the first takes what the others leave.
        std::size_t cols = r.columns.size();
        for (const core::ReportRow &row : r.rows)
            cols = std::max(cols, row.cells.size());
        const int numberCols = std::max(0, int(cols) - 1);
        // Draws one row in a band of the page (x0, bandW): the whole width, or half of it.
        const auto drawRowIn = [&](const std::vector<std::string> &cells, const QFont &font, int x0, int bandW) {
            p.setFont(font);
            const int numberW = numberCols > 0 ? std::min(bandW / (bandW < width ? 4 : 5), bandW / (numberCols + 2)) : 0;
            const int firstW = bandW - numberW * std::max(0, int(cells.size()) - 1);
            int x = x0;
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const int w = i == 0 ? firstW : numberW;
                const Qt::Alignment a = (i == 0 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter;
                p.drawText(QRect(x, y, w, lineH), a, QFontMetrics(font, &pdf).elidedText(q(cells[i]), Qt::ElideRight, w - 10));
                x += w;
            }
            y += lineH;
        };
        // (Side by side, notes are left for the whole width below.)
        const auto drawRows = [&](std::size_t from, std::size_t to, int x0, int bandW, bool paging, bool notes = true) {
            for (std::size_t i = from; i < to; ++i) {
                const core::ReportRow &row = r.rows[i];
                if (!notes && row.kind == core::ReportRow::Kind::Note)
                    continue;
                if (row.kind == core::ReportRow::Kind::Section && i != from)
                    y += lineH / 3;
                if (paging)
                    room(lineH * 2);
                if (row.kind == core::ReportRow::Kind::Total) {
                    p.drawLine(x0 + bandW / 2, y, x0 + bandW, y);
                    y += 3;
                }
                const bool strong = row.kind == core::ReportRow::Kind::Section || row.kind == core::ReportRow::Kind::Total;
                drawRowIn(row.cells, strong ? bold : body, x0, bandW);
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
        // A label-and-amount report (the Sales Summary): two columns side by side, split at a section near the
        // middle, when it fits on a page that way. Owner 2026-12-15: condense the End of Day sales report.
        std::size_t split = 0;
        // Only at a section heading (never in the middle of one drawer's count: 2026-12-15 preview), and only
        // when every label fits in half the page (no "…").
        const int halfLabelW = (width - 40) / 2 - (width - 40) / 2 / 4 - 10;
        const bool labelsFit = std::ranges::all_of(r.rows, [&](const core::ReportRow &row) {
            if (row.cells.empty() || row.kind == core::ReportRow::Kind::Note)
                return true;
            const QFont &f = row.kind == core::ReportRow::Kind::Section || row.kind == core::ReportRow::Kind::Total ? bold : body;
            return QFontMetrics(f, &pdf).horizontalAdvance(q(row.cells.front())) <= halfLabelW;
        });
        if (cols <= 2 && r.columns.size() <= 2 && r.rows.size() >= 12 && labelsFit) {
            const std::size_t mid = r.rows.size() / 2;
            std::size_t best = 0;
            for (std::size_t i = 1; i < r.rows.size(); ++i)
                if (r.rows[i].kind == core::ReportRow::Kind::Section
                    && (best == 0 || (i > mid ? i - mid : mid - i) < (best > mid ? best - mid : mid - best)))
                    best = i;
            // Neither side under a quarter of the rows.
            if (best == 0 || best < r.rows.size() / 4 || r.rows.size() - best < r.rows.size() / 4)
                best = 0;
            const int tall = std::max(heightOf(0, best), heightOf(best, r.rows.size())) + (r.columns.empty() ? 0 : lineH + 4);
            if (best > 0 && tall <= bottom - margin - lineH * 4)
                split = best;
        }
        if (split > 0) {
            const int gap = 40, half = (width - gap) / 2;
            room(std::max(heightOf(0, split), heightOf(split, r.rows.size())) + (r.columns.empty() ? 0 : lineH + 4));
            const int top = y;
            const auto heading = [&](int x0) {   // "Amount" over each half
                if (r.columns.empty())
                    return;
                drawRowIn(r.columns, bold, x0, half);
                p.drawLine(x0, y, x0 + half, y);
                y += 4;
            };
            heading(margin);
            drawRows(0, split, margin, half, false, false);
            const int leftEnd = y;
            y = top;
            heading(margin + half + gap);
            p.drawLine(margin + half + gap / 2, top, margin + half + gap / 2,
                       top + std::max(heightOf(0, split), heightOf(split, r.rows.size())) + (r.columns.empty() ? 0 : lineH + 4));
            drawRows(split, r.rows.size(), margin + half + gap, half, false, false);
            y = std::max(y, leftEnd);
            for (const core::ReportRow &row : r.rows)
                if (row.kind == core::ReportRow::Kind::Note) {
                    room(lineH);
                    drawRowIn(row.cells, body, margin, width);
                }
        } else {
            if (!r.columns.empty()) {
                room(lineH);
                drawRowIn(r.columns, bold, margin, width);
                p.drawLine(margin, y, margin + width, y);
                y += 4;
            }
            drawRows(0, r.rows.size(), margin, width, true);
        }
        y += lineH;
    }

    // The exception tickets, as printed (the store's copy).
    if (!ticketPictures.empty()) {
        newPage();
        p.setFont(title);
        p.drawText(QRect(margin, y, width, lineH * 2), Qt::AlignLeft | Qt::AlignVCenter,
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
            p.drawImage(QRect(margin + x * (colW + gap), y, w, h), img);
            rowH = std::max(rowH, h);
            ++x;
        }
    }
    footer();
    p.end();
    return true;
}

} // namespace vt::print
