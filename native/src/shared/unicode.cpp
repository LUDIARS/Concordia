// Domain: persistence
// @spec Concordia の C++ 化 (新しい役割に合わせて) / 3. 突き合わせ
#include "shared/unicode.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>

namespace concordia::shared {

namespace {

struct Mapping {
	char32_t from;
	std::uint16_t offset;
	std::uint8_t length;
};
struct MarkRun {
	char32_t first;
	char32_t last;
	std::uint8_t order;	//結合クラスの大小だけを表す番号 (0 は並べ替えない字)
};
struct Range {
	char32_t first;
	char32_t last;
};
struct Composition {
	char32_t first;
	char32_t second;
	char32_t composed;
};

#include "shared/unicode_tables.inc"

constexpr char32_t kHangulBase = 0xAC00;
constexpr char32_t kLeadBase = 0x1100;
constexpr char32_t kVowelBase = 0x1161;
constexpr char32_t kTailBase = 0x11A7;
constexpr char32_t kLeadCount = 19;
constexpr char32_t kVowelCount = 21;
constexpr char32_t kTailCount = 28;
constexpr char32_t kHangulCount = kLeadCount * kVowelCount * kTailCount;

template <std::size_t N>
const Mapping* find_mapping(const Mapping (&table)[N], char32_t c) {
	const auto it = std::lower_bound(std::begin(table), std::end(table), c, [](const Mapping& m, char32_t value) { return m.from < value; });
	return it != std::end(table) && it->from == c ? it : nullptr;
}

std::uint8_t mark_order(char32_t c) {
	const auto it = std::lower_bound(std::begin(kMarks), std::end(kMarks), c, [](const MarkRun& run, char32_t value) { return run.last < value; });
	return it != std::end(kMarks) && it->first <= c ? it->order : 0;
}

void append_decomposed(std::u32string& out, char32_t c) {
	if (c >= kHangulBase && c < kHangulBase + kHangulCount) {
		const auto index = c - kHangulBase;
		out += kLeadBase + index / (kVowelCount * kTailCount);
		out += kVowelBase + index % (kVowelCount * kTailCount) / kTailCount;
		if (const auto tail = index % kTailCount; tail != 0) out += kTailBase + tail;
		return;
	}
	if (const auto* m = find_mapping(kDecomposition, c)) out.append(kDecompositionPool + m->offset, m->length);
	else out += c;
}

std::optional<char32_t> compose(char32_t a, char32_t b) {
	if (a >= kLeadBase && a < kLeadBase + kLeadCount && b >= kVowelBase && b < kVowelBase + kVowelCount) {
		return kHangulBase + ((a - kLeadBase) * kVowelCount + (b - kVowelBase)) * kTailCount;
	}
	if (a >= kHangulBase && a < kHangulBase + kHangulCount && (a - kHangulBase) % kTailCount == 0 && b > kTailBase && b < kTailBase + kTailCount) return a + (b - kTailBase);
	const auto it = std::lower_bound(std::begin(kCompositions), std::end(kCompositions), std::pair(a, b),
		[](const Composition& c, const std::pair<char32_t, char32_t>& value) { return std::pair(c.first, c.second) < value; });
	if (it == std::end(kCompositions) || it->first != a || it->second != b) return std::nullopt;
	return it->composed;
}

//大小のある字か (語末のシグマの判定用の近似: 小文字化で変わる字と、ギリシャ・ラテン・キリルの小文字)
bool is_cased(char32_t c) {
	if ((c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z')) return true;
	return c >= 0x80 && (find_mapping(kLower, c) != nullptr || (c >= 0xDF && c <= 0x24F) || (c >= 0x3AC && c <= 0x3CE) || (c >= 0x430 && c <= 0x481));
}

} // namespace

std::u32string to_code_points(std::string_view text) {
	std::u32string out;
	out.reserve(text.size());
	for (std::size_t i = 0; i < text.size();) {
		const auto lead = static_cast<unsigned char>(text[i]);
		const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
		char32_t c = length == 1 ? lead : lead & (0x7F >> length);
		for (std::size_t k = 1; k < length && i + k < text.size(); ++k) c = (c << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
		out += c;
		i += length;
	}
	return out;
}

std::string from_code_points(std::u32string_view text) {
	std::string out;
	out.reserve(text.size());
	const auto tail = [&out](char32_t c, int shift) { out += static_cast<char>(0x80 | ((c >> shift) & 0x3F)); };
	for (const char32_t c : text) {
		if (c < 0x80) {
			out += static_cast<char>(c);
		} else if (c < 0x800) {
			out += static_cast<char>(0xC0 | (c >> 6));
			tail(c, 0);
		} else if (c < 0x10000) {
			out += static_cast<char>(0xE0 | (c >> 12));
			tail(c, 6);
			tail(c, 0);
		} else {
			out += static_cast<char>(0xF0 | (c >> 18));
			tail(c, 12);
			tail(c, 6);
			tail(c, 0);
		}
	}
	return out;
}

std::string nfkc(std::string_view text) {
	if (std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; })) return std::string(text);
	std::u32string split;
	for (const char32_t c : to_code_points(text)) append_decomposed(split, c);
	//結合する字の並びを、結合クラスの小さい順に (同じなら元の順のまま)
	for (std::size_t i = 0; i < split.size();) {
		if (mark_order(split[i]) == 0) {
			++i;
			continue;
		}
		auto end = i;
		while (end < split.size() && mark_order(split[end]) != 0) ++end;
		std::stable_sort(split.begin() + static_cast<std::ptrdiff_t>(i), split.begin() + static_cast<std::ptrdiff_t>(end),
			[](char32_t a, char32_t b) { return mark_order(a) < mark_order(b); });
		i = end;
	}
	std::u32string out;
	std::optional<std::size_t> starter;	//合成の相手になる、直前の基底の字
	std::uint8_t last_order = 0;
	for (const char32_t c : split) {
		const auto order = mark_order(c);
		const bool adjacent = starter && *starter + 1 == out.size();
		if (starter && (adjacent || (last_order != 0 && last_order < order))) {
			if (const auto composed = compose(out[*starter], c)) {
				out[*starter] = *composed;
				continue;
			}
		}
		if (order == 0) starter = out.size();
		last_order = order;
		out += c;
	}
	return from_code_points(out);
}

bool is_punctuation_or_symbol(char32_t c) {
	const auto it = std::upper_bound(std::begin(kSigns), std::end(kSigns), c, [](char32_t value, const Range& range) { return value < range.first; });
	return it != std::begin(kSigns) && c <= std::prev(it)->last;
}

std::string unicode_lower(std::string_view text) {
	const auto input = to_code_points(text);
	std::u32string out;
	for (std::size_t i = 0; i < input.size(); ++i) {
		const auto c = input[i];
		if (c < 0x80) {
			out += c >= U'A' && c <= U'Z' ? c + 32 : c;
		} else if (c == 0x3A3) {
			const bool final_sigma = i > 0 && is_cased(input[i - 1]) && (i + 1 == input.size() || !is_cased(input[i + 1]));
			out += final_sigma ? 0x3C2 : 0x3C3;
		} else if (const auto* m = find_mapping(kLower, c)) {
			out.append(kLowerPool + m->offset, m->length);
		} else {
			out += c;
		}
	}
	return from_code_points(out);
}

} // namespace concordia::shared
