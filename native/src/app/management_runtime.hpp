// CDGD のマネジメントの組み立てと寿命 (計画の決定 63、P9): 保存・払い出し・Discord のカード・dots 専用の入口。
// 読む口は DB があればいつでも、書く側と動く側は CONCORDIA_MANAGEMENT=1 のときだけ。
// Thread-safety: 1 本の糸で作って止める
#pragma once
#include "control_cards/repository.hpp"
#include "federation/task_ledger.hpp"
#include "http/management_remote.hpp"
#include "management/discord.hpp"
#include "management/dispatcher.hpp"
#include "nexus/session_view.hpp"
#include "org/store.hpp"
#include "shared/periodic.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

struct ManagementRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;	//同じファイルの新しい接続
	bool enabled = false;
	federation::TaskLedger* ledger = nullptr;	//無ければ払い出さず queued のまま
	org::Store* org_store = nullptr;	//部署の確認。無ければ部署付きの任務は断る
	nexus::ObservationStore* observations = nullptr;
	std::map<std::string, std::string> site_owners;
	control_cards::ControlCardRepository* cards = nullptr;	//管制カード (人の判断待ちの依頼)
	std::function<std::string(const std::string& path)> web_url;
	http::EnvRead env;	//dots 専用の入口の設定
	std::function<void(const std::string&)> log;
};

struct ManagementDiscordDeps {
	std::shared_ptr<const notify::DiscordRest> rest;
	std::string guild_id;
	std::string control_channel_id;	//遮断の知らせ
	std::function<bool(const std::string& user_id)> allowed;
};

class ManagementRuntime {
public:
	//表を整え、書く側が点いていれば動く側を組み立てる。DB の失敗は例外
	ManagementRuntime(ManagementRuntimeDeps deps, std::optional<ManagementDiscordDeps> discord);
	~ManagementRuntime();

	[[nodiscard]] management::Service& service() { return *service_; }
	//Discord のボタンの受け手 (無ければ nullptr)
	[[nodiscard]] management::DiscordCards* discord_cards() { return cards_.get(); }
	[[nodiscard]] std::string describe() const;	//起動の 1 行

	void start();
	void stop();

private:
	void make_dispatcher(const std::optional<ManagementDiscordDeps>& discord);
	void make_discord(const ManagementDiscordDeps& discord);
	void sync_control_cards();
	void start_remote();

	ManagementRuntimeDeps deps_;
	std::unique_ptr<management::Service> service_;
	std::unique_ptr<management::Dispatcher> dispatcher_;
	std::unique_ptr<management::DiscordCards> cards_;
	std::unique_ptr<http::ManagementRemoteApp> remote_app_;
	std::unique_ptr<lapilli::http::Server> remote_;
	std::unique_ptr<shared::Periodic> dispatch_tick_;
	std::unique_ptr<shared::Periodic> card_tick_;
};

} // namespace concordia::app
