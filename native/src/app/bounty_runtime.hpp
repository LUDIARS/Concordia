// Domain: runtime-orchestration
// バグバウンティの組み立てと寿命 (TS 版 src/bootstrap/bounty-runtime.ts。計画の決定 64、P9)。
// 読む口は DB があればいつでも、受け付け・仕分け・知らせは CONCORDIA_BOUNTY=1 のときだけ。
// Thread-safety: 1 本の糸で作って止める
#pragma once
#include "bounty/actio.hpp"
#include "bounty/discord.hpp"
#include "federation/task_ledger.hpp"
#include "http/bounty_routes.hpp"
#include "nexus/session_view.hpp"
#include "org/registry.hpp"
#include "pr/records.hpp"
#include "projects/registry.hpp"
#include "settings/config_tables.hpp"
#include "shared/periodic.hpp"

#include <map>
#include <memory>
#include <mutex>

namespace concordia::app {

using lapilli::json::Json;

struct BountyRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	const projects::ProjectCodesRepository* projects = nullptr;
	org::Store* org_store = nullptr;	//子会社の確認。無ければ会社付きの報告は断る
	settings::ConfigTables* config = nullptr;	//hotfix の上限・権限者のチャンネル・Cocoiru の鍵
	const shared::SecretBox* box = nullptr;
	federation::TaskLedger* ledger = nullptr;	//無ければ仕分けを積めず、権限者の判定になる
	nexus::ObservationStore* observations = nullptr;
	std::map<std::string, std::string> site_owners;
	pr::PrRecordsRepository* pull_requests = nullptr;
	bounty::ActioPorts actio;	//repo_path は組み立てで埋める
	std::function<void(const std::string&)> log;
};

struct BountyDiscordDeps {
	std::shared_ptr<const notify::DiscordRest> rest;
	std::string guild_id;
	std::function<bool(const std::string& user_id)> is_authority;	//本社の管理職以上
	std::function<notify::DiscordRest(const std::string& token)> rest_for_token;	//子会社の Bot
};

class BountyRuntime {
public:
	//表を整える。DB の失敗は例外
	BountyRuntime(BountyRuntimeDeps deps, std::optional<BountyDiscordDeps> discord);
	~BountyRuntime() { stop(); }

	[[nodiscard]] http::BountyRouteDeps routes();
	//配備の知らせに載せる「解決したバグ報告」の節
	std::string resolved_section(const std::string& project, const std::string& code, const std::string& hash, const std::vector<std::string>& pull_requests);
	//Discord の /bug (書く側と Bot があるときだけ)
	[[nodiscard]] std::optional<bounty::DiscordDeps> discord_deps();
	[[nodiscard]] std::string describe() const;

	void start();
	void stop();

private:
	bounty::IntakePorts intake_ports() const;
	bounty::FlowPorts flow_ports();
	std::vector<bounty::Project> registered() const;
	std::optional<std::string> setting(settings::SettingStore store, const std::string& key) const;
	std::vector<nexus::SessionView> sessions() const;
	std::optional<bounty::Run> find_run(const std::string& run_id);
	std::optional<std::string> pull_request_of_task(const Json& report) const;
	bool post(const std::string& channel_id, const std::optional<std::string>& company_id, const std::string& text, const std::optional<std::string>& mention) const;
	bool reply(const Json& report, const std::string& message);
	std::optional<std::string> cocoiru_key() const;
	void set_cocoiru_key(const std::optional<std::string>& key) const;
	void prepare_channel();

	BountyRuntimeDeps deps_;
	std::optional<BountyDiscordDeps> discord_;
	std::mutex runs_mutex_;
	std::map<std::string, std::string> runs_;	//走行 ID → 台帳のタスク ID。台帳もメモリの中なので、Cc の再起動で両方とも消える
	std::unique_ptr<bounty::Bounty> bounty_;
	std::unique_ptr<shared::Periodic> tick_;
};

} // namespace concordia::app
