// Domain: runtime-orchestration
// デイリーゴールの組み立てと寿命 (TS 版 src/bootstrap/daily-goal-run.ts。計画の決定 71、P9)。
// 読む口は DB があればいつでも。投稿の受付・確認・締切・Discord への配達は CONCORDIA_DAILY_GOALS=1 のときだけ。
// Thread-safety: 1 本の糸で作って止める。on_dispatch は Gateway の糸から呼ぶ (重い仕事は列へ回す)
#pragma once
#include "actio/runtime.hpp"
#include "admin/admin_settings.hpp"
#include "chat_relay/surface.hpp"
#include "daily_goals/discord.hpp"
#include "daily_goals/evidence.hpp"
#include "http/daily_goal_routes.hpp"
#include "http/slow_lane.hpp"
#include "notify/discord_gateway_session.hpp"
#include "pr/records.hpp"
#include "pr/revisor.hpp"
#include "projects/registry.hpp"
#include "shared/periodic.hpp"
#include "staff/repository.hpp"
#include "thinking/desk.hpp"

namespace concordia::app {

struct DailyGoalRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	const config::Env* env = nullptr;
	settings::ConfigTables* config = nullptr;	//確認の間隔・業務日の境界・知らせの時刻・機能の入り切り
	const projects::ProjectCodesRepository* projects = nullptr;
	pr::PrRecordsRepository* pull_requests = nullptr;
	pr::RevisorLocalPrReader revisor;	//審査中と済んだ local PR
	actio::Runtime* actio = nullptr;
	staff::StaffRepository* staff = nullptr;
	thinking::Desk* desk = nullptr;	//考える仕事を頼む口
	std::string memoria_url;
	daily_goals::JournalFetch fetch;	//Memoria への要求。空なら本物
	std::function<void(const std::string&)> log;
};

struct DailyGoalDiscordDeps {
	std::shared_ptr<const notify::DiscordRest> rest;
	std::string guild_id;
};

class DailyGoalRuntime {
public:
	//表を整える。DB の失敗は例外
	DailyGoalRuntime(DailyGoalRuntimeDeps deps, std::optional<DailyGoalDiscordDeps> discord);
	~DailyGoalRuntime() { stop(); }

	[[nodiscard]] http::DailyGoalRouteDeps routes();
	[[nodiscard]] std::string describe() const;
	//このチャンネルの投稿なら受けて true (ほかの受け口へ回さない)
	bool on_dispatch(const notify::GatewayDispatch& dispatch);
	bool press(const notify::ComponentInteraction& interaction);

	void start();
	void stop();

private:
	[[nodiscard]] std::optional<std::string> setting(settings::SettingStore store, const std::string& key) const;
	[[nodiscard]] bool workflow_on() const;
	[[nodiscard]] std::optional<daily_goals::ProjectTarget> project(const std::string& name) const;
	[[nodiscard]] std::string task_status(const std::string& repo_path, const std::string& task_id) const;
	daily_goals::EvidencePorts evidence_ports() const;
	daily_goals::Ports ports();
	void save_channel(const std::string& channel_id) const;

	DailyGoalRuntimeDeps deps_;
	std::optional<DailyGoalDiscordDeps> discord_;
	org::Store store_;
	daily_goals::Service service_;
	std::unique_ptr<daily_goals::DiscordSurface> surface_;
	std::unique_ptr<chat_relay::ChannelPlaces> places_;	//スレッドの親
	std::unique_ptr<http::SlowLane> lane_;	//投稿を順に読む
	std::unique_ptr<shared::Periodic> tick_;
	std::unique_ptr<shared::Periodic> answers_;	//頼んだ読み取りと判定を見に行く
	std::unique_ptr<shared::Periodic> delivery_;
};

} // namespace concordia::app
