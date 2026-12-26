// Domain: chat-platforms
// リアクション操作の権限と上書き。説明は policy.hpp。
#include "reactions/policy.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <map>

namespace concordia::reactions {

namespace {

using settings::SettingStore;
using staff::StaffCapability;

constexpr const char* kOverrides = "admin.reaction_emoji_overrides";
constexpr const char* kPolicies = "admin.reaction_action_policies";

std::optional<StaffCapability> default_capability(std::string_view action) {
	static const std::map<std::string_view, StaffCapability> kRequired = {
		{"powershell-run", StaffCapability::host_shell},	//ホストで任意のコマンドを動かす
		{"delegate-task", StaffCapability::session_spawn},
		{"merge-pr", StaffCapability::merge_pr},
		{"sync-project-main-after-merge", StaffCapability::merge_pr},
		//任意の指示を絵文字に束ねて残す。登録を閉じないと、マージの指示を登録して押す抜け道になる
		{"add-as-workflow", StaffCapability::merge_pr},
	};
	const auto it = kRequired.find(action);
	return it == kRequired.end() ? std::nullopt : std::optional(it->second);
}

//子会社のメンバーからは Memoria が見えないので、記録は本社だけ
bool hq_only(std::string_view action) { return action == "memoria-note" || action == "memoria-task" || action == "memoria-remaining"; }

Json parsed_object(const std::optional<std::string>& raw) {
	const auto parsed = lapilli::json::try_parse(raw.value_or("{}"));
	return parsed && parsed->is_object() ? *parsed : Json::object();
}

bool is_policy_capability(const Json& value) {
	if (!value.is_string()) return false;
	const auto name = value.get<std::string>();
	return name == "none" || std::find(policy_capabilities().begin(), policy_capabilities().end(), name) != policy_capabilities().end();
}

const Json* override_of(const Json& policies, const std::string& action, const char* field) {
	const auto it = policies.find(action);
	if (it == policies.end() || !it->is_object()) return nullptr;
	const auto value = it->find(field);
	return value == it->end() ? nullptr : &*value;
}

} // namespace

const std::vector<std::string>& policy_capabilities() {
	static const std::vector<std::string> kNames = {"session_spawn", "merge_pr", "kill_switch", "session_end"};
	return kNames;
}

bool is_fixed_policy(std::string_view action) { return action == "powershell-run"; }

std::optional<StaffCapability> required_capability(const std::string& action, const Json& policies) {
	if (const auto* value = is_fixed_policy(action) ? nullptr : override_of(policies, action, "capability"); value && value->is_string()) {
		const auto name = value->get<std::string>();
		if (name == "none") return std::nullopt;
		for (const auto capability : staff::kStaffCapabilities) {
			if (staff::capability_name(capability) == name) return capability;
		}
	}
	return default_capability(action);
}

bool subsidiary_allowed(const std::string& action, const Json& policies) {
	if (is_fixed_policy(action)) return false;
	const auto* value = override_of(policies, action, "subsidiary");
	return value && value->is_boolean() ? value->get<bool>() : !hq_only(action);
}

Json policy_defaults(const std::string& action) {
	const auto capability = default_capability(action);
	return Json{{"subsidiary", !is_fixed_policy(action) && !hq_only(action)}, {"capability", capability ? Json(staff::capability_name(*capability)) : Json(nullptr)}};
}

std::string denial_message(const std::string& action, StaffCapability capability) {
	const std::string need(capability == StaffCapability::merge_pr ? "マージ"
			: capability == StaffCapability::session_spawn				 ? "セッション起動"
																		 : staff::capability_label(capability));
	return "この操作 (" + action + ") には" + need + "権限が必要です。この Cc の持ち主だけが行えます。";
}

Json emoji_overrides(const settings::ConfigReader& reader) { return parsed_object(reader.get(SettingStore::Meta, kOverrides)); }

Json action_policies(const settings::ConfigReader& reader) {
	Json out = Json::object();
	const auto stored = parsed_object(reader.get(SettingStore::Meta, kPolicies));
	for (const auto& [action, value] : stored.items()) {
		if (!value.is_object()) continue;
		Json policy = Json::object();
		if (value.contains("subsidiary") && value.at("subsidiary").is_boolean()) policy["subsidiary"] = value.at("subsidiary");
		if (value.contains("capability") && is_policy_capability(value.at("capability"))) policy["capability"] = value.at("capability");
		if (!policy.empty()) out[action] = std::move(policy);
	}
	return out;
}

void set_emoji_override(settings::ConfigOps& ops, const std::string& emoji, const std::string& action) {
	const auto key = lapilli::text::js_trim(emoji);
	if (key.empty()) return;
	auto overrides = emoji_overrides(ops);
	overrides[key] = action;
	ops.set(SettingStore::Meta, kOverrides, lapilli::json::stringify(overrides));
}

void remove_emoji_override(settings::ConfigOps& ops, const std::string& emoji) {
	auto overrides = emoji_overrides(ops);
	if (overrides.erase(lapilli::text::js_trim(emoji)) > 0) ops.set(SettingStore::Meta, kOverrides, lapilli::json::stringify(overrides));
}

void set_action_policy(settings::ConfigOps& ops, const std::string& action, const Json& patch) {
	auto policies = action_policies(ops);
	auto current = policies.value(action, Json::object());
	for (const char* field : {"subsidiary", "capability"}) {
		if (!patch.contains(field)) continue;
		if (patch.at(field).is_null()) current.erase(field);
		else current[field] = patch.at(field);
	}
	if (current.empty()) policies.erase(action);
	else policies[action] = std::move(current);
	ops.set(SettingStore::Meta, kPolicies, lapilli::json::stringify(policies));
}

void set_enabled(settings::ConfigOps& ops, bool value) { ops.set(SettingStore::Meta, "admin.reaction_workflow_enabled", value ? "1" : "0"); }

Json readiness(bool enabled, std::int64_t discord_count, std::int64_t slack_count) {
	Json issues = Json::array();
	if (enabled && discord_count == 0) issues.push_back("discord_no_authorized_users");
	if (enabled && slack_count == 0) issues.push_back("slack_no_authorized_users");
	return Json{{"status", !enabled ? "disabled" : discord_count > 0 || slack_count > 0 ? "ready" : "no_authorized_users"},
		{"authorized_user_count", discord_count + slack_count},
		{"platforms", Json{{"discord", Json{{"authorized_user_count", discord_count}}}, {"slack", Json{{"authorized_user_count", slack_count}}}}},
		{"issues", std::move(issues)}};
}

} // namespace concordia::reactions
