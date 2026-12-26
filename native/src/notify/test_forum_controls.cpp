// Domain: chat-platforms
// 審査の掲示の操作面とマージの文面 (P7j)。説明は test_forum_controls.hpp。
#include "notify/test_forum_controls.hpp"

#include "notify/review_report_text.hpp"

#include <limits>

namespace concordia::notify {

namespace {

using lapilli::Json;

constexpr std::string_view kPrefix = "test";
constexpr int kButtonStyleSuccess = 3;
constexpr const char* kControlsLead = "**操作** Revisor がマージできると判定しました。確認後「マージ」で squash merge できます。";

std::string operator_line(const std::string& user_id) { return "操作: <@" + user_id + ">"; }

std::string state_line(std::string_view run_state) {
	if (run_state == "starting") return "\n**状態** テストセッションを起動しています…";
	if (run_state == "merging") return "\n**状態** マージを受け付けました。結果はこのスレッドへ投稿します。";
	if (run_state == "merged") return "\n**状態** マージ済み";
	return "";
}

} // namespace

std::string build_test_control_id(std::string_view action, std::int64_t surface_id) {
	return std::string(kPrefix) + ":" + std::string(action) + ":" + std::to_string(surface_id);
}

std::optional<TestControlId> parse_test_control_id(std::string_view custom_id) {
	const auto first = custom_id.find(':');
	if (first == std::string_view::npos) return std::nullopt;
	const auto second = custom_id.find(':', first + 1);
	if (second == std::string_view::npos || custom_id.find(':', second + 1) != std::string_view::npos) return std::nullopt;
	if (custom_id.substr(0, first) != kPrefix) return std::nullopt;
	const auto action = custom_id.substr(first + 1, second - first - 1);
	if (action != "start" && action != "merge" && action != "provider" && action != "effort") return std::nullopt;
	const auto digits = custom_id.substr(second + 1);
	if (digits.empty()) return std::nullopt;
	std::int64_t value = 0;
	constexpr std::int64_t kMaxSafe = 9007199254740991;	//Number.MAX_SAFE_INTEGER
	for (const char c : digits) {
		if (c < '0' || c > '9') return std::nullopt;
		if (value > (kMaxSafe - (c - '0')) / 10) return std::nullopt;
		value = value * 10 + (c - '0');
	}
	if (value <= 0) return std::nullopt;
	return TestControlId{std::string(action), value};
}

bool is_merge_allowed_state(std::string_view run_state) { return run_state == "candidate" || run_state == "testing"; }

bool has_merge_controls(const TestForumCandidate& candidate) {
	return candidate.check_status == "test_ok" && candidate.detail && candidate.detail->mergeable;
}

Json merge_button_rows(std::int64_t surface_id) {
	const Json button{{"type", 2}, {"style", kButtonStyleSuccess}, {"label", "マージ"}, {"emoji", Json{{"name", "🔀"}}},
		{"custom_id", build_test_control_id("merge", surface_id)}};
	return Json::array({Json{{"type", 1}, {"components", Json::array({button})}}});
}

Json status_change_components(const TestForumCandidate& candidate, std::int64_t surface_id, std::string_view run_state) {
	if (!has_merge_controls(candidate) || !is_merge_allowed_state(run_state)) return Json::array();
	return merge_button_rows(surface_id);
}

ControlsPayload render_test_forum_controls(const TestSurfaceRow& surface) {
	ControlsPayload payload;
	payload.content = std::string(kControlsLead) + state_line(surface.run_state);
	if (is_merge_allowed_state(surface.run_state)) {
		const Json button{{"type", 2}, {"style", kButtonStyleSuccess}, {"label", "マージ"}, {"custom_id", build_test_control_id("merge", surface.id)}};
		payload.components = Json::array({Json{{"type", 1}, {"components", Json::array({button})}}});
	}
	return payload;
}

std::string merge_unknown_detail(std::string_view reason) {
	if (reason == "timeout") return "Revisor の応答を待ち切れませんでした。Revisor 側で処理が続いている可能性があります。";
	if (reason == "unreachable") return "Revisor との通信が途中で失敗し、マージ要求が処理されたかを確認できません。";
	return "Revisor からマージの結果を確認できませんでした。";
}

std::string merge_succeeded_notice(double pr_number, const std::string& user_id, std::string_view how) {
	const auto number = js_number(pr_number);
	std::string lead;
	if (how == "already_merged") lead = "✅ #" + number + " は既にマージ済みでした。";
	else if (how == "confirmed") lead = "✅ #" + number + " のマージは完了していました。Revisor の応答は途中で途切れましたが、状態を読み直してマージ済みを確認しました。";
	else lead = "✅ #" + number + " を squash merge しました。";
	return lead + " (" + operator_line(user_id) + ")\n同期で Revisor の状態を確認したあと、テスト・QA セッションを終了してこのスレッドを閉じます。";
}

std::string merge_failed_notice(double pr_number, const std::string& user_id, const std::string& detail) {
	return "❌ #" + js_number(pr_number) + " のマージに失敗しました (" + operator_line(user_id) + ")。\n理由: " + detail +
		"\nRevisor はマージを実行していないため、マージ操作を戻しました。原因を解消してからやり直してください。";
}

std::string merge_unknown_notice(double pr_number, const std::string& user_id, const std::string& detail) {
	return "⚠️ #" + js_number(pr_number) + " のマージ結果を確認できませんでした (" + operator_line(user_id) + ")。\n理由: " + detail +
		"\n二重実行を防ぐため、このスレッドのマージ操作は戻しません。Revisor の画面で状態を確認してください。"
		"Revisor でマージ済みになれば、同期がこのスレッドへ記録して閉じます。";
}

std::string merge_continues_notice(double pr_number, const std::string& user_id) {
	return "⏳ #" + js_number(pr_number) + " のマージは Revisor で続いています (" + operator_line(user_id) + ")。終わったらこのスレッドへ投稿します。";
}

} // namespace concordia::notify
