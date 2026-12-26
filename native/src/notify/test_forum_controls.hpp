// Domain: chat-platforms
// 審査の掲示の操作面とマージの文面 (計画の決定 46、P7j)。TS 版の次の写し:
//   - src/discord/test-forum-controls.ts のうち customId の組み立てと読み方・マージを受けてよい状態 (isMergeAllowedState)
//   - src/discord/test-forum-discord.ts の mergeButtonRows・statusChangeComponents・renderTestForumControls (状態の行)
//   - src/discord/test-forum-merge-messages.ts (受付・結果の文面)
// C++ 版はテスト・QA のセッションを起こさない (決定 1・13) ので、操作面に「テスト開始」と provider・effort の選択を出さない。
// 主ボタンは candidate と testing のとき「マージ」だけで、本文は実行設定の行の代わりにマージの案内の行にする (TS 版との違い)。
#pragma once
#include "notify/test_forum.hpp"
#include "notify/test_surfaces.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::notify {

struct TestControlId {
	std::string action;	//start | merge | provider | effort
	std::int64_t surface_id = 0;
};
std::string build_test_control_id(std::string_view action, std::int64_t surface_id);
//"test:<action>:<10 進の正の整数>" だけを受ける (TS 版 parseTestControlId と同じ)
std::optional<TestControlId> parse_test_control_id(std::string_view custom_id);

//マージを受けてよい状態 (candidate・testing)
bool is_merge_allowed_state(std::string_view run_state);
//Test OK かつ Revisor がマージできると判定した候補に操作面を付ける (TS 版 hasTestControls)
bool has_merge_controls(const TestForumCandidate& candidate);

//マージのボタン 1 つの行 (Discord の components)
lapilli::Json merge_button_rows(std::int64_t surface_id);
//状態の知らせに添える部品 (Test OK・マージできる・受付前のときだけマージのボタン)
lapilli::Json status_change_components(const TestForumCandidate& candidate, std::int64_t surface_id, std::string_view run_state);

struct ControlsPayload {
	std::string content;
	lapilli::Json components = lapilli::Json::array();
};
ControlsPayload render_test_forum_controls(const TestSurfaceRow& surface);

//---- 文面 (test-forum-merge-messages.ts) ----
inline constexpr std::string_view kMergeAcceptedReply = "マージを受け付けました。完了または失敗の理由をこのスレッドへ投稿します。";
inline constexpr std::string_view kMergeInProgressReply = "このテスト候補のマージは受付済みです。結果はこのスレッドへ投稿します。";
//C++ 版だけ: テスト開始・実行設定の選択 (TS 版の操作面に残ったもの) を押されたとき
inline constexpr std::string_view kTestStartUnavailableReply =
	"テスト・QA セッションの起動と実行設定の選択は、今の Concordia では受け付けていません。マージは「マージ」のボタンからできます。";

std::string merge_unknown_detail(std::string_view reason);
std::string merge_succeeded_notice(double pr_number, const std::string& user_id, std::string_view how);	//how: merged | already_merged | confirmed
std::string merge_failed_notice(double pr_number, const std::string& user_id, const std::string& detail);
std::string merge_unknown_notice(double pr_number, const std::string& user_id, const std::string& detail);
//C++ 版だけ: Revisor の仕事が続いているとき (サービス間の通信で頼んだとき)
std::string merge_continues_notice(double pr_number, const std::string& user_id);

} // namespace concordia::notify
