#ifndef VERDAD_READING_DATE_UTILS_H
#define VERDAD_READING_DATE_UTILS_H

#include "app/Translations.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>

namespace verdad {
namespace reading {

struct Date {
    int year = 0;
    int month = 0;
    int day = 0;

    bool valid() const {
        return year > 0 && month >= 1 && month <= 12 && day >= 1 && day <= 31;
    }
};

inline bool parseIsoDate(const std::string& text, Date& out) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
    try {
        out.year = std::stoi(text.substr(0, 4));
        out.month = std::stoi(text.substr(5, 2));
        out.day = std::stoi(text.substr(8, 2));
    } catch (...) {
        return false;
    }
    if (!out.valid()) return false;

    std::tm normalized{};
    normalized.tm_year = out.year - 1900;
    normalized.tm_mon = out.month - 1;
    normalized.tm_mday = out.day;
    normalized.tm_hour = 12;
    normalized.tm_isdst = -1;
    std::mktime(&normalized);
    return (normalized.tm_year + 1900) == out.year &&
           (normalized.tm_mon + 1) == out.month &&
           normalized.tm_mday == out.day;
}

inline std::string formatIsoDate(const Date& date) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d",
                  date.year, date.month, date.day);
    return std::string(buffer);
}

inline std::tm toTm(const Date& date) {
    std::tm value{};
    value.tm_year = date.year - 1900;
    value.tm_mon = date.month - 1;
    value.tm_mday = date.day;
    value.tm_hour = 12;
    value.tm_isdst = -1;
    return value;
}

inline Date fromTm(const std::tm& value) {
    return Date{value.tm_year + 1900, value.tm_mon + 1, value.tm_mday};
}

inline Date normalizeDate(const Date& date) {
    std::tm value = toTm(date);
    std::mktime(&value);
    return fromTm(value);
}

inline Date today() {
    std::time_t now = std::time(nullptr);
    std::tm localTime{};
#if defined(_WIN32)
    localtime_s(&localTime, &now);
#else
    localtime_r(&now, &localTime);
#endif
    return fromTm(localTime);
}

inline Date addDays(const Date& date, int deltaDays) {
    std::tm value = toTm(date);
    value.tm_mday += deltaDays;
    std::mktime(&value);
    return fromTm(value);
}

inline long long civilDayNumber(const Date& date) {
    int year = date.year;
    int month = date.month;
    int day = date.day;
    year -= month <= 2 ? 1 : 0;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(year - (era * 400));
    const unsigned doy = static_cast<unsigned>(
        ((153 * (month + (month > 2 ? -3 : 9))) + 2) / 5 + day - 1);
    const unsigned doe = yoe * 365 + (yoe / 4) - (yoe / 100) + doy;
    return static_cast<long long>(era) * 146097LL + static_cast<long long>(doe) - 719468LL;
}

inline int dayDifference(const Date& from, const Date& to) {
    return static_cast<int>(civilDayNumber(to) - civilDayNumber(from));
}

inline int dayDifference(const std::string& fromIso, const std::string& toIso) {
    Date from{};
    Date to{};
    if (!parseIsoDate(fromIso, from) || !parseIsoDate(toIso, to)) return 0;
    return dayDifference(from, to);
}

inline Date addMonths(const Date& date, int deltaMonths) {
    std::tm value = toTm(date);
    value.tm_mon += deltaMonths;
    value.tm_mday = 1;
    std::mktime(&value);
    return fromTm(value);
}

inline int daysInMonth(int year, int month) {
    Date first{year, month, 1};
    Date next = addMonths(first, 1);
    return addDays(next, -1).day;
}

inline int weekdaySundayFirst(const Date& date) {
    std::tm value = toTm(date);
    std::mktime(&value);
    return value.tm_wday;
}

inline bool sameDate(const Date& lhs, const Date& rhs) {
    return lhs.year == rhs.year && lhs.month == rhs.month && lhs.day == rhs.day;
}

inline int compareDates(const Date& lhs, const Date& rhs) {
    if (lhs.year != rhs.year) return lhs.year < rhs.year ? -1 : 1;
    if (lhs.month != rhs.month) return lhs.month < rhs.month ? -1 : 1;
    if (lhs.day != rhs.day) return lhs.day < rhs.day ? -1 : 1;
    return 0;
}

inline bool isIsoDateInRange(const std::string& text) {
    Date date;
    return parseIsoDate(text, date);
}

inline std::string monthName(int month) {
    static constexpr const char* kMonths[] = {
        trLater("January"), trLater("February"), trLater("March"), trLater("April"),
        trLater("May"), trLater("June"), trLater("July"), trLater("August"),
        trLater("September"), trLater("October"), trLater("November"), trLater("December")
    };
    if (month < 1 || month > 12) return "";
    return tr(kMonths[month - 1]);
}

/// "December 30"
inline std::string formatMonthAndDay(const Date& date) {
    return tr("{month} {day}",
              {{"month", monthName(date.month)}, {"day", std::to_string(date.day)}});
}

inline std::string formatLongDate(const Date& date) {
    std::string month = monthName(date.month);
    if (month.empty()) return formatIsoDate(date);
    return tr("{month} {day}, {year}", {{"month", month},
                                        {"day", std::to_string(date.day)},
                                        {"year", std::to_string(date.year)}});
}

inline std::string addEllipsis(const std::string& text, size_t limit) {
    if (text.size() <= limit) return text;
    size_t end = limit <= 3 ? limit : limit - 3;
    // Don't cut a letter in two.
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return text.substr(0, end) + (limit <= 3 ? "" : "...");
}

} // namespace reading
} // namespace verdad

#endif // VERDAD_READING_DATE_UTILS_H
