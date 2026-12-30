// Domain: runtime-orchestration
// 起動の提案・本人の入口・朝のまとめの組み立て (計画の決定 70、P9-8)。
// 1 分ごとに、期限の過ぎた提案を expired にし、管制カードを合わせ、時刻が来ていれば朝のまとめを出す。
#pragma once
#include "actio/runtime.hpp"
#include "control_cards/repository.hpp"
#include "delegation/desk.hpp"
#include "federation/task_ledger.hpp"
#include "http/owner_entry_routes.hpp"
#include "http/proposal_routes.hpp"
#include "proposals/digest.hpp"
#include "settings/config_tables.hpp"
#include "shared/periodic.hpp"

namespace concordia::app {

struct ProposalRuntimeDeps {
	std::function<lapilli::sqlite::Database()> open_db;
	bool enabled = false;
	const projects::ProjectCodesRepository* projects = nullptr;
	control_cards::ControlCardRepository* cards = nullptr;
	settings::ConfigTables* config = nullptr;	//期限の日数・まとめの時刻と、最後に出した日
	federation::TaskLedger* ledger = nullptr;	//無ければ実行は launch_failed になる
	actio::Runtime* actio = nullptr;
	std::optional<std::string> widget_token;
	std::optional<std::string> remote_token;
	std::string control_url;	//<公開の URL>/control
	std::function<bool(const std::string& text)> post_control;	//管制チャンネルへの 1 通。無ければまとめと知らせは出さない
	bool service_delegations = false;	//ほかのサービスからの委託 (delegation/desk.hpp) を受ける。enabled と ledger が要る
	std::function<void(const std::string&)> log;
};

//Thread-safety: thread-safe (口・見回りの糸から呼べる)。例外は start と stop で、持ち主の 1 本の糸から呼ぶ。再入: stop を見回りの中から呼ばない (自分の糸を待つ)
class ProposalRuntime {
public:
	//表を整える。DB の失敗は例外
	explicit ProposalRuntime(ProposalRuntimeDeps deps);
	~ProposalRuntime() { stop(); }

	[[nodiscard]] http::ProposalRouteDeps routes();
	[[nodiscard]] http::OwnerEntryRouteDeps owner_entry();
	[[nodiscard]] bool has_proposal(const std::string& source_key) { return proposals::has_source_key(store_, source_key); }
	proposals::Created propose(const proposals::Draft& draft) { return service_.create(draft); }	//source_key で 1 件。定時ジョブの結果から
	[[nodiscard]] std::string describe() const;

	//受けないなら nullptr。start の前に、変化を受け取る口を observe_delegations で渡す
	[[nodiscard]] delegation::Desk* delegations() { return delegations_.get(); }
	void observe_delegations(std::function<void(const delegation::Delegation&)> observer) { delegation_changed_ = std::move(observer); }

	void start();
	void stop();

private:
	void tick();
	void sync_cards();
	[[nodiscard]] std::optional<std::string> setting(const std::string& key) const;
	[[nodiscard]] std::optional<std::string> project_code(const std::string& name) const;
	void open_delegations();
	http::OwnerTaskCreated create_task(const http::OwnerTask& task) const;

	ProposalRuntimeDeps deps_;
	org::Store store_;
	proposals::Service service_;
	proposals::DeviceKeys device_keys_;
	proposals::Once once_;
	std::unique_ptr<proposals::MorningDigest> digest_;
	std::mutex cards_mutex_;	//見回りと口の両方から合わせる
	std::unique_ptr<shared::Periodic> tick_;
	std::function<void(const delegation::Delegation&)> delegation_changed_;	//start の後は変えない
	std::unique_ptr<delegation::Desk> delegations_;
	std::shared_ptr<shared::Periodic> delegation_sync_;	//提案と台帳が変わるたびに起こす。台帳の側も持つ
};

} // namespace concordia::app
