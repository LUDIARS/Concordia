// Domain: runtime-orchestration
// Director の組み立てと寿命 (TS 版 src/director/patrol-runtime.ts と、Bot の状態カード。計画の決定 71)。状態の記録と判定だけを行う。
//   見回り: 30 分ごと。進行中の工程の参照先を見て、済み・止まりを記録し、人の判断が要るときは管制チャンネルへ (案件と理由ごとに 1 日 1 回)
//   状態カード: 案件の状態が変わったら、チームの目標の面の 1 通を書き直す
// TS 版との違い: 工程の起動・問診・セッションへの指示は行わない。セッションは起こさない。
// 見回りとカードは CONCORDIA_DIRECTOR=1 のときだけ。読む口は DB があればいつでも。
// Thread-safety: 1 本の糸で作って止める。patrol は見回りの糸 (テストでは直に呼ぶ)
#pragma once
#include "config/env.hpp"
#include "director/patrol.hpp"
#include "federation/task_ledger.hpp"
#include "http/director_routes.hpp"
#include "http/slow_lane.hpp"
#include "settings/config_tables.hpp"
#include "shared/periodic.hpp"
#include "teams/guild.hpp"

#include <map>
#include <set>

namespace concordia::app {

struct DirectorRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	settings::ConfigTables* config = nullptr;	//機能の入り切り (workflow.director)
	const config::Env* env = nullptr;
	std::function<std::optional<federation::TaskView>(const std::string& id)> ledger_task;	//無ければ台帳は見ない
	std::optional<teams::Guild> guild;	//無ければカードを出さない
	std::function<bool(const std::string& text)> notify;	//管制チャンネルへ
	org::Clock clock;
	std::function<void(const std::string&)> log;
};

class DirectorRuntime {
public:
	explicit DirectorRuntime(DirectorRuntimeDeps deps);
	~DirectorRuntime() { stop(); }
	[[nodiscard]] http::DirectorRouteDeps routes() { return {deps_.enabled, &service_, deps_.log}; }
	void start();
	void stop();
	void patrol();	//1 巡
	void update_card(const std::string& case_id);

private:
	[[nodiscard]] bool workflow_on() const;
	void patrol_team(const std::string& team_id);
	std::optional<std::string> run_status(const std::string& run_id);
	void escalate(const director::CaseView& view, const std::string& reason, const std::string& detail);

	DirectorRuntimeDeps deps_;
	org::Store store_;
	http::SlowLane lane_{1, 256};	//カードは 1 本で順に書く (同じ案件のカードを二重に出さない)
	director::Service service_;
	struct Escalation {
		std::string day;
		std::string unsent;	//管制に届かなかった文。次の見回りで送り直す
	};
	std::map<std::string, Escalation> escalated_;	//案件:理由
	std::unique_ptr<shared::Periodic> tick_;
};

} // namespace concordia::app
