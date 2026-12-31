// The End of Day cover sheet (owner 2026-12-21; the approved mockup of that day): the store and date, the
// weather; on the left Deliveries, Tax-exempt sales and Sales on account; on the right the Day totals
// (Customers first, large), Closed by, Separate deposits with their total and Employee sales; the morning's
// Humidity / TDS as the footer. Every section is drawn, "None to report" when empty.
#include "print/cover_sheet.hh"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPen>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace vt::print {

namespace {

QString q(const std::string &s) { return QString::fromStdString(s); }

constexpr int W = 11 * kCoverDpi, H = 8 * kCoverDpi + kCoverDpi / 2;
constexpr int L = kCoverDpi * 3 / 2, R = kCoverDpi * 3 / 2, B = kCoverDpi * 3 / 4, T = kCoverDpi / 4;

struct Pen {
    QPainter &p;
    bool dry = false;   // measuring only
    double scale = 1.0;

    QFont font(int px, bool bold) const
    {
        QFont f(u"DejaVu Sans"_s);
        f.setPixelSize(std::max(8, int(px * scale)));
        f.setBold(bold);
        return f;
    }
    // Text with its top at y; right-aligned to x when `right`. Cut to `room` wide (… at the end) when given.
    void text(int x, int y, const QString &s, int px, bool bold = false, bool right = false, QColor color = Qt::black,
              int room = 0)
    {
        if (dry)
            return;
        const QFont f = font(px, bold);
        const QFontMetrics m(f, p.device());
        const QString t = room > 0 ? m.elidedText(s, Qt::ElideRight, room) : s;
        p.setFont(f);
        p.setPen(color);
        const int w = m.horizontalAdvance(t);
        p.drawText(QPoint(right ? x - w : x, y + m.ascent()), t);
    }
    void line(int x0, int y0, int x1, int y1, int width, QColor color = Qt::black)
    {
        if (dry)
            return;
        p.setPen(QPen(color, width));
        p.drawLine(x0, y0, x1, y1);
    }
    int s(int v) const { return int(v * scale); }
};

} // namespace

QStringList coverCell(const QString &text, int room, int &px, const std::function<int(const QString &, int)> &width)
{
    if (room <= 0 || width(text, px) <= room)
        return {text};
    const int smallest = std::max(8, px * 3 / 4);
    while (px > smallest && width(text, px) > room)
        --px;
    QStringList lines;
    QString rest = text;
    while (!rest.isEmpty()) {
        qsizetype n = rest.size();
        while (n > 1 && width(rest.left(n), px) > room)
            --n;
        // Rather after a space, / or - in its second half than in the middle of a number.
        if (n < rest.size())
            for (qsizetype k = n; k > n / 2; --k)
                if (QStringView(u" /-").contains(rest.at(k - 1))) {
                    n = k;
                    break;
                }
        lines << rest.left(n);
        rest = rest.mid(n);
    }
    return lines;
}

void drawCoverSheet(QPainter &p, const core::CoverSheet &c, bool guide)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    if (guide) {
        QPen dash(QColor(u"#99cccc"_s), 3, Qt::DashLine);
        p.setPen(dash);
        p.drawRect(L, T, W - L - R, H - T - B);
    }
    const int x0 = L + 20, x1 = W - R - 20;
    const int split = x0 + int((x1 - x0) * 0.60);
    const int footY = H - B - 70;   // the footer's rule

    // The header: always full size.
    Pen pen{p};
    int y = T + 10;
    pen.text(x0, y, q(c.store), 62, true, false, Qt::black, split - x0);
    pen.text(x1, y + 6, q(c.date), 46, true, true);
    y += 74;
    pen.text(x0, y, q(c.word("Daily Sales Reconciliation")) + (c.z.empty() ? QString() : u"   ·   "_s + q(c.z)), 34);
    if (!c.weather.empty())
        pen.text(x1, y, q(c.word("Weather")) + u' ' + q(c.weather), 32, false, true, Qt::black, (x1 - x0) / 2);
    y += 50;
    pen.line(x0, y, x1, y, 4);
    y += 16;
    const int top = y;

    // The left column: its sections, smaller until they fit above the footer.
    const int lx = x0, lw = split - 10 - x0;
    const auto left = [&](Pen &pn) {
        int ly = top;
        const auto sec = [&](const std::string &title, const std::vector<std::string> &cols,
                             const std::vector<core::CoverSheet::Row> &rows, const std::vector<double> &widths,
                             const std::vector<bool> &right) {
            pn.text(lx, ly, q(c.word(title)), 40, true);
            ly += pn.s(56);
            if (rows.empty()) {
                pn.text(lx + 20, ly, q(c.word("None to report")), 36, false, false, QColor(u"#555555"_s));
                ly += pn.s(66);
                return;
            }
            std::vector<int> xs{lx};
            for (std::size_t i = 0; i + 1 < widths.size(); ++i)
                xs.push_back(xs.back() + int(lw * widths[i]));
            // Names and numbers whole (owner 2026-12-24: SAG's invoice number was cut to INV/2026/1...): smaller
            // type first, then a second line. The lines it took.
            const auto cell = [&](std::size_t i, const QString &t, int px, bool bold, QColor color) {
                if (right[i]) {
                    pn.text(xs[i] + int(lw * widths[i]) - 10, ly, t, px, bold, true, color);
                    return 1;
                }
                int size = px;
                const QStringList lines = coverCell(t, int(lw * widths[i]) - 14, size, [&](const QString &s, int at) {
                    return QFontMetrics(pn.font(at, bold), pn.p.device()).horizontalAdvance(s);
                });
                for (qsizetype n = 0; n < lines.size(); ++n)
                    pn.text(xs[i], ly + int(n) * pn.s(38), lines[n], size, bold, false, color);
                return int(lines.size());
            };
            for (std::size_t i = 0; i < cols.size(); ++i)
                cell(i, q(c.word(cols[i])), 28, true, QColor(u"#333333"_s));
            ly += pn.s(40);
            for (const auto &r : rows) {
                int lines = 1;
                for (std::size_t i = 0; i < cols.size() && i < r.cells.size(); ++i)
                    lines = std::max(lines, cell(i, q(r.cells[i]), 36, false, Qt::black));
                ly += pn.s(50) + (lines - 1) * pn.s(38);
            }
            ly += pn.s(22);
        };
        sec("Deliveries", {"Vendor", "Invoice #", "Amount", "Paid"}, c.deliveries, {.29, .36, .23, .12},
            {false, false, true, true});
        sec("Tax-exempt sales", {"Customer", "Check #", "Amount"}, c.taxExempt, {.46, .26, .28}, {false, false, true});
        sec("Sales on account", {"Account", "Check #", "Amount"}, c.onAccount, {.46, .26, .28}, {false, false, true});
        return ly;
    };

    // The right column.
    const int rx = split + 30;
    const auto rightCol = [&](Pen &pn) {
        int ry = top;
        pn.text(rx, ry, q(c.word("DAY TOTALS")), 34, true);
        ry += pn.s(52);
        pn.text(rx, ry, q(c.word("Customers")), 44, true);
        pn.text(x1, ry, q(c.customers), 48, true, true);
        ry += pn.s(70);
        pn.line(rx, ry - pn.s(10), x1, ry - pn.s(10), 2, QColor(u"#cccccc"_s));
        for (const auto &[label, value] : c.totals) {
            pn.text(rx, ry, q(c.word(label)), 36);
            pn.text(x1, ry, q(value), 38, true, true);
            ry += pn.s(58);
            pn.line(rx, ry - pn.s(8), x1, ry - pn.s(8), 2, QColor(u"#cccccc"_s));
        }
        ry += pn.s(6);
        if (!c.openingCount.empty()) {
            pn.text(rx, ry, q(c.word("Opening count")), 36);
            pn.text(x1, ry, q(c.openingCount), 34, true, true);
            ry += pn.s(58);
            pn.line(rx, ry - pn.s(8), x1, ry - pn.s(8), 2, QColor(u"#cccccc"_s));
        }
        pn.text(rx, ry, q(c.word("Closed by")), 36);
        pn.text(x1, ry, q(c.closedBy), 38, true, true);
        ry += pn.s(70);
        const auto list = [&](const std::string &title, const std::string &note,
                              const std::vector<core::CoverSheet::Row> &rows, const std::string &total) {
            pn.text(rx, ry, q(c.word(title)), 30, true);
            ry += pn.s(44);
            if (!note.empty()) {
                pn.text(rx, ry, q(c.word(note)), 24, false, false, QColor(u"#444444"_s));
                ry += pn.s(36);
            }
            if (rows.empty()) {
                pn.text(rx, ry, q(c.word("None to report")), 28, false, false, QColor(u"#555555"_s));
                ry += pn.s(42);
            }
            for (const auto &r : rows) {
                if (r.cells.size() >= 2) {
                    pn.text(x1, ry, q(r.cells[1]), 30, false, true);
                    pn.text(rx, ry, q(r.cells[0]), 28, false, false, Qt::black, x1 - rx - pn.s(150));
                }
                ry += pn.s(42);
            }
            if (!total.empty() && !rows.empty()) {
                pn.text(rx, ry, q(c.word("Total")), 30, true);
                pn.text(x1, ry, q(total), 30, true, true);
                ry += pn.s(42);
            }
            ry += pn.s(28);
        };
        list("SEPARATE DEPOSITS", "(not in the Cash Deposit)", c.deposits, c.depositsTotal);
        list("EMPLOYEE SALES", "", c.employeeSales, "");
        return ry;
    };

    const int room = footY - 10;
    const auto fit = [&](auto draw) {
        Pen m{p, true};
        while (m.scale > 0.5 && draw(m) > room)
            m.scale -= 0.05;
        Pen real{p, false, m.scale};
        draw(real);
    };
    fit(left);
    fit(rightCol);
    pen.line(split + 10, top, split + 10, footY - 16, 3);

    // The footer: the morning's humidity and TDS.
    pen.line(x0, footY, x1, footY, 3);
    const QString hum = c.humidity.empty() ? q(c.word("Not entered")) : q(c.humidity);
    Pen foot{p};
    const QString line = q(c.word("Humidity / TDS (morning):")) + u"  "_s + hum;
    while (foot.scale > 0.5
           && QFontMetrics(foot.font(34, false), p.device()).horizontalAdvance(line) > x1 - x0)
        foot.scale -= 0.05;
    foot.text(x0, footY + 14, line, 34);
    p.restore();
}

bool writeCoverPdf(QIODevice *out, const core::CoverSheet &c)
{
    QPdfWriter pdf(out);
    pdf.setPageLayout(QPageLayout(QPageSize(QPageSize::Letter), QPageLayout::Landscape, QMarginsF()));
    pdf.setResolution(kCoverDpi);
    pdf.setTitle(u"Daily Sales Reconciliation"_s);
    pdf.setCreator(u"ViewTouch"_s);
    QPainter p;
    if (!p.begin(&pdf))
        return false;
    drawCoverSheet(p, c);
    return p.end();
}

} // namespace vt::print
