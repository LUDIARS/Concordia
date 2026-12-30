// Domain: gen5-flow
#include "gen5/review.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>


namespace concordia::gen5 {

namespace {

//text.trim() の先頭行 (\r?\n で切る)
std::string first_line(std::string_view text) {
	const std::string trimmed = lapilli::text::js_trim(text);
	const auto nl = trimmed.find('\n');
	std::string line = nl == std::string::npos ? trimmed : trimmed.substr(0, nl);
	if (nl != std::string::npos && !line.empty() && line.back() == '\r') line.pop_back();
	return line;
}

//JS の \S+ (空白以外の並び) を UTF-8 のバイトで近似する。書式の中の <repo>#<n> は ASCII なので十分
bool is_js_space_byte_start(std::string_view s, std::size_t i, std::size_t& len) {
	const unsigned char c = static_cast<unsigned char>(s[i]);
	if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') {
		len = 1;
		return true;
	}
	const std::string_view rest = s.substr(i);
	for (std::string_view space : {"\xC2\xA0", "\xE3\x80\x80", "\xEF\xBB\xBF", "\xE2\x80\xA8", "\xE2\x80\xA9", "\xE1\x9A\x80", "\xE2\x80\xAF", "\xE2\x81\x9F"}) {
		if (rest.substr(0, space.size()) == space) {
			len = space.size();
			return true;
		}
	}
	//U+2000〜U+200A
	if (rest.size() >= 3 && c == 0xE2 && static_cast<unsigned char>(rest[1]) == 0x80 && static_cast<unsigned char>(rest[2]) <= 0x8A) {
		len = 3;
		return true;
	}
	return false;
}

//"<前置き><repo>#<digits><後置き>" にちょうど合うか。repo は空白を含まない 1 文字以上、digits は 1 桁以上
bool match_ref(std::string_view line, std::string_view head, std::string_view tail) {
	if (line.size() < head.size() + tail.size() + 3) return false;
	if (line.substr(0, head.size()) != head || line.substr(line.size() - tail.size()) != tail) return false;
	const std::string_view mid = line.substr(head.size(), line.size() - head.size() - tail.size());
	const auto hash = mid.rfind('#');
	if (hash == std::string_view::npos || hash == 0 || hash + 1 >= mid.size()) return false;
	for (std::size_t i = hash + 1; i < mid.size(); ++i) {
		if (mid[i] < '0' || mid[i] > '9') return false;
	}
	for (std::size_t i = 0; i < hash;) {
		std::size_t len = 0;
		if (is_js_space_byte_start(mid, i, len)) return false;
		++i;
	}
	return true;
}

} // namespace

std::optional<RevisorTerminalKind> revisor_terminal_kind(std::optional<std::string_view> source, std::string_view text) {
	if (!source || *source != "revisor") return std::nullopt;
	const std::string line = first_line(text);
	if (match_ref(line, "✅ Revisor レビュー完了: ", " は Test OK で自動マージされました。")) return RevisorTerminalKind::Merged;
	if (match_ref(line, "⚠️ Revisor バイパスマージ: ", "")) return RevisorTerminalKind::BypassMerged;
	if (match_ref(line, "⚠️ Revisor レビュー失敗: ", " は審査を完了できませんでした。")) return RevisorTerminalKind::Failed;
	if (match_ref(line, "🔴 Revisor レビュー完了: ", " はマージできません。")) return RevisorTerminalKind::ActionRequired;
	return std::nullopt;
}

std::optional<ReviewVerdict> read_review_verdict(std::optional<std::string_view> source, std::string_view text) {
	const auto kind = revisor_terminal_kind(source, text);
	if (!kind) return std::nullopt;
	ReviewVerdict verdict;
	verdict.kind = *kind;
	verdict.headline = first_line(text);
	//TS: /:\s(\S+)#(\d+)\s/ 。終局の書式に合った先頭行では ": " の後が <repo>#<n> 。
	const auto colon = verdict.headline.find(": ");
	if (colon == std::string::npos) return std::nullopt;
	const std::size_t from = colon + 2;
	//審査を通さないマージの行は番号で終わる
	const auto space = std::min(verdict.headline.find(' ', from), verdict.headline.size());
	const std::string ref = verdict.headline.substr(from, space - from);
	const auto hash = ref.rfind('#');
	if (hash == std::string::npos || hash == 0 || hash + 1 >= ref.size() || ref.size() - hash - 1 > 15) return std::nullopt;
	verdict.repository = ref.substr(0, hash);
	verdict.number = shared::require_integer<long long>(ref.substr(hash + 1));
	return verdict;
}

std::string review_verdict_summary(const ReviewVerdict& verdict) {
	const auto label = [&verdict]() -> std::string {
		switch (verdict.kind) {
		case RevisorTerminalKind::Merged: return "Test OK で自動マージ";
		case RevisorTerminalKind::BypassMerged: return "審査を通さずにマージ (後から審査が要る)";
		case RevisorTerminalKind::Failed: return "審査を完了できず";
		case RevisorTerminalKind::ActionRequired: return "マージ不可 (要対応)";
		}
		return "";
	}();
	return verdict.repository + "#" + std::to_string(verdict.number) + ": " + label;
}

} // namespace concordia::gen5
