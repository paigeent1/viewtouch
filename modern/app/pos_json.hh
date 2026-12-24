#pragma once
#ifdef Q_MOC_RUN
#define _GLIBCXX_CONCEPT 1
#define _GLIBCXX_RANGES 1
#define __cpp_lib_concepts 0
#endif


#include "core/check.hh"
#include "core/contest.hh"
#include "core/customer.hh"
#include "core/employee.hh"
#include "core/inventory.hh"
#include "core/day.hh"
#include "core/menu.hh"
#include "core/report.hh"
#include "core/settings.hh"
#include "core/transfer.hh"
#include "core/receiving.hh"
#include "core/waitlist.hh"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <optional>
#include <vector>

// JSON (de)serialization for the POS domain. The core stays free of Qt; this
// is the boundary where it meets storage and seed files.
//
// Money in stored checks is integer cents. Human-edited files (menu,
// settings) use decimal amounts ("price": 12.50, "food": 8.25 percent) and
// are converted with exact rounding.
namespace vt::app {

inline constexpr int PosSchemaVersion = 1;

QJsonObject toJson(const core::Check &check);
QJsonObject toJson(const core::Refund &refund);
core::Refund refundFromJson(const QJsonObject &o);
QJsonObject toJson(const core::Change &change);
// The bar's draft lines and kegs, kept in the settings ("bar").
QJsonObject barSettingsToJson(const core::PosSettings &s);
void barSettingsFromJson(const QJsonObject &o, core::PosSettings &s);
// A buydown / promotion definition (core/buydown.hh): in the settings and in an export file.
QJsonObject toJson(const core::Buydown &b);
core::Buydown buydownFromJson(const QJsonObject &o);
// A system discount definition (core/system_discount.hh): in the settings and in an import file.
QJsonObject toJson(const core::SystemDiscount &d);
core::SystemDiscount systemDiscountFromJson(const QJsonObject &o);
QJsonObject toJson(const core::StockCount &count);
core::StockCount stockCountFromJson(const QJsonObject &o);
QJsonObject toJson(const core::Waste &waste);
QJsonObject toJson(const core::Problem &problem);
core::Problem problemFromJson(const QJsonObject &o);
core::Waste wasteFromJson(const QJsonObject &o);
// Inventory transfers (defined in pos_transfers.cpp).
QJsonObject toJson(const core::xfer::Transfer &t);
core::xfer::Transfer transferFromJson(const QJsonObject &o);
// Retail receiving (defined in pos_receiving.cpp).
QJsonObject toJson(const core::recv::Receipt &r);
core::recv::Receipt retailReceiptFromJson(const QJsonObject &o);
QJsonObject toJson(const core::recv::VendorItem &v);
core::recv::VendorItem vendorItemFromJson(const QJsonObject &o);
core::Change changeFromJson(const QJsonObject &o);
std::optional<core::Check> checkFromJson(const QJsonObject &o);

QJsonObject toJson(const core::MenuItem &item);
// A cigar's length as typed: "6.125", "6 1/8", "6-1/8", "6⅛", or the price book's "6+" (an eighth);
// in inches, to the nearest 1/16. -1: not a length. "" is 0 (none).
double cigarLengthFrom(QString text);
// As shown and printed: 6.125 -> "6 1/8", 7 -> "7", 0 -> "".
QString cigarLengthText(double inches);
core::MenuItem menuItemFromJson(const QJsonObject &o);
std::vector<core::MenuItem> menuFromJson(const QJsonArray &a);

// Seed files may carry a plain "pin"; it is hashed here and never kept.
QJsonObject toJson(const core::Employee &e);
core::Employee employeeFromJson(const QJsonObject &o);
std::vector<core::Employee> employeesFromJson(const QJsonArray &a);

QJsonObject toJson(const core::TimePunch &p);
core::TimePunch punchFromJson(const QJsonObject &o);

QJsonObject toJson(const core::Report &r);
core::Report reportFromJson(const QJsonObject &o);

QJsonObject toJson(const core::DrawerSession &d);
core::DrawerSession drawerFromJson(const QJsonObject &o);

QJsonObject toJson(const core::PrinterConfig &p);
core::PrinterConfig printerFromJson(const QJsonObject &o);

QJsonObject toJson(const core::ContestEntry &e);
core::ContestEntry contestEntryFromJson(const QJsonObject &o);
QJsonObject toJson(const core::CustomerRecord &c);
core::CustomerRecord customerFromJson(const QJsonObject &o);
QJsonObject toJson(const core::GiftCard &g);
core::GiftCard giftCardFromJson(const QJsonObject &o);

QJsonObject toJson(const core::Shift &s);
core::Shift shiftFromJson(const QJsonObject &o);
QJsonObject toJson(const core::Delivery &d);
core::Delivery deliveryFromJson(const QJsonObject &o);

QJsonObject toJson(const core::Ingredient &i);
core::Ingredient ingredientFromJson(const QJsonObject &o);
std::vector<core::Ingredient> ingredientsFromJson(const QJsonArray &a);

QJsonObject toJson(const core::Party &p);
core::Party partyFromJson(const QJsonObject &o);

QJsonObject toJson(const core::PosSettings &s);
core::PosSettings settingsFromJson(const QJsonObject &o);

QJsonArray modifierGroupsToJson(const std::vector<core::ModifierGroup> &groups);
std::vector<core::ModifierGroup> modifierGroupsFromJson(const QJsonArray &a);

// "HH:MM" <-> minutes after midnight; clockMinutes gives -1 for bad text.
QString clockText(int minutes);
int clockMinutes(const QString &text);   // "16:30" or "4:30 PM" -> 990; -1 if neither
QString clockText12(int minutes);         // 990 -> "4:30 PM" (on screens; stored as clockText)
// A date and time typed in a field: "2026-10-09 7:30 PM" (or 19:30) -> epoch
// ms, 0 if it isn't one; and back, for the field.
std::int64_t dateTimeMs(const QString &text);
QString dateTimeField(std::int64_t ms);

// Salted SHA-256 of a PIN, hex encoded.
std::string hashPin(const QString &pin, const std::string &salt);
// A picture a page, a menu item or the screens may show: the store's
// pictures (store:..., logo:), the app's own (qrc:, :/), or a picture file
// on the store's computer by its full path. Not a web address (every screen
// and kiosk would fetch it) or any other file.
bool isPictureRef(const QString &ref);
// The bytes are a picture (or a font, or an animation) the screens can show.
bool looksLikePicture(const QByteArray &data);
// A Stripe id, safe in a path: "pi_3Mtw..." (letters, digits, "_" after the prefix).
bool isStripeId(const QString &id, QStringView prefix = u"pi_");
// Two hashes the same, taking as long whatever they hold.
bool sameHash(const std::string &a, const std::string &b);
std::string newSalt();

// "12.50" -> 1250 cents; percent 8.25 -> 82500 ppm. Exact for inputs with
// at most 2 (money) / 4 (percent) decimals.
std::int64_t centsFromDecimal(double value);
std::int64_t ppmFromPercent(double percent);
double decimalFromCents(std::int64_t cents);
double percentFromPpm(std::int64_t ppm);

QString qs(const std::string &s);
std::string ss(const QString &s);

} // namespace vt::app
