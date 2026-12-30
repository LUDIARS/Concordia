// Domain: runtime-orchestration
// 依頼窓口の組み立てと寿命 (計画の決定 44、P7h)。desk_requests の表と読む口は DB があればいつでも、
// 受付・人の操作・振り分け (Actio への登録と連合のタスク台帳への積み)・Discord の窓口は CONCORDIA_DESK=1 のときだけ。
// Cc は LLM のセッションを起こさない
#pragma once
#include "actio/runtime.hpp"
#include "agent_instructions/repository.hpp"
#include "config/env.hpp"
#include "control_cards/repository.hpp"
#include "desk/discord.hpp"
#include "desk/repository.hpp"
#include "desk/router.hpp"
#include "desk/service.hpp"
#include "federation/task_ledger.hpp"
#include "http/slow_lane.hpp"
#include "notify/discord_config.hpp"
#include "notify/discord_rest.hpp"
#include "projects/registry.hpp"
#include "shared/periodic.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

struct DeskRuntimeDeps {
	agent_instructions::InstructionRepository* muse = nullptr;
	std::vector<desk::DeskProject> muse_projects;
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;	//CONCORDIA_DESK=1
	const config::Env* env = nullptr;	//持ち主の確認に使う
	std::string web_base;	//Web の画面の場所 (公開ホストがあればそこ、無ければ待ち受けの場所)
	projects::ProjectCodesRepository* projects = nullptr;
	federation::TaskLedger* ledger = nullptr;	//無ければ Actio への登録で止まる
	control_cards::ControlCardRepository* cards = nullptr;
	actio::Runtime* actio = nullptr;
	//Discord の窓口。Gateway をつなぐときだけギルドが入る
	std::optional<std::string> guild_id;
	const notify::DiscordRest* rest = nullptr;
};

//Thread-safety: thread-safe (changed はどの糸からでも呼べる)。例外は作る・start・stop で、持ち主の 1 本の糸から呼ぶ。再入: 列の仕事から stop を呼ばない (自分の糸を待つ)
class DeskRuntime {
public:
	//表を整え、窓口を組み立てる。DB の失敗は例外 (どこで失敗したかを文に含む)
	explicit DeskRuntime(DeskRuntimeDeps deps);
	~DeskRuntime() { stop(); }
	DeskRuntime(const DeskRuntime&) = delete;
	DeskRuntime& operator=(const DeskRuntime&) = delete;

	desk::DeskService& service() { return *service_; }
	//Discord の窓口と、その投稿を受ける列。窓口を出さないときは nullptr
	desk::DeskDiscord* discord() { return discord_.get(); }
	http::SlowLane* lane() { return lane_.get(); }

	//依頼が変わった: カードとスレッドを合わせ、振り分けを前倒しする
	void changed(const desk::DeskRequest& request);
	void start();
	//振り分けを止めてから、窓口の列 (カードの同期・スレッドの知らせ) を送り終えて止める
	void stop();

private:
	std::unique_ptr<desk::DeskRepository> repo_;
	std::unique_ptr<desk::DeskService> service_;
	std::unique_ptr<desk::DeskRouter> router_;
	std::unique_ptr<desk::DeskDiscord> discord_;
	std::unique_ptr<notify::DiscordConfigRepository> config_;
	std::unique_ptr<http::SlowLane> lane_;
	std::unique_ptr<shared::Periodic> tick_;
	std::function<void(const desk::DeskRequest&)> changed_;
};

} // namespace concordia::app
