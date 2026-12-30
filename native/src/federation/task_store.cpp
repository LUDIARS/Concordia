// Domain: federation
#include "federation/task_store.hpp"

#include <lapilli/json.hpp>

#include <stdexcept>
#include <utility>

namespace concordia::federation {

namespace {

using lapilli::Json;

constexpr const char* kCreate = R"SQL(CREATE TABLE IF NOT EXISTS federation_tasks (
    seq         INTEGER PRIMARY KEY AUTOINCREMENT,  -- 登録順
    task_id     TEXT    NOT NULL UNIQUE,
    state       TEXT    NOT NULL,
    created_at  INTEGER NOT NULL,
    updated_at  INTEGER NOT NULL,
    brief       TEXT,                               -- 依頼文。もう配らない行では null
    task_json   TEXT    NOT NULL                    -- ほかの項目
  ))SQL";

//状態の名前から値へ。知らない名前は例外
AssignmentState state_of(const std::string& name) {
	for (const auto state : {AssignmentState::Queued, AssignmentState::Leased, AssignmentState::Done, AssignmentState::Failed, AssignmentState::NeedsHuman,
			 AssignmentState::Rejected}) {
		if (name_of(state) == name) return state;
	}
	throw std::runtime_error("unknown state " + name);
}
template <class T>
T known(std::optional<T> value, const char* what) {
	if (!value) throw std::runtime_error(std::string("unknown ") + what);
	return *value;
}

template <class T>
void put(Json& out, const char* key, const std::optional<T>& value) {
	if (value) out[key] = *value;
}
template <class T>
std::optional<T> get(const Json& from, const char* key) {
	const auto it = from.find(key);
	return it == from.end() ? std::nullopt : std::optional(it->template get<T>());
}

Json json_of(const LedgerTask& task) {
	const auto& record = task.record;
	Json out{{"stage", name_of(task.stage)}, {"project", task.project}, {"provider", task.provider}, {"dataClass", name_of(task.data_class)},
		{"untrusted", task.untrusted_input}, {"attempts", record.attempts}, {"resultUnknown", record.result_unknown}, {"declinedBy", Json::array()}};
	put(out, "origin", task.origin);
	put(out, "assignment", record.assignment_id);
	put(out, "runner", record.runner_id);
	put(out, "leaseExpiresAt", record.lease_expires_at);
	if (record.settled) out["settled"] = Json{{"assignment", record.settled->assignment_id}, {"runner", record.settled->runner_id}};
	for (const auto& id : task.declined_by) out["declinedBy"].push_back(id);
	if (task.verdict) out["verdict"] = Json{{"verdict", task.verdict->verdict}, {"reason", task.verdict->reason}};
	if (task.result) {
		Json result{{"outcome", task.result->outcome}, {"summary", task.result->summary}};
		put(result, "url", task.result->result_url);
		if (task.result->usage) result["usage"] = Json{{"input", task.result->usage->input_tokens}, {"output", task.result->usage->output_tokens}};
		out["result"] = std::move(result);
	}
	if (task.approval) {
		out["approval"] = Json{{"card", task.approval->card_id}, {"scope", name_of(task.approval->scope)}, {"answer", task.approval->answer},
			{"by", task.approval->approved_by}, {"at", task.approval->approved_at}};
	}
	return out;
}

LedgerTask task_of(std::string task_id, const std::string& state, std::string brief, const Json& from) {
	LedgerTask out;
	auto& record = out.record;
	record.task_id = std::move(task_id);
	record.state = state_of(state);
	record.assignment_id = get<std::string>(from, "assignment");
	record.runner_id = get<std::string>(from, "runner");
	record.lease_expires_at = get<std::int64_t>(from, "leaseExpiresAt");
	record.attempts = from.at("attempts").get<int>();
	record.result_unknown = from.at("resultUnknown").get<bool>();
	if (const auto settled = get<Json>(from, "settled")) record.settled = SettledLease{settled->at("assignment").get<std::string>(), settled->at("runner").get<std::string>()};
	out.stage = known(parse_stage(from.at("stage").get<std::string>()), "stage");
	out.project = from.at("project").get<std::string>();
	out.provider = from.at("provider").get<std::string>();
	out.data_class = known(parse_data_class(from.at("dataClass").get<std::string>()), "data class");
	out.untrusted_input = from.at("untrusted").get<bool>();
	out.brief = std::move(brief);
	out.origin = get<std::string>(from, "origin");
	for (const auto& id : from.at("declinedBy")) out.declined_by.insert(id.get<std::string>());
	if (const auto verdict = get<Json>(from, "verdict")) out.verdict = TaskVerdictView{verdict->at("verdict").get<std::string>(), verdict->at("reason").get<std::string>()};
	if (const auto result = get<Json>(from, "result")) {
		TaskResultView view{result->at("outcome").get<std::string>(), result->at("summary").get<std::string>(), get<std::string>(*result, "url"), std::nullopt};
		if (const auto usage = get<Json>(*result, "usage")) view.usage = TaskUsage{usage->at("input").get<std::int64_t>(), usage->at("output").get<std::int64_t>()};
		out.result = std::move(view);
	}
	if (const auto approval = get<Json>(from, "approval")) {
		out.approval = TaskApproval{approval->at("card").get<std::string>(), known(parse_approval_scope(approval->at("scope").get<std::string>()), "approval scope"),
			approval->at("answer").get<std::string>(), approval->at("by").get<std::string>(), approval->at("at").get<std::int64_t>()};
	}
	return out;
}

bool may_be_sent(const LedgerTask& task) {
	return task.record.state == AssignmentState::Queued || task.record.state == AssignmentState::Leased;
}

} // namespace

TaskStore::TaskStore(lapilli::sqlite::Database db) : db_(std::move(db)) { db_.exec(kCreate); }

std::vector<LedgerTask> TaskStore::load(const std::function<void(const std::string&)>& log) {
	const std::lock_guard lock(mutex_);
	auto rows = db_.prepare("SELECT task_id, state, created_at, updated_at, brief, task_json FROM federation_tasks ORDER BY seq");
	std::vector<LedgerTask> out;
	while (rows.step()) {
		const auto id = rows.column_text(0);
		try {
			auto task = task_of(id, rows.column_text(1), rows.column_optional<std::string>(4).value_or(""), lapilli::json::parse(rows.column_text(5)));
			task.created_at = rows.column_int64(2);
			task.updated_at = rows.column_int64(3);
			out.push_back(std::move(task));
		} catch (const std::exception& error) {
			if (log) log("federation_tasks " + id + " was left out because it cannot be read: " + error.what());
		}
	}
	return out;
}

void TaskStore::save(const std::vector<const LedgerTask*>& tasks) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto put_row = db_.prepare("INSERT INTO federation_tasks (task_id, state, created_at, updated_at, brief, task_json) VALUES (?, ?, ?, ?, ?, ?) "
							   "ON CONFLICT(task_id) DO UPDATE SET state = excluded.state, updated_at = excluded.updated_at, brief = excluded.brief, task_json = excluded.task_json");
	for (const LedgerTask* task : tasks) {
		put_row.reset();
		put_row.bind_all(task->record.task_id, std::string(name_of(task->record.state)), task->created_at, task->updated_at,
			may_be_sent(*task) ? std::optional(task->brief) : std::nullopt, lapilli::json::stringify(json_of(*task)));
		put_row.run();
	}
	tx.commit();
}

void TaskStore::forget(const std::vector<std::string>& task_ids) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto drop = db_.prepare("DELETE FROM federation_tasks WHERE task_id = ?");
	for (const auto& id : task_ids) {
		drop.reset();
		drop.bind_all(id);
		drop.run();
	}
	tx.commit();
}

} // namespace concordia::federation
