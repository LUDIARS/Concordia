// Domain: configuration
// GitHub Issue ワークフローの設定 (TS 版 src/github/config.ts の写し)。値は schema_meta → env → 既定、webhook secret は github_config だけ。
#pragma once
#include "config/env.hpp"
#include "settings/config_tables.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::settings {

class GithubConfig {
public:
	GithubConfig(const ConfigReader& reader, const config::Env& env) : reader_(reader), env_(env) {}
	[[nodiscard]] std::string label() const { return text("github.issue_label", "CONCORDIA_GITHUB_ISSUE_LABEL").value_or("Cc"); }
	//確認なしで始めてよい GitHub の login (小文字)。空は「誰もいない」で「全員」ではない
	[[nodiscard]] std::vector<std::string> trusted_actors() const;
	//1〜1440 分。読めない・1 未満は既定の 5
	[[nodiscard]] double poll_interval_min() const;
	[[nodiscard]] std::string base_branch() const { return text("github.base_branch", "CONCORDIA_GITHUB_BASE_BRANCH").value_or("main"); }
	[[nodiscard]] std::string fix_call_name() const { return text("github.fix_call_name", "CONCORDIA_GITHUB_FIX_CALL_NAME").value_or("github-issue-fix"); }
	//復号できなければ ConfigTableError
	[[nodiscard]] std::optional<std::string> webhook_secret() const;
	[[nodiscard]] std::optional<std::string> repo_webhook_secret(const std::string& repo_origin) const;
	[[nodiscard]] bool has_repo_webhook_secret(const std::string& repo_origin) const;

private:
	[[nodiscard]] std::optional<std::string> text(const char* key, const char* env_name) const;
	const ConfigReader& reader_;
	const config::Env& env_;
};

//JSON の配列か、空白・カンマ・; 区切り。* は「全員」になるので受けない
std::vector<std::string> parse_actor_list(const std::optional<std::string>& raw);

//repo (owner/name) があればそのリポジトリだけの secret、無ければ共通の secret
void set_github_webhook_secret(ConfigOps& ops, const std::optional<std::string>& repo, const std::string& secret);
void clear_github_webhook_secret(ConfigOps& ops, const std::optional<std::string>& repo);

} // namespace concordia::settings
