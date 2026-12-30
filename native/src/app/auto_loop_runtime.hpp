// Domain: runtime-orchestration
// オートループの状態の組み立てと寿命 (計画の決定 87、spec/feature/auto-loop-cc.md)。ループは各自の Nexus が回す。
// 表は DB があれば作り、読む口と掃除は旗が切でも動く。受ける口と日報は CONCORDIA_NEXUS_LOOP=1 のときだけ。
// Thread-safety: 作る・connect・start・stop は起動と停止の糸から。つないだ口はどの糸からも呼べる (Store が守る)。
#pragma once
#include "auto_loop/reporter.hpp"
#include "auto_loop/store.hpp"
#include "http/routes.hpp"
#include "notify/discord_rest.hpp"
#include "projects/registry.hpp"
#include "settings/config_tables.hpp"
#include "shared/periodic.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <string>

namespace concordia::app {

struct AutoLoopRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;	//空なら DB は無い。旗が入なら std::runtime_error
	bool enabled = false;	//CONCORDIA_NEXUS_LOOP=1
	std::function<bool(const std::string&)> settings_approved;	//拠点のオートループを、持ち主が認めているか。旗が入なのに空なら std::runtime_error
	settings::ConfigTables* config = nullptr;
	const projects::ProjectCodesRepository* projects = nullptr;
	const notify::DiscordRest* discord = nullptr;	//日報の送り先。無ければ送らない
	std::function<void(const std::string&)> log;
	org::Clock clock;
};

class AutoLoopRuntime {
public:
	explicit AutoLoopRuntime(AutoLoopRuntimeDeps deps);
	~AutoLoopRuntime() { stop(); }

	//deps.nexus (拠点の登録簿・持ち主・返事の写し)・deps.monitor.sites・deps.federation_sites を組み終えた後に 1 度だけ呼ぶ
	void connect(http::RouteDeps& deps);
	void start();
	void stop();

private:
	AutoLoopRuntimeDeps deps_;
	std::unique_ptr<auto_loop::Store> store_;
	std::unique_ptr<auto_loop::Reporter> reporter_;
	std::unique_ptr<shared::Periodic> reports_;
	std::unique_ptr<shared::Periodic> sweeper_;
};

} // namespace concordia::app
