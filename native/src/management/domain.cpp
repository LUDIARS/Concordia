// Domain: management
#include "management/domain.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <regex>

namespace concordia::management {

namespace {

const Json kNull = nullptr;

const Json& at(const Json& body, const char* field) {
	const auto it = body.find(field);
	return it == body.end() ? kNull : *it;
}

[[noreturn]] void fail(const std::string& message) { throw EventInputError(message); }

bool is_blank(const Json& value) { return value.is_null() || value == ""; }

//文字列でなければ「必須」の断り (requireText と同じ)
std::string raw(const Json& value, const std::string& field) {
	if (!value.is_string()) fail(field + " は必須です");
	return value.get<std::string>();
}

template <class Read>
std::vector<std::string> unique_list(const Json& value, const std::string& field, Read read) {
	if (!value.is_array()) fail(field + " は配列です");
	std::vector<std::string> out;
	for (const auto& entry : value) {
		auto text = read(entry);
		if (std::find(out.begin(), out.end(), text) == out.end()) out.push_back(std::move(text));
	}
	return out;
}

ManagementError refusal(const char* code, const std::string& message) { return {code, message, std::string_view(code) == "mission_stopped" ? 403 : 409}; }

} // namespace

std::optional<std::int64_t> as_integer(const Json& value) {
	if (value.is_number_unsigned() && value.get<std::uint64_t>() > static_cast<std::uint64_t>(INT64_MAX)) return INT64_MAX;
	if (value.is_number_integer()) return value.get<std::int64_t>();
	if (!value.is_number()) return std::nullopt;
	const auto number = value.get<double>();
	if (std::floor(number) != number) return std::nullopt;
	if (number >= 9.2e18) return INT64_MAX;
	return number <= -9.2e18 ? INT64_MIN : static_cast<std::int64_t>(number);
}

std::string text_field(const Json& body, const char* field, std::size_t limit) { return require_text(raw(at(body, field), field), field, limit); }

std::optional<std::string> optional_text(const Json& body, const char* field, std::size_t limit) {
	return is_blank(at(body, field)) ? std::nullopt : std::optional(text_field(body, field, limit));
}

std::string key_field(const Json& body, const char* field) { return require_key(raw(at(body, field), field), field); }

std::optional<std::string> optional_key(const Json& body, const char* field) {
	return is_blank(at(body, field)) ? std::nullopt : std::optional(key_field(body, field));
}

std::string kind_field(const Json& body, const char* field) { return require_kind(raw(at(body, field), field), field); }

std::string project_field(const Json& body, const char* field) { return require_project(raw(at(body, field), "project_code")); }

std::string source_field(const Json& body, const char* field) {
	static const std::regex kSource("[a-z][a-z0-9_-]{0,31}");
	auto text = text_field(body, field, 32);
	if (!std::regex_match(text, kSource)) fail(std::string(field) + " は英小文字で指定します");
	return text;
}

std::string choice_field(const Json& body, const char* field, const std::vector<std::string>& choices) {
	const auto& value = at(body, field);
	if (value.is_string() && std::find(choices.begin(), choices.end(), value.get<std::string>()) != choices.end()) return value.get<std::string>();
	std::string names;
	for (const auto& choice : choices) names += (names.empty() ? "" : " / ") + choice;
	fail(std::string(field) + " は " + names + " のいずれかです");
}

std::vector<std::int64_t> seqs_field(const Json& body, const char* field) {
	const auto& value = at(body, field);
	const std::string name(field);
	if (!value.is_array()) fail(name + " は配列です");
	std::set<std::int64_t> seqs;
	for (const auto& entry : value) {
		const auto seq = as_integer(entry);
		if (!seq || *seq <= 0) fail(name + " は正の整数です");
		seqs.insert(*seq);
	}
	if (seqs.empty()) fail(name + " が空です");
	if (seqs.size() > 200) fail(name + " は 200 件までです");
	return {seqs.begin(), seqs.end()};
}

std::vector<std::string> kind_list(const Json& body, const char* field) {
	return unique_list(at(body, field), field, [&](const Json& v) { return require_kind(raw(v, field), field); });
}

std::vector<std::string> project_list(const Json& body, const char* field) {
	auto list = unique_list(at(body, field), field, [](const Json& v) { return require_project(raw(v, "project_code")); });
	if (list.empty()) fail(std::string(field) + " が空です");
	return list;
}

std::vector<std::string> string_list(const Json& body, const char* field, std::size_t max) {
	const auto& value = at(body, field);
	if (value.is_null()) return {};
	if (!value.is_array() || value.size() > max) fail(std::string(field) + " は " + std::to_string(max) + " 件までの配列です");
	std::vector<std::string> out;
	for (const auto& entry : value) out.push_back(require_text(raw(entry, field), field, 500));
	return out;
}

std::int64_t int_field(const Json& body, const char* field, std::int64_t fallback, std::int64_t min, std::int64_t max) {
	const auto& value = at(body, field);
	if (value.is_null()) return fallback;
	const auto number = as_integer(value);
	if (!number || *number < min || *number > max) fail(std::string(field) + " は " + std::to_string(min) + "〜" + std::to_string(max) + " の整数です");
	return *number;
}

bool flag_field(const Json& body, const char* field) { return at(body, field) == true; }

bool contains(const Json& list, const std::string& value) { return std::find(list.begin(), list.end(), Json(value)) != list.end(); }

std::string decide_intake(const Intake& input) {
	const auto& mission = input.mission;
	const bool gated = contains(mission.at("human_gate_kinds"), input.kind);
	if (mission.at("status") != "active") throw refusal("mission_stopped", "任務は停止中です");
	if (!gated && !contains(mission.at("allowed_kinds"), input.kind)) throw refusal("kind_not_allowed", "依頼種別 " + input.kind + " は任務で許可されていません");
	if (!contains(mission.at("project_codes"), input.project_code)) throw refusal("project_out_of_scope", input.project_code + " は任務の対象外です");
	if (input.evidence.size() != input.evidence_count) throw refusal("evidence_not_visible", "根拠に任務から見えないイベントが含まれています");
	//根拠が AI の物だけなら、AI の出力を新しい依頼に取り込む輪になる
	const bool ai_only = std::all_of(input.evidence.begin(), input.evidence.end(), [](const Json& e) { return e.at("origin") == "ai"; });
	if (mission.at("allow_ai_only_evidence") != true && !input.evidence.empty() && ai_only) throw refusal("evidence_ai_only", "根拠が AI 由来のイベントだけです");
	if (input.same_target_open) return "attached";
	if (input.active_count >= mission.at("max_open_requests").get<std::int64_t>()) throw refusal("limit_open_requests", "同時依頼数の上限に達しています");
	if (input.today_count >= mission.at("daily_request_limit").get<std::int64_t>()) throw refusal("limit_daily", "本日の依頼数の上限に達しています");
	return gated ? "waiting_human" : "queued";
}

namespace {
const std::vector<std::string> kHumanActions = {"approve", "reject", "accept", "effect_confirmed", "effect_not_met"};
}

bool is_human_action(std::string_view action) { return std::find(kHumanActions.begin(), kHumanActions.end(), action) != kHumanActions.end(); }

std::optional<std::string> human_transition(const std::string& state, const std::string& action, bool requires_effect_check) {
	const auto when = [](bool allowed, const std::string& next) { return allowed ? std::optional(next) : std::nullopt; };
	if (action == "approve") return when(state == "waiting_human", "queued");
	if (action == "reject") return when(state == "waiting_human", "rejected");
	if (action == "accept") return when(state == "outcome_recorded" || state == "execution_finished", "accepted");
	return when(state == "accepted" && requires_effect_check, action);
}

std::vector<std::string> available_human_actions(const std::string& state, bool requires_effect_check) {
	std::vector<std::string> out;
	for (const auto& action : kHumanActions) {
		if (human_transition(state, action, requires_effect_check)) out.push_back(action);
	}
	return out;
}

bool needs_human_attention(const std::string& state, bool requires_effect_check, bool autonomous) {
	if (autonomous) return state == "waiting_human" || state == "launch_failed";
	return state == "launch_failed" || !available_human_actions(state, requires_effect_check).empty();
}

bool is_autonomous_target(const Json& mission, const Json& request) {
	const auto kind = request.at("kind").get<std::string>();
	return mission.at("status") == "active" && mission.at("autonomous_evaluation") == true && request.at("mission_id") == mission.at("id") &&
		contains(mission.at("project_codes"), request.at("project_code").get<std::string>()) && contains(mission.at("allowed_kinds"), kind) &&
		!contains(mission.at("human_gate_kinds"), kind);
}

bool can_record_outcome(const std::string& state) { return state == "dispatched" || state == "execution_finished" || state == "outcome_recorded"; }

std::int64_t start_of_jst_day(std::int64_t now) {
	constexpr std::int64_t kOffset = 9 * 60 * 60 * 1000;
	constexpr std::int64_t kDay = 86400000;
	return (now + kOffset) / kDay * kDay - kOffset;
}

Json public_mission(Json mission) {
	mission.erase("token_hash");
	return mission;
}

std::optional<std::string> breaker_reason(const Json& config, const BreakerSignals& signals) {
	const auto over = [&](std::int64_t value, const char* limit) { return value >= config.at(limit).get<std::int64_t>(); };
	if (over(signals.failures, "consecutive_failures")) return "consecutive_failures";
	if (!signals.start) return std::nullopt;
	if (over(signals.start->target_attempts, "target_oscillation")) return "target_oscillation";
	if (over(signals.start->active, "concurrency_limit")) return "concurrency_limit";
	if (over(signals.start->total_attempts, "trigger_rate_limit")) return "trigger_rate_limit";
	return std::nullopt;
}

std::string breaker_alert(const std::string& reason, const Json& target) {
	static const std::regex kUnsafeTarget("[^A-Za-z0-9._:/ -]");
	static const std::regex kUnsafeSession("[^A-Za-z0-9._-]");
	std::string out = "自走ループを遮断しました (" + reason + ")";
	if (target.is_null()) return out;
	out += "\n対象 `" + std::regex_replace(target.at("project_code").get<std::string>() + " / " + target.at("target_key").get<std::string>(), kUnsafeTarget, "_") + "`";
	if (target.at("session_id").is_string()) out += "\nセッション " + std::regex_replace(target.at("session_id").get<std::string>(), kUnsafeSession, "_");
	return out;
}

} // namespace concordia::management
