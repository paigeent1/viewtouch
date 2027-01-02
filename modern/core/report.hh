#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include "core/check.hh"
#include "core/customer.hh"
#include "core/day.hh"
#include "core/employee.hh"
#include "core/menu.hh"
#include "core/settings.hh"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vt::core {

// A report as plain rows, rendered by the reportView widget on screen and by
// the ticket formatter on paper (legacy Report / ReportEntry).
struct ReportRow {
    enum class Kind { Line, Section, Total, Note };
    Kind kind = Kind::Line;
    std::vector<std::string> cells;   // first cell left-aligned, the rest right

    bool operator==(const ReportRow &) const = default;
};

struct Report {
    std::string id;
    std::string title;
    std::string subtitle;
    std::vector<std::string> columns;
    std::vector<ReportRow> rows;

    void section(const std::string &title) { rows.push_back({ReportRow::Kind::Section, {title}}); }
    void line(std::vector<std::string> cells) { rows.push_back({ReportRow::Kind::Line, std::move(cells)}); }
    void total(std::vector<std::string> cells) { rows.push_back({ReportRow::Kind::Total, std::move(cells)}); }
    void note(const std::string &text) { rows.push_back({ReportRow::Kind::Note, {text}}); }
    // First line whose first cell is `label`; empty if none. For tests.
    std::vector<std::string> find(const std::string &label) const;
};

struct ReportContext {
    const PosSettings &settings;
    std::string period;                                // "Today", "Tue Sep 29"...
    std::function<std::string(std::int64_t)> clock;   // epoch ms -> "10:31 AM"
    std::int64_t now = 0;
    std::function<int(std::int64_t)> hourOf;          // epoch ms -> local hour 0-23
    std::function<int(std::int64_t)> dayOf;           // epoch ms -> local day (any number per date)
    std::int64_t weekStart = 0;                       // start of the current pay week
    std::function<std::string(std::int64_t)> date;    // epoch ms -> "Oct 5" (empty: the clock)
    // The refunds given in the period, taken off its sales (owner 2027-01-01; Refund::split). Null: none known.
    const std::vector<Refund> *refunds = nullptr;

    std::string money(Money m) const;
};

// Net cash a closed check left in its drawer.
Money cashIntoDrawer(const Check &check, const TaxRates &rates);
// Starting bank + net cash of the checks closed into this drawer + pay-ins
// - pay-outs.
Money expectedCash(const DrawerSession &drawer, const std::vector<Check> &closed, const TaxRates &rates);

// Card tips and gratuity an employee earned on these checks, less the tips
// already paid out to them from any drawer.
Money tipsOwed(const std::string &employeeId, const std::vector<Check> &closed,
               const std::vector<DrawerSession> &drawers, const TaxRates &rates);

// Everyone's tips after tip-outs: what they earned on their checks, what
// they tipped out (PosSettings::tipOuts), what they put in the tip pool and
// their share of the pools (by hours worked, `hours`: employee id -> hours
// today), what was paid out. Cash tips they told at clock out (`cashTips`)
// count as earned and as paid (they kept them).
struct TipShare {
    std::string name;
    Money tips, gratuity, cash;   // card tips and party gratuity on their checks; cash tips told
    Money earned, tipOut, toPool, fromPool, paid;
    Money owed() const { return earned - tipOut - toPool + fromPool - paid; }
};
std::map<std::string, TipShare> tipShares(const std::vector<Check> &closed, const std::vector<DrawerSession> &drawers,
                                          const PosSettings &settings, const std::vector<Employee> &employees,
                                          const std::map<std::string, double> &hours,
                                          const std::map<std::string, Money> &cashTips = {});

// Refunds: the day's (given), else those on these checks (a range).
Report salesSummary(const std::vector<Check> &closed, const ReportContext &ctx,
                    const std::vector<Refund> *refunds = nullptr);
// Who worked, at the end of Sales Summary (owner 2027-01-02): each shift's in, out and hours, or (a longer period)
// each person's shifts and hours. Nothing when nobody clocked in.
void addTimePunches(Report &r, const std::vector<TimePunch> &punches, const std::vector<Employee> &employees,
                    const ReportContext &ctx, bool each);
Report itemSales(const std::vector<Check> &closed, const std::vector<MenuItem> &menu, const ReportContext &ctx);
// Checks, guests and net sales per server, then the same per terminal it was paid on (Check::closedOn;
// older checks: "(unknown)").
Report serverSales(const std::vector<Check> &closed, const ReportContext &ctx);
// Sales by employee and item (spiffs): each line counted for whoever rang it in (OrderLine::addedBy; the
// kiosk as "Kiosk"; lines from before that was kept: the check's server, marked "(server)"). Qty and gross
// sales per line, voided lines, gift cards and fees left out, totals per employee. `filter`: empty, or text
// matched (any case) against the item's name, id, UPCs and its category's id or name.
Report employeeItemSales(const std::vector<Check> &closed, const std::vector<MenuItem> &menu,
                         const std::vector<MenuCategory> &categories, const std::string &filter,
                         const ReportContext &ctx);
// Deliveries by driver: how many, their sales, delivery fees, tips, and how
// long they were out on average.
Report driverReport(const std::vector<Check> &closed, const ReportContext &ctx);
// Today's punches with breaks and worked hours, then each person's hours
// today and this pay week with overtime (`earlier`: this week's punches
// from earlier days), then what today's labor costs (each shift at the pay
// it was clocked in at, overtime at time and a half) against `netSales`.
// Overtime as a state's law has it: hours over `dailyHours` in a day at time
// and a half, over `doubleDailyHours` at double time; the seventh day in a
// row of a work week (California): its first 8 hours at time and a half,
// the rest double. Then regular hours (only those: nothing counts twice)
// over `weeklyHours` in the week at time and a half. 0: no such rule.
struct OvertimeRules {
    int dailyHours = 0;
    int doubleDailyHours = 0;
    int weeklyHours = 40;
    bool seventhDay = false;
};
struct HoursSplit {
    std::int64_t regular = 0, overtime = 0, doubleTime = 0;   // ms
    HoursSplit operator-(const HoursSplit &o) const
    {
        return {regular - o.regular, overtime - o.overtime, doubleTime - o.doubleTime};
    }
};
// One person's work week, a day at a time (day 0 is the week's first; days
// not worked are 0).
HoursSplit splitHours(const std::vector<std::int64_t> &daysMs, const OvertimeRules &rules);

Report laborReport(const std::vector<TimePunch> &punches, const std::vector<Employee> &employees,
                   const ReportContext &ctx, const std::vector<TimePunch> &earlier = {}, Money netSales = {});
// The Time Clock report, as ILSA printed it (owner's printout 2026-11-09): the store's name, address and
// phone, then each employee (number and name) with one line per punch - begin and end date and time,
// hours and minutes (HH:MM, the time worked to the nearest minute, as ILSA's printout has it: 3:06:45 is
// 03:07) and decimal hours (those minutes / 60, to 2 places) -
// a subtotal each and a Grand Total Hours line. Totals are the lines' minutes added up, then made decimal
// (never the rounded decimals added). Paid time as Labor counts it (TimePunch::workedMs): unpaid breaks
// are listed under their punch and left out; paid ones (PosSettings::paidBreaks) listed and counted.
// A punch still open shows "(still clocked in)" and is left out of the totals (it has no end yet).
// Punches a manager changed (PosSettings::punchChanges) are marked "*edited", with a footnote.
// `punches`: those to show (the caller picks the days); `employeeId`: only theirs (empty: everyone).
// `paper`: for 80 mm receipt paper, each punch on two lines (In, then Out with the hours).
struct TimeClockOptions {
    std::int64_t from = 0, to = 0;     // the days shown in the heading (epoch ms, `to` the midnight after)
    std::string employeeId;
    bool paper = false;
    // English phrase -> the screen's language (none: English).
    std::function<std::string(const std::string &)> words;
};
// 2637 minutes -> "43:57" and "43.95".
std::string clockHours(std::int64_t minutes);
std::string decimalHours(std::int64_t minutes);
Report timeClockReport(const std::vector<TimePunch> &punches, const std::vector<Employee> &employees,
                       const ReportContext &ctx, const TimeClockOptions &options);
// Open the store's slip (owner 2026-11-29): the till and the change fund as counted, bill by bill,
// against what Store Settings says they should be.
Report openingReport(const DrawerSession &d, const ReportContext &ctx);
Report drawerReport(const std::vector<DrawerSession> &drawers, const std::vector<Check> &closed,
                    const ReportContext &ctx);
// Cash paid out of drawers and banks for expenses: by category, then each one.
Report expensesReport(const std::vector<DrawerSession> &drawers, const ReportContext &ctx);
// Net sales by the hour checks closed in.
// profit: a check's GP $ (the Gross Profit report's); given, each hour shows its own.
Report hourlySales(const std::vector<Check> &closed, const ReportContext &ctx,
                   const std::function<Money(const Check &)> &profit = {});
// Net sales per family (category), with its share of the day.
Report categorySales(const std::vector<Check> &closed, const std::vector<MenuItem> &menu, const ReportContext &ctx);
// Every void, discount, reopen, transfer, move and merge, with who and when.
Report auditReport(const std::vector<const Check *> &checks, const ReportContext &ctx);
// The original's exception reports, by employee: voids, discounts and comps,
// payments taken back, reopened checks, moved / transferred / merged checks,
// and drawers opened with no sale (from `drawers`; none over a date range).
// What was changed on the manager screens, the Menu Builder and the pages, newest first.
Report changesReport(const std::vector<Change> &changes, const ReportContext &ctx);
Report exceptionsReport(const std::vector<const Check *> &checks, const std::vector<DrawerSession> &drawers,
                        const ReportContext &ctx);
// One exception, for the Exceptions search (Manager > Reports): the very events the Exceptions report
// counts (from the same checks and drawers), one by one, plus refunds and ID checks by hand or refused.
struct ExceptionEntry {
    std::int64_t at = 0;
    std::string who;          // as the report names them: "(nobody logged in)" when no one was
    std::string type;         // void | errorCorrect | discount | takenBack | reopen | cancel | noSale | refund | ageHand | ageRefused
    std::int64_t checkId = 0; // 0: a No Sale
    std::string checkLabel;
    std::string what;         // "Voided Caesar ($9.75)", the item or what was done
    Money amount;
    std::string reason;
    std::string approvedBy;   // a manager's approval on the spot, just before it
    std::string drawer;       // No Sale: which drawer
};
// A payment taken back and paid another way (owner 2026-12-26: Credit changed to Cash after reopening).
struct PaymentChange {
    std::size_t event = 0;     // its unpay event, in check.events
    std::string from, to;      // "Credit", "Cash" (paid with more than one: "Cash, Debit")
    bool reopened = false;     // the check had been closed
};
std::vector<PaymentChange> paymentChanges(const Check &check);

std::vector<ExceptionEntry> exceptionEntries(const std::vector<const Check *> &checks, const std::vector<DrawerSession> &drawers,
                                             const std::vector<Refund> &refunds);
// The types in the order the screen lists them.
const std::vector<std::string> &exceptionTypes();
// The Exceptions report's section that counts a type ("" for one it doesn't count).
std::string exceptionReportSection(const std::string &type);
// Loss Watch: each person's voids of items already sent, comps and discounts,
// payments and discounts taken back and reopened checks (each per $1,000 they
// sold), and drawers opened with no sale (per day they worked), against the
// whole store's. Anyone at 2.5 times the store's or more (and 3 times or more)
// is worth a look, with what they did listed. Rates, not counts: someone who
// works more isn't flagged for that.
Report lossWatchReport(const std::vector<const Check *> &checks, const std::vector<DrawerSession> &drawers,
                       const ReportContext &ctx);
// The original's Deposit / Book Balance: the cash to take to the bank (each
// drawer counted, less the starting cash kept for tomorrow), card payments
// to settle, and whether what was collected matches what was sold.
Report depositReport(const std::vector<DrawerSession> &drawers, const std::vector<Check> &closed,
                     const std::vector<const Check *> &open, const ReportContext &ctx,
                     const std::vector<Refund> &refunds = {});
// Gift cards sold and spent since `since`, what is still on cards (owed by
// the store), and house account charges, payments and balances.
Report accountsReport(const std::vector<GiftCard> &cards, const std::vector<CustomerRecord> &customers,
                      std::int64_t since, const ReportContext &ctx);
// showPins: managers see each card's PIN; everyone else sees "••••".
Report giftCardsSubReport(const std::string &mode, const std::vector<GiftCard> &cards, const std::vector<Check> &checks, std::int64_t fromMs, std::int64_t toMs, const ReportContext &ctx, bool showPins = false);
// Kitchen ticket times by station: from sent to made (bumped) - how many,
// the average, the longest, how many were late - and the slowest tickets.
Report kitchenReport(const std::vector<const Check *> &checks, int lateMinutes, const ReportContext &ctx);
Report nextShiftSlip(const DrawerSession &d, const ReportContext &ctx);   // printed after a closing count
Report tipsReport(const std::map<std::string, TipShare> &shares, const ReportContext &ctx);
// Dine-in table turns: how long checks were open (seated to paid), by
// party size and by table, with the average check and per guest.
Report tableTurns(const std::vector<Check> &closed, const ReportContext &ctx);
// The original's Customer Detail: each customer's visits, spending, average,
// last visit and most-ordered item over the period (best customers first).
Report customersReport(const std::vector<Check> &closed, const ReportContext &ctx);
// The original's Royalty: the franchise fee and advertising fund on net sales.
Report royaltyReport(const std::vector<Check> &closed, const ReportContext &ctx);
// The sales as a balanced journal by account (Chart of Accounts): its CSV
// goes to QuickBooks or an accountant. `familyOf`: menu item id -> family.
Report accountingReport(const std::vector<Check> &closed, const std::map<std::string, std::string> &familyOf,
                        const ReportContext &ctx);
// Buydowns (core/buydown.hh). The Buydown Definition report, as ILSA printed it: the store's name, address
// and phone, when it was printed, then each chosen definition as a block (name, amount, ID; style and qty;
// dates; receipt text, manufacturer, rpt code, sale acct; taxes; subunits) and its items (UPC, description,
// Part/Ctn, price, buydown amount, sale price).
Report buydownDefinitionReport(const std::vector<const Buydown *> &defs, const std::vector<MenuItem> &menu,
                               const ReportContext &ctx);
// System discounts (core/system_discount.hh): the System Discount Definition report, as ILSA's: each chosen one
// (name, ID, type, counts, dates, taxes, its levels) and its items (UPC, description, price).
Report systemDiscountDefinitionReport(const std::vector<const SystemDiscount *> &defs, const std::vector<MenuItem> &menu,
                                      const ReportContext &ctx);
// What the buydowns gave at the register on these checks: per definition (its dates, manufacturer, rpt code,
// acct #), each UPC's units, packs, cartons, carton equivalents and amount, then by manufacturer and in all.
// `only`: one definition (its id, ID number or part of its name; shown even with nothing sold); empty: every
// definition that gave something.
Report buydownsReport(const std::vector<Check> &closed, const std::vector<Buydown> &defs, const std::vector<MenuItem> &menu,
                      const ReportContext &ctx, const std::string &only = {});
// `now` with two more columns: the same row's last value in `before`, and
// the change in percent (rows matched by kind and first cell).
Report compareReports(const Report &now, const Report &before, const std::string &beforeLabel);

} // namespace vt::core
