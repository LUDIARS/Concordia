// Domain: runtime-orchestration
// オートループの組み立てと寿命 (TS 版 src/bootstrap/auto-loop.ts。計画の決定 82、spec/feature/auto-loop-cc.md)。
// 読む口は DB と Actio があればいつでも。巡回 (20 秒ごと)・判断カード・切り替えの保存・日報は CONCORDIA_AUTO_LOOP=1 のときだけ。
// 旗を入れても、プロジェクトとカテゴリの切り替えは切のまま始まる。
// Thread-safety: 1 本の糸で作って止める。
#pragma once
#include "actio/runtime.hpp"
#include "auto_loop/actio_source.hpp"
#include "auto_loop/discord.hpp"
#include "auto_loop/loop.hpp"
#include "auto_loop/status.hpp"
#include "http/auto_loop_routes.hpp"
#include "http/slow_lane.hpp"
#include "settings/config_tables.hpp"
#include "shared/periodic.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

struct AutoLoopRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	settings::ConfigTables* config = nullptr;
	const projects::ProjectCodesRepository* projects = nullptr;
	actio::ActioRequest actio_request;
	std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)> actio_bindings;
	federation::TaskLedger* ledger = nullptr;	//旗が入のとき要る
	control_cards::ControlCardRepository* cards = nullptr;	//旗が入のとき要る
	ai::Caller* ai = nullptr;	//無ければ、点検は全部人に聞く
	std::optional<std::string> card_owner;	//CONCORDIA_AUTO_LOOP_OWNER
	std::string card_link;
	const notify::DiscordRest* discord = nullptr;	//日報の送り先。無ければ送らない
	std::function<void(const std::string&)> log;
	org::Clock clock;
};

class AutoLoopRuntime {
public:
	//表を整える。DB の失敗は例外
	explicit AutoLoopRuntime(AutoLoopRuntimeDeps deps);
	~AutoLoopRuntime() { stop(); }

	[[nodiscard]] http::AutoLoopRouteDeps routes();
	[[nodiscard]] notify::SlashCommand command(std::function<bool(const std::string& user_id)> allowed);
	[[nodiscard]] auto_loop::Store& store() { return *store_; }
	[[nodiscard]] std::string describe() const;
	void run_once();	//1 巡

	void start();
	//新しい作業を渡すのをやめる。AI の呼び出しを止める前に呼ぶ (止めたための失敗で、人に聞くカードを出さない)
	void halt() { halted_ = true; }
	void stop();

private:
	[[nodiscard]] auto_loop::Ports ports();
	[[nodiscard]] std::string submit(const auto_loop::TaskDetail& task, const std::string& provider, const std::optional<federation::TaskApproval>& approval) const;
	[[nodiscard]] int configured_limit() const;
	[[nodiscard]] auto_loop::EffectiveState effective() const;

	AutoLoopRuntimeDeps deps_;
	std::unique_ptr<auto_loop::Store> store_;
	auto_loop::ActioSource source_;
	std::atomic<bool> running_{false};
	std::atomic<bool> halted_{false};
	std::unique_ptr<auto_loop::Status> status_;
	std::unique_ptr<auto_loop::Loop> loop_;
	std::unique_ptr<auto_loop::Reporter> reporter_;
	std::unique_ptr<shared::Periodic> tick_;
	std::unique_ptr<shared::Periodic> reports_;
	http::SlowLane lane_{2, 8};	//状況のための一覧を裏で読む。ほかより先に止まる
};

} // namespace concordia::app
