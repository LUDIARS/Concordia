// Hub の組み立てと寿命 (TS 版 runtime.ts、計画の決定 67)。
//   - 2 秒ごとに失効と期限切れを見て、そのトークンの接続を切る
//   - 30 秒ごとに積まれた PR から仕様の下書きを作る (1 回に 20 件まで)
//   - Discord の投稿は 1 本の糸で順に購読者へ配る。抜けた人の接続は切る
// Thread-safety: 1 本の糸で作って止める。on_dispatch は Gateway の糸から呼んでよい
#pragma once
#include "http/slow_lane.hpp"
#include "shared/periodic.hpp"
#include "unity_hub/config.hpp"
#include "unity_hub/discord.hpp"
#include "unity_hub/server.hpp"

#include <functional>
#include <memory>
#include <string>

namespace concordia::unity_hub {

struct RuntimeDeps {
	HubConfig config;	//guild_id と port がある物 (port が 0 なら空いているポート)
	std::unique_ptr<HubStore> store;
	std::shared_ptr<const notify::DiscordRest> discord;
	ServiceHttp::Find find_service;
	Fetch fetch;
	pr::GhRun gh;
	actio::ActioRequest actio;
	ActioSprints::BindingOf binding_of;
	std::function<std::optional<std::string>(const std::string& name)> env;	//Notion の鍵
	std::function<std::int64_t()> now_ms;
	std::function<std::string()> new_uuid;
	std::function<void(const std::string&)> warn;
	std::chrono::milliseconds auth_timeout = kAuthTimeout;
};

class Runtime {
public:
	explicit Runtime(RuntimeDeps deps);
	~Runtime() { stop(); }
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	std::uint16_t start();
	void stop();
	void on_dispatch(const notify::GatewayDispatch& event);

private:
	void close_ended_tokens();
	void draft_specs();

	RuntimeDeps deps_;
	HubStore& store_;
	DiscordGuild guild_;
	ServiceHttp services_;
	Praeforma praeforma_;
	NotionBoards boards_;
	GithubIssues github_;
	ActioSprints sprints_;
	SpecDrafts specs_;
	Methods methods_;
	Authenticator authenticator_;
	GeoGuard geo_;
	Registry registry_;
	SessionDeps session_deps_;
	ReportEndpoint reports_;
	std::int64_t checked_ms_;	//失効をどこまで見たか (tick の糸だけが触る)
	http::SlowLane delivery_;
	shared::Periodic token_watch_;
	shared::Periodic spec_loop_;
	HubServer server_;
};

} // namespace concordia::unity_hub
