// Domain: ana-engine
// 運営エンジンの組み立てと寿命。台帳・登録簿・エンジン・提供者・通信の受け口を持ち、進める糸を回す。
//   - 本人の区間ごとの委譲を出す口が Cernere に無いので、委譲は常に「無し」。本人の操作が要る主題は再認証待ちで止まる
//   - サービス間通信の資格を発行・検証する口も無いので、wire の提供者へは何も送らず、受け口は全部の要求を断る
//   - 承認つきの書込は、どのサービスにも開かない (U16)
//   - Thread-safety: thread-safe。start の後は、公開の関数を複数の糸から呼んでよい
#pragma once
#include "ana/connect/actio_basis.hpp"
#include "ana/connect/agent_runs.hpp"
#include "ana/connect/agent_tasks.hpp"
#include "ana/connect/job_runs.hpp"
#include "ana/engine/engine.hpp"
#include "ana/ledger/sqlite_store.hpp"
#include "ana/surface/config.hpp"
#include "ana/wire/tls_server.hpp"
#include "ana/workflows/book.hpp"
#include "control_cards/repository.hpp"
#include "http/slow_lane.hpp"
#include "pr/revisor.hpp"
#include "shared/periodic.hpp"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace concordia::ana::wire {
class TlsClient;
}
namespace concordia::ana {
class RevisorProvider;
}

namespace concordia::ana::surface {

//Cc の側から借りる口。Runtime より長く生きること
struct RuntimeDeps {
	std::function<std::string()> revisor_base_url;	//解決できなければ throw
	pr::RevisorFetch revisor_fetch;	//空なら普通の HTTP
	federation::TaskLedger* tasks = nullptr;	//連合の口を立てていなければ空
	nexus::ObservationStore* observations = nullptr;
	session_runs::Ledger* jobs = nullptr;	//クラウドと各環境で 1 回だけ動かす台帳。動かしていなければ空
	std::string owner;	//Cc の持ち主の利用者 ID。組織なら空
	control_cards::ControlCardRepository* cards = nullptr;	//空ならカードを作らない
	std::function<std::expected<ActioBasis, BasisFailure>(const TaskRef&)> basis;
	std::string web_base;	//カードのリンクの頭
	bool loops_page = false;	//画面 /loops がある (上の帯に道を出す)
	bool fronts_page = false;	//画面 /fronts がある (同上)
	bool joins_page = false;	//画面 /joins がある (同上)
	//管制ビューの中身 (control_view/board.hpp の形)。ended は、運営エンジンのその実行が終わったか。空なら、何も受けていない
	std::function<Json(const std::function<bool(const std::string& run)>& ended)> control;
	std::vector<ProviderEntry> providers;	//設定のほかに足す提供者
	std::function<std::int64_t()> now;	//空なら壁時計
	std::function<void(const std::string&)> log;
};

//画面に出す提供者の様子
struct ServiceStatus {
	ServiceRegistry::ServiceView view;
	std::set<std::string> projects;
	bool writes_open = false;	//書込を頼めるか
	bool registered = false;	//書込に、段ごとの人の判断が要らない (人の登録が範囲を縛る)
	std::string note;	//今は使えない事情。無ければ空
};

class Runtime {
public:
	//台帳を開き、提供者を登録して、内蔵の提供者の宣言を取る。できなければ例外
	Runtime(Config config, RuntimeDeps deps);
	~Runtime();
	Runtime(const Runtime&) = delete;
	Runtime& operator=(const Runtime&) = delete;

	//担当を引き継ぎ、受け口を開き、進める糸を回す。できなければ例外
	void start();
	//台帳の担当になる (start が呼ぶ)。前の担当は進められなくなるので、Cc の待ち受けを始められた後に呼ぶ
	void take_over();
	//重ねて呼んでよい。提供者への呼び出しの途中なら、それが戻るのを待つ
	void stop();

	[[nodiscard]] const Config& config() const { return config_; }
	Json control();
	Engine& engine() { return *engine_; }
	http::SlowLane& lane() { return lane_; }
	std::int64_t now() const { return deps_.now(); }
	[[nodiscard]] bool loops_page() const { return deps_.loops_page; }
	[[nodiscard]] bool fronts_page() const { return deps_.fronts_page; }
	[[nodiscard]] bool joins_page() const { return deps_.joins_page; }
	void log(const std::string& message) const { deps_.log(message); }
	void read(const std::function<void(LedgerTx&)>& body) { store_->transact(body); }
	std::shared_ptr<const Action> action(const Pin& pin) const { return services_.action(pin); }
	std::vector<ServiceStatus> services() const;
	std::expected<Pin, std::string> resolve(const std::string& project, const std::string& subject) const { return services_.resolve(project, subject); }
	//画面で作ったワークフロー。設定で開いていなければ空
	workflows::Book* workflows() { return book_.get(); }
	const workflows::Book* workflows() const { return book_.get(); }
	//実装の候補に必ず通す検査。画面からの登録を開いていなければ空
	workflows::Gates* gates() { return gates_.get(); }
	std::optional<AgentRunView> agent_run(const std::string& execution);
	std::optional<JobRunView> job_run(const std::string& execution) { return jobs_ ? jobs_->view(execution) : std::nullopt; }
	//段に入れられる、登録した仕事
	std::optional<JobRunView> last_job(const std::string& project, const std::string& run) { return jobs_ ? jobs_->last_of(config_.tenant, project, run) : std::nullopt; }
	//外のエージェントに頼んだ段の様子・返事と、頼んでよい相手
	std::optional<AgentTaskView> agent_task(const std::string& execution) { return tasks_ ? tasks_->view(execution) : std::nullopt; }
	std::optional<AgentTaskView> last_reply(const std::string& project, const std::string& run) { return tasks_ ? tasks_->last_reply(config_.tenant, project, run) : std::nullopt; }
	std::optional<AgentTaskReply> task_reply(const std::string& execution) { return tasks_ ? tasks_->reply(execution) : std::nullopt; }
	const AgentTaskRules* task_rules() const { return tasks_ ? &tasks_->rules() : nullptr; }
	Json job_presets() const { return jobs_ ? ana::job_presets(*deps_.jobs) : Json::array(); }
	std::expected<ActioBasis, BasisFailure> basis(const TaskRef& ref) const;

	//人の操作の後に、次の回を待たずに進める
	void wake() { driver_.trigger(); }
	//1 回り進める (進める糸が呼ぶ)
	void tick();
	//カードを台帳に合わせる (同上)。前と同じ中身なら、1 分に 1 度だけ書き直す
	void sync_cards();

private:
	void add_builtin();
	void add_jobs();
	void add_tasks();
	void add_wire();
	void add(ProviderEntry entry, std::string note = {});
	void refresh(const std::string& service);
	//働きかけを、実行の記録から引く (内蔵の提供者に渡す)
	std::string owner_of(const std::string& written, const char* provider) const;
	[[nodiscard]] bool started_by(const std::string& run, const std::string& owner);
	std::optional<session_runs::WorkflowAttempt> place_of(const std::string& kick);
	std::optional<std::string> text_of(const std::string& kick, const std::string& hash);
	void look_at_publication(const Work& work, const std::string& pr);
	std::optional<RegisteredRemote> remote_of(const std::string& work_id);
	CallResult<ReportEventReply> receive(const wire::VerifiedCaller& caller, const ReportEventRequest& event);

	Config config_;
	RuntimeDeps deps_;
	std::unique_ptr<SqliteLedgerStore> store_;
	ServiceRegistry services_;
	std::unique_ptr<DelegationVault> vault_;
	std::shared_ptr<AgentRuns> agents_;
	std::shared_ptr<JobRuns> jobs_;
	std::shared_ptr<AgentTasks> tasks_;
	std::shared_ptr<RevisorProvider> revisor_;
	struct Extra {
		std::set<std::string> projects;
		std::string note;
	};
	std::map<std::string, Extra> extras_;	//サービス → 登録のときに決まったこと。作った後は変えない
	std::vector<std::shared_ptr<wire::TlsClient>> links_;
	std::atomic<bool> stopping_ = false;
	std::vector<control_cards::CardSourceItem> shown_;	//最後に写したカードの元
	std::int64_t shown_at_ = 0;
	std::unique_ptr<Engine> engine_;
	std::unique_ptr<workflows::Book> book_;
	std::unique_ptr<workflows::Gates> gates_;
	std::unique_ptr<wire::TlsServer> server_;
	shared::Periodic cards_;
	shared::Periodic driver_;
	shared::Periodic refresher_;
	http::SlowLane lane_;
};

//公開の証跡が揃ったか (engine の完了条件)
GateVerdict judge_completion(const PublicationBundle& bundle);

} // namespace concordia::ana::surface
