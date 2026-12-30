// Domain: taskflow
// @spec Concordia の C++ 化 (新しい役割に合わせて) / 3. 突き合わせ
// localeCompare と Date.parse の近似。説明は collation.hpp。
#include "taskflow/collation.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

#include <string>
#include <tuple>
#include <vector>

namespace concordia::taskflow {

namespace {

struct Weight {
	int group = 0;	//1 段目の大きな区分
	std::uint32_t primary = 0;	//区分の中の順
	int secondary = 0;	//大小・かなの種類・全角
};

std::vector<std::uint32_t> code_points(std::string_view text) {
	const auto units = lapilli::text::to_utf16(text);
	std::vector<std::uint32_t> out;
	for (std::size_t i = 0; i < units.size(); ++i) {
		const std::uint32_t unit = units[i];
		if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < units.size() && units[i + 1] >= 0xDC00 && units[i + 1] <= 0xDFFF) {
			out.push_back(0x10000 + ((unit - 0xD800) << 10) + (units[i + 1] - 0xDC00));
			++i;
		} else {
			out.push_back(unit);
		}
	}
	return out;
}

bool is_space(std::uint32_t c) {
	return c == 0x20 || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A)
		|| c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000 || c == 0xFEFF;
}

//ICU の root の ASCII の記号の順
constexpr std::string_view kAsciiSymbols = "_-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$";

Weight weight(std::uint32_t c) {
	int wide = 0;
	//全角の英数字・記号 (U+FF01〜U+FF5E) は半角と同じ 1 段目
	if (c >= 0xFF01 && c <= 0xFF5E) {
		c -= 0xFEE0;
		wide = 1;
	}
	if (c < 0x20 || (c >= 0x7F && c < 0xA0)) return {0, c, wide};
	if (is_space(c)) return {1, c, wide};
	if (c >= '0' && c <= '9') return {3, c - '0', wide};
	if (c >= 'a' && c <= 'z') return {4, c - 'a', wide * 2};
	if (c >= 'A' && c <= 'Z') return {4, c - 'A', 1 + wide * 2};
	if (c < 0x80) {
		const auto at = kAsciiSymbols.find(static_cast<char>(c));
		return {2, at == std::string_view::npos ? 0x100 + c : static_cast<std::uint32_t>(at), wide};
	}
	//CJK の記号と句読点・全角の残り・一般の句読点
	if ((c >= 0x3000 && c <= 0x303F) || (c >= 0x2010 && c <= 0x2BFF) || (c >= 0xFF00 && c <= 0xFFEF && !(c >= 0xFF66 && c <= 0xFF9F))) {
		return {2, 0x10000 + c, wide};
	}
	//ひらがな・カタカナ (カタカナはひらがなと同じ 1 段目)
	if (c >= 0x3041 && c <= 0x3096) return {6, c, 0};
	if (c >= 0x30A1 && c <= 0x30F6) return {6, c - 0x60, 1};
	if (c >= 0x3099 && c <= 0x30FF) return {6, c, 0};
	//漢字 (統合漢字・拡張 A・互換・拡張 B 以降)
	if ((c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF)) {
		return {7, c, 0};
	}
	return {5, c, 0};
}

} // namespace

int locale_compare(std::string_view a, std::string_view b) {
	if (a == b) return 0;
	const auto left = code_points(a);
	const auto right = code_points(b);
	std::vector<Weight> lw;
	std::vector<Weight> rw;
	for (const auto c : left) lw.push_back(weight(c));
	for (const auto c : right) rw.push_back(weight(c));
	//制御文字は ICU では無視される
	std::erase_if(lw, [](const Weight& w) { return w.group == 0; });
	std::erase_if(rw, [](const Weight& w) { return w.group == 0; });
	const auto level = [&](auto key) {
		const std::size_t n = std::min(lw.size(), rw.size());
		for (std::size_t i = 0; i < n; ++i) {
			const auto x = key(lw[i]);
			const auto y = key(rw[i]);
			if (x != y) return x < y ? -1 : 1;
		}
		if (lw.size() != rw.size()) return lw.size() < rw.size() ? -1 : 1;
		return 0;
	};
	if (const int first = level([](const Weight& w) { return std::make_tuple(w.group, w.primary); })) return first;
	if (const int second = level([](const Weight& w) { return w.secondary; })) return second;
	const std::size_t n = std::min(left.size(), right.size());
	for (std::size_t i = 0; i < n; ++i) {
		if (left[i] != right[i]) return left[i] < right[i] ? -1 : 1;
	}
	if (left.size() != right.size()) return left.size() < right.size() ? -1 : 1;
	return 0;
}

std::optional<std::int64_t> js_date_parse(std::string_view text) {
	if (const auto parsed = shared::parse_iso_ms(text)) return parsed;
	//日付だけ ("YYYY-MM-DD") は UTC の 0 時
	if (text.size() == 10 && text[4] == '-' && text[7] == '-') {
		return shared::parse_iso_ms(std::string(text) + "T00:00:00.000Z");
	}
	return std::nullopt;
}

} // namespace concordia::taskflow
