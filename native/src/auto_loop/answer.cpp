// Domain: auto-loop
#include "auto_loop/answer.hpp"

#include "shared/unicode.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <optional>
#include <string>

namespace concordia::auto_loop {

using lapilli::text::js_trim;

namespace {

std::string folded(std::string_view text) { return shared::unicode_lower(shared::nfkc(text)); }

bool is_word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

bool has_word(const std::string& text, std::string_view phrase) {
	for (auto at = text.find(phrase); at != std::string::npos; at = text.find(phrase, at + 1)) {
		const auto end = at + phrase.size();
		if ((at == 0 || !is_word_char(text[at - 1])) && (end == text.size() || !is_word_char(text[end]))) return true;
	}
	return false;
}

bool contains_any(const std::string& text, std::initializer_list<std::string_view> parts) {
	return std::any_of(parts.begin(), parts.end(), [&](std::string_view part) { return text.find(part) != std::string::npos; });
}

bool is_one_of(const std::string& text, std::initializer_list<std::string_view> words) { return std::find(words.begin(), words.end(), text) != words.end(); }

std::string without_ending(std::string text) {
	while (!text.empty()) {
		const auto before = text.size();
		for (const std::string_view mark : {"。", "!", "."}) {
			if (text.ends_with(mark)) text.resize(text.size() - mark.size());
		}
		text = js_trim(text);
		if (text.size() == before) break;
	}
	return text;
}

//頭の言葉と、区切りの後ろの文。区切りが無ければ nullopt (「承認しない」を「承認」と読まない)
struct Split {
	std::string head;
	std::string rest;
};
std::optional<Split> split_head(const std::string& text) {
	static constexpr std::array<std::string_view, 9> kSeparators = {":", "、", ",", "。", ".", "\n", " ", "(", "!"};
	auto best = std::string::npos;
	std::size_t width = 0;
	for (const auto separator : kSeparators) {
		if (const auto at = text.find(separator); at < best) {
			best = at;
			width = separator.size();
		}
	}
	if (best == std::string::npos || best == 0) return std::nullopt;
	return Split{js_trim(std::string_view(text).substr(0, best)), js_trim(std::string_view(text).substr(best + width))};
}

bool says_yes(const std::string& word) {
	return is_one_of(word, {"承認", "承認する", "承認します", "承認です", "許可", "許可する", "許可します", "ok", "okay", "okです", "はい", "yes", "approve", "approved", "進めて", "進めてください",
							   "進めてよい", "進めて良い", "進めていい", "進めてok", "やって", "やってください", "やってよい", "いいよ", "よい", "良い"});
}
bool says_no(const std::string& word) {
	return is_one_of(word, {"断る", "断ります", "却下", "却下する", "却下します", "見送り", "見送る", "見送ります", "やらない", "やらないで", "やめて", "やめる", "やめてください", "中止", "中止する", "だめ", "ダメ", "駄目",
							   "いいえ", "no", "reject", "rejected", "decline", "declined", "承認しない", "承認しません", "許可しない", "許可しません", "不承認", "不許可"});
}
bool hesitates(const std::string& text) {
	return contains_any(text, {"?", "かも", "かな", "迷", "分からな", "わからな", "未定", "保留", "待って", "却下", "見送", "撤回", "取り消"}) ||
		   is_one_of(without_ending(text), {"しない", "しません", "できない", "できません", "ではない", "じゃない", "するな", "でも", "ただ", "ただし", "けど"});
}

//肯定で始まっていても、後ろの初めの句が断りなら承認と読まない (「はい、やめてください」「承認しないで」)
bool turns_down(const std::string& rest) {
	std::string_view text = rest;
	while (!text.empty() && (text.front() == '(' || text.front() == ' ')) text.remove_prefix(1);
	const std::string body(text);
	static constexpr std::array<std::string_view, 18> kStarts = {"やめ", "やら", "止め", "中止", "断", "だめ", "ダメ", "駄目", "不要", "いいえ", "しない", "しません", "するな", "却下", "見送", "取り消", "許可しな", "承認しな"};
	if (std::any_of(kStarts.begin(), kStarts.end(), [&](std::string_view word) { return body.starts_with(word); })) return true;
	const auto first = split_head(body);
	if (says_no(without_ending(first ? first->head : body))) return true;
	for (const std::string_view word : {"no", "not", "don't", "do not", "dont", "never", "reject", "stop", "cancel", "but"}) {
		if (body.starts_with(word) && (body.size() == word.size() || !is_word_char(body[word.size()]))) return true;
	}
	return has_word(body, "do not proceed") || has_word(body, "don't proceed");
}

} // namespace

Decision read_answer(std::string_view raw) {
	const auto text = without_ending(js_trim(folded(raw)));
	if (says_yes(text)) return Decision::Approve;
	if (says_no(text)) return Decision::Decline;
	const auto parts = split_head(text);
	if (!parts) return Decision::Unclear;
	//"no problem" のような文は断りと読まない
	if (parts->head == "no") return Decision::Unclear;
	if (says_no(parts->head)) return contains_any(parts->rest, {"承認", "ok", "進めて", "?"}) ? Decision::Unclear : Decision::Decline;
	const bool conditional = is_one_of(parts->head, {"条件付き", "条件つき", "条件付き承認", "条件付きで承認", "条件つきで承認"});
	if (!conditional && !says_yes(parts->head)) return Decision::Unclear;
	if (parts->rest.empty()) return conditional ? Decision::Unclear : Decision::Approve;
	return hesitates(parts->rest) || turns_down(parts->rest) ? Decision::Unclear : Decision::Approve;
}

} // namespace concordia::auto_loop
