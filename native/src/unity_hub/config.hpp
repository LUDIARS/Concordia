// Hub の設定 (TS 版 adapters/hub-config.ts、計画の決定 67)。秘密でない設定は concordia.config.json の glabUnityHub 節に置き、
// 運用で変える値だけ環境変数 GLAB_UNITY_HUB_{GUILD_ID,PORT,ALLOWED_COUNTRIES,GEO_POLICY,DB_PATH} が優先する。
// Thread-safety: 値だけ
#pragma once
#include "config/env.hpp"
#include "unity_hub/origin_policy.hpp"
#include "unity_hub/spec_draft.hpp"
#include "unity_hub/upstreams.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::unity_hub {

struct HubProject {
	std::string code;
	std::string breviarium_project;
	std::string actio_project;
};

struct HubConfig {
	std::optional<std::string> guild_id;
	std::optional<std::uint16_t> port;
	std::vector<std::string> allowed_countries;
	GeoPolicy geo_policy = GeoPolicy::block;
	std::optional<std::string> notify_user_id;	//許可国の外からの接続を知らせる相手
	std::optional<std::string> bug_report_channel_id;
	std::vector<NotionBoard> boards;
	std::vector<std::string> report_repos;
	std::vector<SpecRepo> spec_repos;
	std::vector<HubProject> projects;
	std::map<std::string, std::string> actio_users;	//Discord の ID → Actio の ID
	std::optional<std::string> actio_web_url;
	std::optional<std::string> praeforma_web_url;
	std::filesystem::path db_path;
};

//section は glabUnityHub 節 ($ で始まる注釈の鍵は読まない)。形が違えば std::invalid_argument
HubConfig resolve_config(const Json& section, const config::Env& env, const std::filesystem::path& directory);
//directory の concordia.config.json を読む。ファイルか節が無ければ空の節
HubConfig load_config(const config::Env& env, const std::filesystem::path& directory);

} // namespace concordia::unity_hub
