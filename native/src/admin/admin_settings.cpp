// Domain: governance
#include "admin/admin_settings.hpp"

#include "pr/submission.hpp"
#include "settings/resolve.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace concordia::admin {

using lapilli::json::Json;
using settings::ConfigOps;
using settings::SettingStore;

namespace {

constexpr const char* kWorkspaceRoot = "admin.workspace_root";
constexpr const char* kWorkspaceRoots = "admin.workspace_roots";
constexpr const char* kStrongModels = "harness.strong_impl_models";
constexpr const char* kMainPushAllowlist = "harness.main_push_allowlist";
constexpr const char* kMentionUser = "admin.mention_user_id";
constexpr const char* kGithubOrg = "admin.github_org";
constexpr const char* kCronJobOverrides = "admin.cron_job_overrides";

void set(ConfigOps& ops, const std::string& key, const std::string& value) { ops.set(SettingStore::Meta, key, value); }
void set_flag(ConfigOps& ops, const std::string& key, bool value) { set(ops, key, value ? "1" : "0"); }

std::string workflow_setting_key(std::string_view key) { return "admin.workflow." + std::string(key) + ".enabled"; }

std::string workflow_env_name(std::string_view key) {
	std::string upper(key);
	std::transform(upper.begin(), upper.end(), upper.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
	return "CONCORDIA_WORKFLOW_" + upper + "_ENABLED";
}

//1/true/yes/on と 0/false/no/off (大小を問わない)。それ以外は解釈しない
std::optional<bool> parse_flag(const std::string& raw) {
	const auto value = lapilli::text::ascii_lower(lapilli::text::js_trim(raw));
	if (value == "1" || value == "true" || value == "yes" || value == "on") return true;
	if (value == "0" || value == "false" || value == "no" || value == "off") return false;
	return std::nullopt;
}

std::vector<std::string> trimmed_items(const std::vector<std::string>& items) {
	std::vector<std::string> out;
	for (const auto& item : items) {
		auto value = lapilli::text::js_trim(item);
		if (!value.empty()) out.push_back(std::move(value));
	}
	return out;
}

Json number_json(double value) {
	return Json(static_cast<std::int64_t>(value));
}

//{job: call_name}。空・文字列でない値は捨てる
Json cron_job_overrides_json(const std::optional<std::string>& raw) {
	Json out = Json::object();
	const auto parsed = lapilli::json::try_parse(raw.value_or("{}"));
	if (!parsed || !parsed->is_object()) return out;
	for (const auto& [job, call] : parsed->items()) {
		if (!call.is_string()) continue;
		auto name = lapilli::text::js_trim(call.get<std::string>());
		if (!name.empty()) out[job] = std::move(name);
	}
	return out;
}

} // namespace

bool is_workflow_key(std::string_view key) {
	return std::find(kWorkflowKeys.begin(), kWorkflowKeys.end(), key) != kWorkflowKeys.end();
}

Json WorkflowFlag::json() const { return Json{{"enabled", enabled}, {"source", source}}; }

Json DelegationWatchdog::json() const {
	return Json{{"enabled", enabled}, {"idle_sec", number_json(idle_sec)}, {"max_nudges", number_json(max_nudges)}, {"unstarted_sec", number_json(unstarted_sec)}};
}

std::string AdminSettings::trimmed(const std::string& key) const { return lapilli::text::js_trim(raw(key).value_or("")); }

bool AdminSettings::boolean(const std::string& key, bool fallback) const {
	const auto value = raw(key);
	return value ? *value == "1" || *value == "true" : fallback;
}

double AdminSettings::positive_or(const std::string& key, double fallback) const {
	const auto value = raw(key);
	if (!value) return fallback;
	const double number = lapilli::js_math::js_to_number(*value);
	return std::isfinite(number) && number > 0 ? std::floor(number) : fallback;
}

double AdminSettings::positive_or_zero(const std::string& key, double fallback) const {
	return raw(key) ? positive_or(key, 0) : fallback;
}

bool AdminSettings::cc_workflow_enabled() const {
	return boolean("admin.cc_workflow_enabled", env_.get("CONCORDIA_CC_WORKFLOW") == std::optional<std::string>("1"));
}

bool AdminSettings::reaction_workflow_enabled() const {
	return boolean("admin.reaction_workflow_enabled", env_.get("CONCORDIA_REACTION_WORKFLOW") == std::optional<std::string>("1"));
}

DelegationWatchdog AdminSettings::delegation_watchdog() const {
	DelegationWatchdog out;
	out.enabled = boolean("admin.delegation_watchdog_enabled", true);
	out.idle_sec = positive_or("admin.delegation_watchdog_idle_sec", out.idle_sec);
	out.max_nudges = positive_or("admin.delegation_watchdog_max_nudges", out.max_nudges);
	out.unstarted_sec = positive_or("admin.delegation_watchdog_unstarted_sec", out.unstarted_sec);
	return out;
}

std::vector<std::string> AdminSettings::workspace_roots() const {
	if (const auto array = raw(kWorkspaceRoots)) {
		std::vector<std::string> parsed;
		if (const auto json = lapilli::json::try_parse(*array); json && json->is_array()) {
			for (const auto& item : *json) {
				if (item.is_string()) parsed.push_back(item.get<std::string>());
			}
		}
		auto roots = pr::clean_workspace_roots(parsed);
		if (!roots.empty()) return roots;
	}
	if (auto legacy = trimmed(kWorkspaceRoot); !legacy.empty()) return {std::move(legacy)};
	return pr::configured_workspace_roots([this](const char* name) { return env_.get(name); });
}

std::string AdminSettings::workspace_root() const {
	auto roots = workspace_roots();
	return roots.empty() ? std::string() : std::move(roots.front());
}

std::string AdminSettings::github_org() const {
	if (auto stored = trimmed(kGithubOrg); !stored.empty()) return stored;
	if (auto value = env_.get("CONCORDIA_GITHUB_ORG")) return std::move(*value);
	return env_.get("LUDIARS_ROOT") ? "LUDIARS" : "";
}

std::vector<std::string> AdminSettings::strong_impl_models() const {
	const auto parsed = lapilli::json::try_parse(raw(kStrongModels).value_or("[]"));
	if (parsed && parsed->is_array() && !parsed->empty()) {
		std::vector<std::string> out;
		for (const auto& item : *parsed) {
			if (item.is_string() && !lapilli::text::js_trim(item.get<std::string>()).empty()) out.push_back(item.get<std::string>());
		}
		return out;
	}
	return {"fable", "sol-ultra"};
}

std::vector<std::string> AdminSettings::main_push_allowlist() const {
	if (const auto stored = raw(kMainPushAllowlist)) {
		//明示の設定が壊れているときは例外なし (許す側に倒さない)
		const auto parsed = lapilli::json::try_parse(*stored);
		if (!parsed || !parsed->is_array()) return {};
		std::vector<std::string> items;
		for (const auto& item : *parsed) {
			if (!item.is_string()) return {};
			items.push_back(item.get<std::string>());
		}
		return trimmed_items(items);
	}
	return settings::split_list(env_.get("HARNESS_MAIN_PUSH_ALLOWLIST").value_or(""), settings::ListEnvFormat::CommaOrNewline);
}

std::optional<std::string> AdminSettings::mention_user_id() const {
	auto value = trimmed(kMentionUser);
	if (value.empty()) return std::nullopt;
	return value;
}

WorkflowFlag AdminSettings::workflow(std::string_view key) const {
	if (const auto stored = raw(workflow_setting_key(key))) {
		if (const auto flag = parse_flag(*stored)) return WorkflowFlag{*flag, "db"};
	}
	if (const auto value = env_.get(workflow_env_name(key))) {
		if (const auto flag = parse_flag(*value)) return WorkflowFlag{*flag, "env"};
	}
	return WorkflowFlag{key != "github", "default"};
}

Json AdminSettings::workflows_json() const {
	Json out = Json::object();
	for (const auto key : kWorkflowKeys) out[std::string(key)] = workflow(key).json();
	return out;
}

Json AdminSettings::snapshot() const {
	const auto roots = workspace_roots();
	const auto root = roots.empty() ? std::string() : roots.front();
	const auto watchdog = delegation_watchdog();
	const auto mode = raw("admin.lictor_mode").value_or("");
	auto dev_path = trimmed("admin.lictor_dev_path");
	//既定は <最初の作業の根 (env)>/Lictor
	if (dev_path.empty()) {
		const auto defaults = pr::configured_workspace_roots([this](const char* name) { return env_.get(name); });
		if (!defaults.empty()) dev_path = lapilli::fs::to_utf8((lapilli::fs::from_utf8(defaults.front()) / "Lictor").make_preferred());
	}
	const auto mention = mention_user_id();
	Json out = Json::object();
	out["chat_muted"] = chat_muted();
	out["rules_enabled"] = rules_enabled();
	out["workspace_root"] = root;
	out["workspace_roots"] = roots;
	out["github_org"] = github_org();
	out["reaction_workflow_enabled"] = reaction_workflow_enabled();
	out["cc_workflow_enabled"] = cc_workflow_enabled();
	out["revisor_auto_submit_enabled"] = revisor_auto_submit_enabled();
	out["lictor_mode"] = mode == "dev" || mode == "prod" ? mode : "auto";
	out["lictor_dev_path"] = dev_path;
	out["lictor_prod_exe"] = raw("admin.lictor_prod_exe").value_or("");
	out["daily_token_budget"] = number_json(positive_or_zero("admin.daily_token_budget", 0));
	out["delegation_max_concurrency"] = number_json(positive_or_zero("admin.delegation_max_concurrency", 4));
	out["harness_strong_impl_models"] = strong_impl_models();
	out["mention_user_id"] = mention ? Json(*mention) : Json(nullptr);
	out["harness_main_push_allowlist"] = main_push_allowlist();
	out["cron_job_overrides"] = cron_job_overrides_json(raw(kCronJobOverrides));
	out["delegation_watchdog_enabled"] = watchdog.enabled;
	out["delegation_watchdog_idle_sec"] = number_json(watchdog.idle_sec);
	out["delegation_watchdog_max_nudges"] = number_json(watchdog.max_nudges);
	out["delegation_watchdog_unstarted_sec"] = number_json(watchdog.unstarted_sec);
	const double grace_default = lapilli::js_math::js_to_number(env_.get("CONCORDIA_REAPER_SESSION_END_GRACE_SEC").value_or("300"));
	const double grace = positive_or("admin.reaper_session_end_grace_sec", grace_default);
	out["reaper_session_end_grace_sec"] = std::isfinite(grace) ? lapilli::json::parse(lapilli::json::number_to_json(grace)) : Json(nullptr);
	out["delegation_finished_run_scan_enabled"] = boolean("admin.delegation_finished_run_scan_enabled", true);
	out["delegation_finished_run_auto_reap"] = boolean("admin.delegation_finished_run_auto_reap", false);
	out["delegation_finished_run_grace_sec"] = number_json(positive_or("admin.delegation_finished_run_grace_sec", 600));
	out["workflows"] = workflows_json();
	return out;
}

void set_chat_muted(ConfigOps& ops, bool value) { set_flag(ops, "admin.chat_muted", value); }
void set_rules_enabled(ConfigOps& ops, bool value) { set_flag(ops, "admin.rules_enabled", value); }
void set_cc_workflow_enabled(ConfigOps& ops, bool value) { set_flag(ops, "admin.cc_workflow_enabled", value); }
void set_revisor_auto_submit_enabled(ConfigOps& ops, bool value) { set_flag(ops, "admin.revisor_auto_submit_enabled", value); }

void set_workspace_roots(ConfigOps& ops, const std::vector<std::string>& roots) {
	set(ops, kWorkspaceRoots, lapilli::json::stringify(Json(pr::clean_workspace_roots(roots))));
}

void set_github_org(ConfigOps& ops, const std::string& org) { set(ops, kGithubOrg, lapilli::text::js_trim(org)); }

void set_strong_impl_models(ConfigOps& ops, const std::vector<std::string>& models) {
	set(ops, kStrongModels, lapilli::json::stringify(Json(trimmed_items(models))));
}

void set_mention_user_id(ConfigOps& ops, const std::optional<std::string>& user_id) {
	set(ops, kMentionUser, lapilli::text::js_trim(user_id.value_or("")));
}

void set_workflow_enabled(ConfigOps& ops, std::string_view key, bool value) { set_flag(ops, workflow_setting_key(key), value); }

void set_watchdog_enabled(ConfigOps& ops, bool value) { set_flag(ops, "admin.delegation_watchdog_enabled", value); }

void set_watchdog_number(ConfigOps& ops, std::string_view field, double value) {
	const auto name = "delegation_watchdog_" + std::string(field);
	if (!std::isfinite(value) || value <= 0) throw InvalidSetting(name + " must be a positive number");
	set(ops, "admin." + name, lapilli::json::number_to_js_string(std::floor(value)));
}

} // namespace concordia::admin
