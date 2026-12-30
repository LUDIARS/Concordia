// Domain: persistence
#include "shared/iso_time.hpp"

#include <chrono>
#include <cstdio>

namespace concordia::shared {

namespace {

//1970-01-01 からの日数 (proleptic Gregorian)
std::int64_t days_from_civil(std::int64_t y, unsigned m, unsigned d) {
	y -= m <= 2 ? 1 : 0;
	const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
	const unsigned yoe = static_cast<unsigned>(y - era * 400);
	const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void civil_from_days(std::int64_t z, std::int64_t& y, unsigned& m, unsigned& d) {
	z += 719468;
	const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const unsigned doe = static_cast<unsigned>(z - era * 146097);
	const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = static_cast<std::int64_t>(yoe) + era * 400;
	const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const unsigned mp = (5 * doy + 2) / 153;
	d = doy - (153 * mp + 2) / 5 + 1;
	m = mp < 10 ? mp + 3 : mp - 9;
	y += m <= 2 ? 1 : 0;
}

bool is_leap(std::int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

unsigned days_in_month(std::int64_t y, unsigned m) {
	static const unsigned table[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return m == 2 && is_leap(y) ? 29 : table[m - 1];
}

//text[pos..pos+count) を数字として読む
bool read_digits(std::string_view text, std::size_t pos, std::size_t count, unsigned& out) {
	if (pos + count > text.size()) return false;
	unsigned value = 0;
	for (std::size_t i = 0; i < count; ++i) {
		const char c = text[pos + i];
		if (c < '0' || c > '9') return false;
		value = value * 10 + static_cast<unsigned>(c - '0');
	}
	out = value;
	return true;
}

} // namespace

std::optional<std::int64_t> parse_iso_ms(std::string_view text) {
	unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
	if (!read_digits(text, 0, 4, year) || text.size() < 20) return std::nullopt;
	if (text[4] != '-' || !read_digits(text, 5, 2, month) || text[7] != '-' || !read_digits(text, 8, 2, day)) return std::nullopt;
	if (text[10] != 'T' && text[10] != 't') return std::nullopt;
	if (!read_digits(text, 11, 2, hour) || text[13] != ':' || !read_digits(text, 14, 2, minute) || text[16] != ':' ||
		!read_digits(text, 17, 2, second)) {
		return std::nullopt;
	}
	if (month < 1 || month > 12 || day < 1 || day > days_in_month(year, month) || hour > 23 || minute > 59 || second > 59) {
		return std::nullopt;
	}
	std::size_t pos = 19;
	std::int64_t millis = 0;
	if (pos < text.size() && text[pos] == '.') {
		++pos;
		std::size_t digits = 0;
		while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
			if (digits < 3) millis = millis * 10 + (text[pos] - '0');
			++digits;
			++pos;
		}
		if (digits == 0) return std::nullopt;
		for (std::size_t i = digits; i < 3; ++i) millis *= 10;
	}
	if (pos >= text.size()) return std::nullopt;
	std::int64_t offset_minutes = 0;
	if (text[pos] == 'Z' || text[pos] == 'z') {
		++pos;
	} else if (text[pos] == '+' || text[pos] == '-') {
		const int sign = text[pos] == '-' ? -1 : 1;
		unsigned oh = 0, om = 0;
		if (!read_digits(text, pos + 1, 2, oh) || pos + 3 >= text.size() || text[pos + 3] != ':' || !read_digits(text, pos + 4, 2, om)) {
			return std::nullopt;
		}
		if (oh > 23 || om > 59) return std::nullopt;
		offset_minutes = sign * static_cast<std::int64_t>(oh * 60 + om);
		pos += 6;
	} else {
		return std::nullopt;
	}
	if (pos != text.size()) return std::nullopt;
	const std::int64_t days = days_from_civil(year, month, day);
	const std::int64_t seconds = days * 86400 + hour * 3600 + minute * 60 + second - offset_minutes * 60;
	return seconds * 1000 + millis;
}

std::string format_iso_ms(std::int64_t epoch_ms) {
	std::int64_t days = epoch_ms / 86400000;
	std::int64_t rest = epoch_ms % 86400000;
	if (rest < 0) {
		rest += 86400000;
		--days;
	}
	std::int64_t y = 0;
	unsigned m = 0, d = 0;
	civil_from_days(days, y, m, d);
	const auto h = static_cast<int>(rest / 3600000);
	const auto mi = static_cast<int>(rest / 60000 % 60);
	const auto s = static_cast<int>(rest / 1000 % 60);
	const auto ms = static_cast<int>(rest % 1000);
	char buffer[40];
	std::snprintf(buffer, sizeof buffer, "%04lld-%02u-%02uT%02d:%02d:%02d.%03dZ", static_cast<long long>(y), m, d, h, mi, s, ms);
	return buffer;
}

std::int64_t now_ms() {
	using namespace std::chrono;
	return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

} // namespace concordia::shared
