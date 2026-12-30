// Domain: runtime-orchestration
// 閉じたチャンネル (個人相談 /hideout・報告用) の組み立てと寿命 (計画の決定 65、P9)。CONCORDIA_PRIVATE_ROOMS=1 のときだけ作る。
// Thread-safety: 1 本の糸で作って止める
#pragma once
#include "http/private_channel_routes.hpp"
#include "http/slow_lane.hpp"
#include "notify/discord_config.hpp"
#include "private_rooms/hideout.hpp"
#include "private_rooms/reports.hpp"
#include "shared/periodic.hpp"

#include <memory>

namespace concordia::app {

struct PrivateRoomsDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	std::shared_ptr<const teams::Guild> guild;	//本社のサーバー
	org::Clock clock;
	std::function<std::vector<std::string>()> roster;	//個人相談を見られる名簿の人 (サーバーにいるかは問わない)
	std::function<std::optional<std::string>()> default_viewer;
	std::function<void(const std::string&)> log;
};

class PrivateRooms {
public:
	//表を整える。DB の失敗は例外
	explicit PrivateRooms(PrivateRoomsDeps deps);
	~PrivateRooms() { stop(); }

	[[nodiscard]] http::PrivateChannelRouteDeps routes();
	[[nodiscard]] notify::SlashCommand command();

	void start();	//途中で止まった部屋を続け、作るのを待つ行を見る
	void stop();

private:
	private_rooms::CategoryMemory category(const char* key, const char* fallback = nullptr);
	void work();

	PrivateRoomsDeps deps_;
	notify::DiscordConfigRepository config_;
	private_rooms::ReportRooms reports_;
	private_rooms::HideoutStore hideouts_;
	private_rooms::HideoutService service_;
	bool recovered_ = false;	//tick の糸だけが触る
	http::SlowLane lane_{1, 16};	///hideout の仕事
	shared::Periodic tick_;
};

} // namespace concordia::app
