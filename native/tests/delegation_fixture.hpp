// Domain: service-delegation
// 委託の試験の土台: 提案・タスク台帳・委託の窓口を、製品と同じつなぎ方で 1 つの DB の上に組む。ランナーは試験が演じる。
#pragma once
#include "delegation/desk.hpp"
#include "federation/task_store.hpp"
#include "proposals/service.hpp"
#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace concordia::test {

using lapilli::Json;

class DelegationWorld {
public:
	std::atomic<std::int64_t> now{1'000'000};
	std::function<void(const delegation::Delegation&)> changed;
	bool ledger_open = true;	//偽なら、承認しても台帳に積めない
	std::unique_ptr<federation::TaskLedger> ledger;
	std::unique_ptr<proposals::Service> proposals;
	std::unique_ptr<delegation::Desk> desk;

	DelegationWorld() {
		std::filesystem::create_directories(dir_);
		open();
	}
	~DelegationWorld() {
		close();
		std::error_code ignored;
		std::filesystem::remove_all(dir_, ignored);
	}
	DelegationWorld(const DelegationWorld&) = delete;
	DelegationWorld& operator=(const DelegationWorld&) = delete;

	//Concordia の再起動
	void restart() {
		close();
		open();
	}

	delegation::Submission request(const std::string& key = "k-1") const {
		return {"actio", key, "actio", "棚を直す", "棚の並びを直してください。\n終わったら PR を出す。", "actio:execution:1", federation::TaskDataClass::Internal};
	}
	//承認を待つ提案
	std::string proposal_of(const std::string& title = "棚を直す") {
		for (const auto& row : proposals::list_proposals(*store_, {})) {
			if (row.at("title") == Json(title)) return row.at("id").get<std::string>();
		}
		return "";
	}
	Json proposal(const std::string& id) { return proposals::find_proposal(*store_, id).value(); }
	proposals::RunOutcome approve(const std::string& proposal_id) {
		auto out = proposals->run(proposal_id, Json{{"commander", "claude"}}, proposals::OwnerProof::admin_token);
		desk->sync();
		return out;
	}

	//承認を書いた所で止まった形にする
	void force_approved(const std::string& proposal_id) {
		store_->write([&](org::Tx& tx) { return tx.exec("UPDATE launch_proposals SET state='approved',launched_session_id=NULL WHERE id=?", {proposal_id}); });
	}

	// ---- ランナー ----

	//空きを 1 つ名乗り、渡された物を返す
	std::optional<federation::TaskAssignment> claim(const std::string& runner = "runner-a", federation::TaskDataClass max = federation::TaskDataClass::Internal) {
		federation::TaskClaimFrame frame;
		frame.request_id = "c-1";
		frame.capacity = 1;
		frame.capabilities = {federation::RunnerKind::Personal, {"claude"}, {"Ac"}, {federation::TaskContract::Subscription}, max};
		ledger->handle_frame(runner, frame);
		desk->sync();
		return std::exchange(assigned_, std::nullopt);
	}
	void verdict(const federation::TaskAssignment& assignment, federation::TaskVerdict value, const std::string& reason, const std::string& runner = "runner-a") {
		ledger->handle_frame(runner, federation::TaskVerdictFrame{assignment.assignment_id, value, reason});
		desk->sync();
	}
	void result(const federation::TaskAssignment& assignment, federation::TaskOutcome value, const std::string& summary, std::optional<std::string> url = std::nullopt,
		const std::string& runner = "runner-a") {
		ledger->handle_frame(runner, federation::TaskResultFrame{assignment.assignment_id, value, summary, std::move(url), std::nullopt});
		desk->sync();
	}

private:
	lapilli::sqlite::Database database() const { return lapilli::sqlite::Database::open((dir_ / "cc.db").string(), {.create = true}); }

	void open() {
		tasks_ = std::make_unique<federation::TaskStore>(database());
		federation::TaskLedgerDeps deps;
		deps.send = [this](const std::string&, const federation::Frame& frame) {
			if (const auto* assign = std::get_if<federation::TaskAssignFrame>(&frame); assign && !assign->assignments.empty()) assigned_ = assign->assignments.front();
			return true;
		};
		deps.now = [this] { return now.load(); };
		deps.save = [this](const std::vector<const federation::LedgerTask*>& changed_tasks) { tasks_->save(changed_tasks); };
		deps.forget = [this](const std::vector<std::string>& ids) { tasks_->forget(ids); };
		deps.saved = tasks_->load({});
		ledger = std::make_unique<federation::TaskLedger>(std::move(deps));

		auto db = database();
		proposals::ensure_schema(db);
		store_ = std::make_unique<org::Store>(std::move(db), proposals::integer_columns());
		proposals::ServicePorts ports;
		ports.submit = [this](const federation::SubmitTaskInput& input) {
			if (!ledger_open) throw std::runtime_error("台帳が使えません");
			return ledger->submit(input).task_id;
		};
		ports.find_task = [this](const std::string& origin) -> std::optional<std::string> {
			const auto task = ledger->find(origin);
			return task ? std::optional(task->task_id) : std::nullopt;
		};
		ports.data_class = [this](const std::string& key) { return desk->data_class(key); };
		ports.project_code = [](const std::string& name) { return std::optional(name); };
		proposals = std::make_unique<proposals::Service>(*store_, org::Clock{[this] { return now.load(); }, shared::random_uuid}, std::move(ports));

		auto desk_db = database();
		delegation::ensure_schema(desk_db);
		delegation::DeskPorts desk_ports;
		desk_ports.now_ms = [this] { return now.load(); };
		desk_ports.propose = [this](const proposals::Draft& draft) { return proposals->create(draft); };
		desk_ports.proposal = [this](const std::string& id) { return proposals::find_proposal(*store_, id); };
		desk_ports.withdraw_proposal = [this](const std::string& id, const std::string& reason) { return proposals->withdraw(id, reason); };
		desk_ports.project_code = [](const std::string& name) { return name == "actio" || name == "Ac" ? std::optional<std::string>("Ac") : std::nullopt; };
		desk_ports.task = [this](const std::string& origin) { return ledger->find(origin); };
		desk_ports.withdraw_task = [this](const std::string& id) { return ledger->withdraw(id); };
		desk_ports.changed = [this](const delegation::Delegation& item) {
			if (changed) changed(item);
		};
		desk = std::make_unique<delegation::Desk>(std::move(desk_db), std::move(desk_ports));
	}
	void close() {
		desk.reset();
		proposals.reset();
		store_.reset();
		ledger.reset();
		tasks_.reset();
	}

	const std::filesystem::path dir_ = std::filesystem::temp_directory_path() / ("cc-delegation-" + shared::random_uuid());
	std::unique_ptr<federation::TaskStore> tasks_;
	std::unique_ptr<org::Store> store_;
	std::optional<federation::TaskAssignment> assigned_;
};

} // namespace concordia::test
