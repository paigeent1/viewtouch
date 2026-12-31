#pragma once

// The End of Day cover sheet (owner 2026-12-21: "Daily Sales Reconciliation"): one landscape page that shows
// through the window of a 10x13 envelope, page 1 of the End of Day PDF, and printed by itself at End of Day
// (Store Settings > EOD Cover Page). PosService::coverSheet() fills it in; print/cover_sheet.cpp draws it.
// Plain text, already formatted: the drawing knows nothing about checks or money.

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace vt::core {

struct CoverSheet {
    std::string store;      // DANBURY (coverName)
    std::string date;       // Sun 12/20/2026
    std::string z;          // Z #0004642
    std::string weather;    // 45°F Partly Cloudy
    std::string customers;  // 47
    // Day totals, in order: Credit Cards, Cash Deposit, Coupons (mfr), BH Coupons, GCards Redeemed,
    // GCards Sold, Over/Short; with the card terminal's total typed and off from the cards rung: Cards
    // Over/Short, Cash + Cards. Credit Cards is the terminal's total when it was typed, else what was rung.
    std::vector<std::pair<std::string, std::string>> totals;
    std::string closedBy;   // KP  5:07 PM
    std::string openingCount;   // MR  accepted; MR  changed -$5.00 (empty: no last count to check against)

    struct Row {
        std::vector<std::string> cells;
    };
    std::vector<Row> deliveries;      // vendor, invoice #, amount, Paid ("Yes" or "")
    std::vector<Row> taxExempt;       // customer, check #, amount
    std::vector<Row> onAccount;       // customer, check #, amount
    std::vector<Row> deposits;        // "House pmt · Smith #1042", amount
    std::string depositsTotal;        // $334.50
    std::vector<Row> employeeSales;   // "MR · check #1101", amount
    std::string humidity;             // Danbury 69% / 245 · 9:41 AM · KP   (several: joined with "   ")
    // The sheet's words in the store's language, by their English ("Deliveries" -> "Entregas"); missing: English.
    std::map<std::string, std::string> words;
    std::string word(const std::string &english) const
    {
        const auto it = words.find(english);
        return it == words.end() ? english : it->second;
    }
};

} // namespace vt::core
