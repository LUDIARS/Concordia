// Domain: governance
// 運転の設定 (schema_meta の admin.* / harness.* など) の意味付け (TS 版 src/admin/{state,runtime-settings,workflow-settings,workspace-settings}.ts・
// src/workflow/{toggles,keys}.ts の写し。計画の決定 52)。
// 読む側は ConfigReader (写し) から、書く側は ConfigOps (トランザクション) へ。値の置き場所と形は TS 版と同じ。
// C++ 版が持たない機能 (セッションの起動・委託の見張りなど) の値も、同じ DB を使う TS 版と設定の画面のために読み書きだけはする。
#pragma once
#include "config/env.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/json.hpp>

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::admin {

inline constexpr std::array<std::string_view, 12> kWorkflowKeys = {
	"task", "test", "reaction", "review", "daily", "morning", "cost", "director", "curiosity", "inbox", "github", "daily_goal"};
bool is_workflow_key(std::string_view key);

struct WorkflowFlag {
	bool enabled = true;
	const char* source = "default";	//db / env / default
	[[nodiscard]] lapilli::Json json() const;
};

//委託の見張りの設定 (/v1/admin/delegation-watchdog の形)
struct DelegationWatchdog {
	bool enabled = true;
	double idle_sec = 1800;
	double max_nudges = 3;
	double unstarted_sec = 300;
	[[nodiscard]] lapilli::Json json() const;
};

//1 回の応答の間だけ使う (reader と env を借りる)
class AdminSettings {
public:
	AdminSettings(const settings::ConfigReader& reader, const config::Env& env) : reader_(reader), env_(env) {}

	[[nodiscard]] bool chat_muted() const { return boolean("admin.chat_muted", true); }
	[[nodiscard]] bool rules_enabled() const { return boolean("admin.rules_enabled", false); }
	[[nodiscard]] bool cc_workflow_enabled() const;
	[[nodiscard]] bool reaction_workflow_enabled() const;
	[[nodiscard]] bool revisor_auto_submit_enabled() const { return boolean("admin.revisor_auto_submit_enabled", true); }
	[[nodiscard]] DelegationWatchdog delegation_watchdog() const;
	//保存した一覧 → 旧い 1 件 → env。先頭がプライマリ
	[[nodiscard]] std::vector<std::string> workspace_roots() const;
	[[nodiscard]] std::string workspace_root() const;
	[[nodiscard]] std::string github_org() const;
	[[nodiscard]] std::vector<std::string> strong_impl_models() const;
	[[nodiscard]] std::vector<std::string> main_push_allowlist() const;
	[[nodiscard]] std::optional<std::string> mention_user_id() const;
	//DB → env → 既定 (github だけ既定は切)
	[[nodiscard]] WorkflowFlag workflow(std::string_view key) const;
	[[nodiscard]] lapilli::Json workflows_json() const;
	//GET /v1/admin/state
	[[nodiscard]] lapilli::Json snapshot() const;

private:
	[[nodiscard]] std::optional<std::string> raw(const std::string& key) const { return reader_.get(settings::SettingStore::Meta, key); }
	[[nodiscard]] std::string trimmed(const std::string& key) const;
	[[nodiscard]] bool boolean(const std::string& key, bool fallback) const;
	[[nodiscard]] double positive_or(const std::string& key, double fallback) const;
	[[nodiscard]] double positive_or_zero(const std::string& key, double fallback) const;
	const settings::ConfigReader& reader_;
	const config::Env& env_;
};

void set_chat_muted(settings::ConfigOps& ops, bool value);
void set_rules_enabled(settings::ConfigOps& ops, bool value);
void set_cc_workflow_enabled(settings::ConfigOps& ops, bool value);
void set_revisor_auto_submit_enabled(settings::ConfigOps& ops, bool value);
void set_workspace_roots(settings::ConfigOps& ops, const std::vector<std::string>& roots);
void set_github_org(settings::ConfigOps& ops, const std::string& org);
void set_strong_impl_models(settings::ConfigOps& ops, const std::vector<std::string>& models);
void set_mention_user_id(settings::ConfigOps& ops, const std::optional<std::string>& user_id);
void set_workflow_enabled(settings::ConfigOps& ops, std::string_view key, bool value);

//数が正でなければ投げる (文言は TS 版と同じ。400 の本文に出す)
class InvalidSetting : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};
void set_watchdog_number(settings::ConfigOps& ops, std::string_view field, double value);
void set_watchdog_enabled(settings::ConfigOps& ops, bool value);

} // namespace concordia::admin
