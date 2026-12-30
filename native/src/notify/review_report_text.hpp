// Domain: chat-platforms
// 審査レポートの文の部品 (計画の決定 46、P7j)。TS 版の次の写し:
//   - src/discord/test-forum-labels.ts の checkResultLabel・reportEntryStatusLabel・reviewStageLabel・securityStatusLabel・
//     formatReportTime・formatDuration
//   - src/discord/test-forum-report-split.ts (splitReviewText。UTF-16 の単位で切り、サロゲートの組を割らない)
//   - src/discord/test-forum-report-content.ts (Revisor の記録 (content) の読み方と、見出し・箇条書き・引用の組み方)
//   - src/discord/test-forum-report-checks.ts (登録チェックの行)
// 値の無い所は「未取得」と書き、通過や空として補わない (TS 版と同じ)。
// TS 版との違い: formatReportTime の Date.parse は ISO 8601 の形 (日付だけ・HH:MM・秒・小数・Z か ±HH:MM) だけを読み、
// 時差の無い日時は UTC として読む (JS は手元の時刻として読む。Revisor は toISOString の Z 付きしか書かない)。
#pragma once
#include "pr/test_workflow.hpp"

#include <lapilli/json.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::notify {

//---- 語 (test-forum-labels.ts) ----
std::string check_result_label(const std::string& status);
std::string report_entry_status_label(const std::string& status);
std::string review_stage_label(const std::string& stage);
std::string security_status_label(const std::string& status);
//Revisor の ISO の時刻を日本時間で "YYYY-MM-DD HH:MM:SS (日本時間)"。読めなければ「日時不明」
std::string format_report_time(std::string_view iso);
//秒へ丸めた "N 秒"。無い・負・非有限なら nullopt
std::optional<std::string> format_duration(const std::optional<double>& duration_ms);

//---- 分割 (test-forum-report-split.ts) ----
inline constexpr std::size_t kReviewTextLimit = 500000;
//UTF-16 の単位で limit ごとに切る (組の高位で終わるときは 1 つ手前で切る)。limit が 2 未満なら std::invalid_argument
std::vector<std::string> split_review_text(std::string_view text, std::size_t limit = kReviewTextLimit);
//String#length (UTF-16 の単位)
std::size_t utf16_length(std::string_view text);

//---- 記録の読み方 (test-forum-report-content.ts) ----
enum class EntryContentKind { structured, masked, text, unreadable };
struct EntryContent {
	EntryContentKind kind = EntryContentKind::unreadable;
	lapilli::Json value;	//structured
	std::string rules;	//masked
	std::string text;	//text
};
EntryContent read_entry_content(std::string_view content);
//文章の中で伏せられた行 (行全体が "[redacted: 規則]") を、意味の読める一文に置き換える
std::string humanize_masked_lines(std::string_view text);
std::string masked_content_notice(std::string_view rules);

inline constexpr std::string_view kUnreadableContentNotice = "この記録は形式が壊れているため、内容を表示できません。";
inline constexpr std::string_view kUnsupportedContentNotice = "この記録形式は Concordia が未対応のため、内容を表示できません。";

//JSON の値の読み方 (asFields・textOf・numberOf・listOf・stringsOf・hasField)
const lapilli::Json* as_fields(const lapilli::Json* value);
std::optional<std::string> text_of(const lapilli::Json* value);
std::optional<double> number_of(const lapilli::Json* value);
const lapilli::Json* field(const lapilli::Json* fields, std::string_view key);	//無ければ nullptr
std::vector<const lapilli::Json*> list_of(const lapilli::Json* value);
std::vector<std::string> strings_of(const lapilli::Json* value);
bool has_field(const lapilli::Json* fields, std::string_view key);

//"■ 見出し" と行
std::string section(std::string_view title, const std::vector<std::string>& lines);
//"- 項目" の箇条書き。空なら empty_message の 1 行
std::vector<std::string> bullet_lines(const std::vector<std::string>& items, std::string_view empty_message);
//"> 行" の引用 (\r?\n で分ける)
std::vector<std::string> quote_lines(std::string_view text);
std::string join_lines(const std::vector<std::string>& lines, std::string_view separator);
//JS の `${n}`
std::string js_number(double value);

//---- 登録チェック (test-forum-report-checks.ts) ----
struct ReportCheck {
	std::optional<std::string> name;
	std::string status;
	std::optional<double> exit_code;
	std::optional<double> duration_ms;
	std::optional<std::string> reason;
	std::optional<pr::TestOutput> output;
};
ReportCheck report_check_from_result(const pr::CheckResult& check);
std::optional<ReportCheck> report_check_of(const lapilli::Json* value);
//配列でなければ nullopt (未取得)。読めない要素だけを落とす
std::optional<std::vector<ReportCheck>> report_checks_of(const lapilli::Json* value);
std::string check_summary(const std::vector<ReportCheck>& checks);
std::vector<std::string> check_sections(const std::vector<ReportCheck>& checks);

} // namespace concordia::notify
