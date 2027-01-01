// Domain: runtime-orchestration
// 定時ジョブの組み立てと寿命 (TS 版 src/scheduler/{cron-scheduler,agent-dispatch*,agent-fallback,agent-result-intake}.ts と
// agent-jobs/kaizen-runtime.ts。計画の決定 71「定時ジョブはリトライで」)。1 分ごとに次の順で動く:
//   1. 前の見回りから今までに来た予定を、宛先のあるジョブだけ指令にする (落ちていた間の分は出さない)
//   2. 結果の返らない指令を、同じ ID のまま送り直す。3 回で返らなければ失敗として閉じる
//   3. 終わった指令の結果を管制チャンネルへ出し、提案を登録する。届くまでは次の回でやり直す
// TS 版との違い: 代わりの委託は起こさない。旗 CONCORDIA_CRON_AGENTS=1 のときだけ動く。
// Thread-safety: 1 本の糸で作って止める。tick は見回りの糸 (テストでは直に呼ぶ)
#pragma once
#include "config/env.hpp"
#include "control_cards/repository.hpp"
#include "cron/instructions.hpp"
#include "cron/jobs.hpp"
#include "http/cron_job_routes.hpp"
#include "http/instruction_entrance.hpp"
#include "http/instruction_routes.hpp"
#include "proposals/domain.hpp"
#include "shared/periodic.hpp"

#include <vector>

namespace concordia::app {

struct CronRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	settings::ConfigTables* config = nullptr;
	const config::Env* env = nullptr;
	cron::Sources sources;	//last_summary・mail_sweep・kaizen_facts は、空ならここで入れる
	std::function<lapilli::json::Json()> sweep_mail;	//メールの取り込みを 1 回頼む
	control_cards::ControlCardRepository* cards = nullptr;
	std::function<void(const proposals::Draft& draft)> propose;	//無ければ、提案は判断のカードにする
	std::function<bool(const std::string& text)> post;	//管制チャンネルへ。無ければ記録だけ
	std::function<std::int64_t()> now;
	std::function<std::string()> random;	//6 桁の hex
	std::function<void(const std::string&)> log;
};

class CronRuntime {
public:
	explicit CronRuntime(CronRuntimeDeps deps);
	~CronRuntime() { stop(); }

	[[nodiscard]] http::CronJobRouteDeps routes() const { return {deps_.enabled, deps_.config}; }
	//指令の口を、入口の確認 (SSO) より前に足す。旗が切なら何も足さない
	[[nodiscard]] lapilli::http::Handler wrap(lapilli::http::Handler next);
	[[nodiscard]] http::InstructionRouteDeps instruction_routes();
	[[nodiscard]] cron::Instructions& instructions() { return instructions_; }

	//公開の入り口の後ろに置く専用の口を開く。設定が無ければ 0。設定の誤りと、開けないときは throw する
	std::uint16_t open_entrance();

	void start();
	void stop();
	void tick();

private:
	struct Fire {
		const cron::Job* job = nullptr;
		std::int64_t at = 0;
		int tries = 0;
		std::int64_t next = 0;	//次に材料を集める時刻
	};
	[[nodiscard]] bool workflow_on() const;
	void collect(std::int64_t now);
	void fire(std::int64_t now);
	void redeliver();
	void settle();
	bool post(const std::string& text);
	std::string report(const cron::Job* job, const lapilli::json::Json& row);
	void open_card(const std::string& key, const std::string& project, const std::string& summary);

	CronRuntimeDeps deps_;
	org::Store store_;
	cron::Instructions instructions_;
	std::int64_t checked_ = 0;	//ここまでの予定は見た
	std::vector<Fire> fires_;
	std::vector<std::string> notices_;	//管制に届いていない知らせ
	std::unique_ptr<shared::Periodic> tick_;
	std::unique_ptr<http::InstructionEntrance> entrance_;	//最初に止める
};

} // namespace concordia::app
