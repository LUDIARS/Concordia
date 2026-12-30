// Domain: chat-platforms
// 審査レポートの文書の本文 (計画の決定 46、P7j)。TS 版の次の写し:
//   - src/discord/test-forum-report-stage.ts (段階 (登録テスト・Anatomia・セキュリティ・モデルレビュー) と最終結果の構造化記録の文章化)
//   - src/discord/test-forum-report-entry.ts (審査履歴の 1 記録の見出しと本文)
//   - src/discord/test-forum-report-decision.ts (「審査結果・判断事項」)
// 機械キーを並べ替えただけの表示や JSON の貼り付けにはしない。記録に無い値は「未取得」「記録されていません」と書く。
#pragma once
#include "notify/test_forum.hpp"
#include "pr/test_workflow.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace concordia::notify {

//段階ごとの本文 (段落の並び)
std::vector<std::string> tests_stage_blocks(const lapilli::Json* value);
std::vector<std::string> anatomia_stage_blocks(const lapilli::Json* value);
std::vector<std::string> security_stage_blocks(const lapilli::Json* value);
std::vector<std::string> review_stage_blocks(const lapilli::Json* value);
//最終結果。review_text_posted_as は同じ本文を全文掲載した記録の見出し (あれば本文を再掲しない)
std::vector<std::string> final_outcome_blocks(const lapilli::Json* value, const std::optional<std::string>& review_text_posted_as);

struct RenderedReportEntry {
	std::string title;
	std::string text;
};
RenderedReportEntry render_report_entry(const pr::ReviewReportEntry& entry, const pr::ReviewReport& report);

//「審査結果・判断事項」の本文
std::string decision_report_text(const TestForumCandidate& candidate);

} // namespace concordia::notify
