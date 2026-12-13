// SPDX-License-Identifier: GPL-3.0-or-later
//
// A manufacturer's coupon barcode: the GS1 North American coupon code (AI 8110), printed as a GS1 DataBar
// Expanded (Stacked) barcode. A USB scanner types it as digits starting "8110" (some send "]e0" first;
// a group separator may stand for FNC1). Owner 2026-12-13: scan a coupon for its value and dates.
//
//   8110  company prefix VLI (0-6: 6-12 digits) + prefix   offer code (6)
//         save value VLI (1-5) + value (cents)              purchase requirement VLI (1-5) + value
//         requirement code (1)                              family code (3)
//   then optional fields, each led by its number:
//         1 second purchase: rules code (1), req VLI+value, req code (1), family (3), prefix VLI (0-6, 9 = the
//           primary's) + prefix
//         2 third purchase: req VLI+value, req code (1), family (3), prefix VLI (0-6, 9) + prefix
//         3 expiration date YYMMDD      4 start date YYMMDD
//         5 serial number: VLI (0-9: 6-15 digits) + serial
//         6 retailer: VLI (1-7: 7-13 digits) + its GS1 company prefix or GLN
//         9 save value code (1), applies to which item (1), store coupon (1), don't multiply (1)
//
// Example (owner's PM USA coupon, "$2.00 OFF A PACK ANY STYLE MARLBORO", expiration only printed):
//   8110 1 0028200 148508 3 200 1 1 0 121 5 9 328820109567878
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace vt::core {

struct MfrCoupon {
    std::string companyPrefix;      // the maker's GS1 company prefix ("0028200": Philip Morris USA)
    std::string offerCode;          // 6 digits
    std::int64_t saveValue = 0;     // cents (or, by saveValueCode, a free item's most / a percent)
    std::int64_t purchaseRequirement = 0;
    int requirementCode = 0;        // 0 units, 1 cash value of the items, 2 cash value of the sale, ...
    std::string familyCode;         // 3 digits ("000": any of the maker's products)
    int saveValueCode = 0;          // field 9: 0 cents off (default), 1 free item, 2 multiple buy, 5 % off, 6 off the sale
    bool storeCoupon = false;       // field 9: a store's own coupon in this format
    bool dontMultiply = false;      // field 9
    std::string expires;            // "YYYYMMDD" or empty (not in the barcode: only printed)
    std::string starts;             // "YYYYMMDD" or empty
    std::string serial;             // empty if none
    std::string retailer;           // empty: any retailer
    bool hasMorePurchases = false;  // fields 1/2: more than one product needed (not checked here)

    // Cents off the sale, when that's what it is (codes 0 and 6).
    bool centsOff() const { return saveValueCode == 0 || saveValueCode == 6; }
    // An id for the scan data and for "this coupon was already taken": prefix + offer (+ serial).
    std::string key() const { return companyPrefix + "-" + offerCode + (serial.empty() ? std::string() : "-" + serial); }
};

namespace mfr_coupon_detail {

struct Reader {
    std::string_view s;
    std::size_t at = 0;
    bool ok = true;
    bool done() const { return at >= s.size(); }
    std::string take(std::size_t n)
    {
        if (!ok || at + n > s.size()) {
            ok = false;
            return {};
        }
        std::string r(s.substr(at, n));
        at += n;
        return r;
    }
    int digit()
    {
        const std::string d = take(1);
        return ok ? d[0] - '0' : -1;
    }
    std::int64_t number(std::size_t n)
    {
        const std::string d = take(n);
        std::int64_t v = 0;
        for (char c : d)
            v = v * 10 + (c - '0');
        return v;
    }
    // A VLI giving lengths base..base+max (an out-of-range VLI: not a coupon).
    std::string vli(int base, int maxVli, int minVli = 0)
    {
        const int v = digit();
        if (!ok || v < minVli || v > maxVli) {
            ok = false;
            return {};
        }
        return take(std::size_t(base + v));
    }
};

inline std::string date8(const std::string &yymmdd)
{
    if (yymmdd.size() != 6)
        return {};
    const int mm = std::stoi(yymmdd.substr(2, 2)), dd = std::stoi(yymmdd.substr(4, 2));
    if (mm < 1 || mm > 12 || dd < 1 || dd > 31)
        return {};
    return "20" + yymmdd;
}

} // namespace mfr_coupon_detail

// The coupon in a scanned code, or nothing when it isn't one (or doesn't read whole).
inline std::optional<MfrCoupon> parseMfrCoupon(std::string_view code)
{
    using mfr_coupon_detail::Reader;
    std::string digits;
    std::string_view c = code;
    if (c.starts_with("]e0") || c.starts_with("]E0"))
        c.remove_prefix(3);
    for (char ch : c) {
        if (ch >= '0' && ch <= '9')
            digits += ch;
        else if (ch == '\x1d' || ch == ' ')
            continue;   // FNC1 / group separator
        else
            return std::nullopt;
    }
    if (!digits.starts_with("8110") || digits.size() < 4 + 1 + 6 + 6 + 2 + 2 + 1 + 3)
        return std::nullopt;
    Reader r{std::string_view(digits), 4};
    MfrCoupon m;
    m.companyPrefix = r.vli(6, 6);
    m.offerCode = r.take(6);
    {
        const std::string v = r.vli(0, 5, 1);
        m.saveValue = r.ok ? std::stoll(v) : 0;
    }
    {
        const std::string v = r.vli(0, 5, 1);
        m.purchaseRequirement = r.ok ? std::stoll(v) : 0;
    }
    m.requirementCode = r.digit();
    m.familyCode = r.take(3);
    while (r.ok && !r.done()) {
        switch (r.digit()) {
        case 1:   // second purchase
            m.hasMorePurchases = true;
            r.digit();            // rules code
            r.vli(0, 5, 1);       // requirement
            r.digit();            // requirement code
            r.take(3);            // family
            if (const int v = r.digit(); v == 9) {
            } else if (v >= 0 && v <= 6) {
                r.take(std::size_t(6 + v));
            } else {
                r.ok = false;
            }
            break;
        case 2:   // third purchase
            m.hasMorePurchases = true;
            r.vli(0, 5, 1);
            r.digit();
            r.take(3);
            if (const int v = r.digit(); v == 9) {
            } else if (v >= 0 && v <= 6) {
                r.take(std::size_t(6 + v));
            } else {
                r.ok = false;
            }
            break;
        case 3: m.expires = mfr_coupon_detail::date8(r.take(6)); if (m.expires.empty()) r.ok = false; break;
        case 4: m.starts = mfr_coupon_detail::date8(r.take(6)); if (m.starts.empty()) r.ok = false; break;
        case 5: m.serial = r.vli(6, 9); break;
        case 6: m.retailer = r.vli(6, 7, 1); break;
        case 9:
            m.saveValueCode = r.digit();
            r.digit();   // which item it applies to
            m.storeCoupon = r.digit() == 1;
            m.dontMultiply = r.digit() == 1;
            break;
        default: r.ok = false; break;
        }
    }
    if (!r.ok || m.companyPrefix.empty() || m.offerCode.size() != 6 || m.familyCode.size() != 3)
        return std::nullopt;
    return m;
}

} // namespace vt::core
