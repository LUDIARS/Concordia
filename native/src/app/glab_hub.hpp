// GLab-UnityHub のうち Concordia 本体が受け持つ分 (計画の決定 67、P9)。Hub 自身は別のプロセス concordia-glab-unity-hub が動かす。
//   - /glab-unity-token (トークンの発行・一覧・失効)
//   - GitHub webhook の pull_request から仕様の下書きの仕事を積む
//   - Hub の保管庫の掃除と、人ごとの書き出し・削除
// Thread-safety: 作った後は thread-safe
#pragma once
#include "http/github_webhook_routes.hpp"
#include "http/privacy_routes.hpp"
#include "notify/discord_interactions.hpp"
#include "retention/sweep.hpp"
#include "unity_hub/config.hpp"
#include "unity_hub/tokens.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

class GlabHub {
public:
	//enabled (CONCORDIA_GLAB_UNITY_HUB=1) なのに設定が読めない・サーバーの ID が無い・保管庫を開けないなら例外。
	//切のときの設定の誤りは warn に出し、掃除と個人データの口で失敗として扱う
	GlabHub(const config::Env& env, const std::filesystem::path& directory, bool enabled, std::function<void(const std::string&)> warn);

	[[nodiscard]] bool enabled() const { return store_ != nullptr; }
	//ここから 2 つは enabled のときだけ呼ぶ
	[[nodiscard]] const std::string& guild_id() const { return *config_->guild_id; }
	[[nodiscard]] notify::SlashCommand command() const;
	//enabled でなければ空 (受け口は無いまま)
	[[nodiscard]] http::GithubWebhookDeps webhook(settings::ConfigTables* tables, const config::Env* env) const;

	[[nodiscard]] retention::SideStore sweep_store() const;
	[[nodiscard]] http::PersonSideStore person_store() const;

private:
	//ファイルが無ければ nullptr (作らない)
	std::unique_ptr<unity_hub::HubStore> open_existing() const;

	std::function<void(const std::string&)> warn_;
	std::optional<unity_hub::HubConfig> config_;	//読めなければ無い
	std::shared_ptr<unity_hub::HubStore> store_;
};

} // namespace concordia::app
