// Domain: governance
// @spec PR キュー (PR Queue) / 2. データモデル — `pr_records` (schema v16)
// PR の一覧の入力の正規化 (TS 版 src/pr/normalize.ts の写し)。説明は normalize.hpp。
#include "pr/normalize.hpp"

namespace concordia::pr {

namespace {

bool word_char(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

bool all_word(std::string_view part) {
	if (part.empty()) return false;
	for (const char c : part) {
		if (!word_char(c)) return false;
	}
	return true;
}

} // namespace

bool is_owner_repo(std::string_view text) {
	const auto slash = text.find('/');
	if (slash == std::string_view::npos) return false;
	return all_word(text.substr(0, slash)) && all_word(text.substr(slash + 1));
}

std::optional<std::string> pr_url_for(std::string_view repo_origin, std::int64_t number) {
	if (!is_owner_repo(repo_origin)) return std::nullopt;
	return "https://github.com/" + std::string(repo_origin) + "/pull/" + std::to_string(number);
}

} // namespace concordia::pr
