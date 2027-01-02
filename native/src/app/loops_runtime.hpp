// Domain: runtime-orchestration
// ワークフローのループの見える化の組み立てと寿命 (計画の決定 89、spec/feature/workflow-loops.md)。旗 CONCORDIA_LOOPS は既定で入り、"0" で切る (項目11)。
//   - Cc の DB の台帳は 10 秒ごとに見る。ほかの接続の書き込みが無ければ読み直さず、時間で変わる物のために 1 分に 1 度だけ読む
//   - Revisor は別の糸で 60 秒ごとと、知らせが来たとき。答えが遅くても、ほかの物の読みを待たせない
//   - 書くのは loop_steps だけ。旗が切なら組み立てない (表も作らない)
// Thread-safety: 作る・connect・use_ana・start・stop は起動と停止の糸から。review_changed と、つないだ口はどの糸からも呼べる。
#pragma once
#include "http/routes.hpp"
#include "loops/readers.hpp"
#include "loops/watcher.hpp"
#include "pr/revisor.hpp"
#include "settings/config_tables.hpp"
#include "shared/periodic.hpp"

#include <lapilli/sqlite.hpp>

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace concordia::app {

struct LoopsRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;	//空なら std::runtime_error
	settings::ConfigTables* config = nullptr;
	std::function<std::vector<pr::LocalPr>()> reviews;	//Revisor の PR の一覧。空なら PR の審査は「使っていない」
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

class LoopsRuntime {
public:
	explicit LoopsRuntime(LoopsRuntimeDeps deps);
	~LoopsRuntime() { stop(); }

	//deps.monitor.sites と deps.nexus.owners を組み終えた後に 1 度だけ
	void connect(http::RouteDeps& deps);
	//運営エンジンの一覧 (GET /v1/ana/runs と同じ形)。start の前に 1 度だけ
	void use_ana(std::function<lapilli::json::Json()> runs) { ana_runs_ = std::move(runs); }
	void start();
	void stop();

	//制御口 (項目11、POST /v1/loops/control)。止める・進めるのは観測 (読み取りと loop_steps への記録) だけで、
	//元の台帳やワークフロー自体は変えない (決定 89 の読むだけを保つ)。
	//pause: 定期の読み取りを止める (写しは最後のまま)。resume: 再開し、すぐ 1 回読む。
	//advance: 止まっていても 1 回だけ読む。戻り値は今の状態 (paused・lastAdvanceAt)。
	lapilli::json::Json control(const std::string& action);
	[[nodiscard]] bool paused() const { return paused_.load(); }
	void review_changed() { reviews_.trigger(); }	//Revisor の知らせが来た

	//糸を待たずに 1 回見る (テストと、糸の中から)
	void look_at_ledgers();
	void look_at_reviews();

private:
	struct Timing {
		std::string boundary;
		std::int64_t checkpoint_minutes = 0;
		std::int64_t cron_limit_minutes = 0;
	};
	[[nodiscard]] Timing timing() const;
	[[nodiscard]] std::map<std::string, std::string> site_names() const;
	bool ledgers_moved(std::int64_t now_ms);
	void read_ledgers();
	loops::RunHistory history(const loops::Workflow& workflow, const loops::Item& item);

	LoopsRuntimeDeps deps_;
	org::Store tables_;	//元の台帳を読む接続。書かない
	gen5::SqliteGen5Store gen5_;
	loops::StepStore steps_;
	loops::Watcher watcher_;
	std::function<std::vector<nexus::MachineSite>()> sites_;
	std::function<lapilli::json::Json()> ana_runs_;
	std::atomic<bool> paused_{false};
	std::atomic<std::int64_t> last_advance_at_{0};
	std::int64_t version_ = -1;	//最後に読んだときの DB の版
	std::int64_t read_at_ = 0;
	std::int64_t swept_at_ = 0;
	shared::Periodic ledgers_;
	shared::Periodic reviews_;
};

} // namespace concordia::app
