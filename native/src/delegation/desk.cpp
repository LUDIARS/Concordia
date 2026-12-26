// Domain: service-delegation
#include "delegation/desk.hpp"

#include "proposals/service.hpp"

#include <lapilli/crypto.hpp>

#include <stdexcept>
#include <utility>

namespace concordia::delegation {

namespace {

constexpr const char* kSourcePrefix = "service-delegation:";
constexpr const char* kDdl = "CREATE TABLE service_delegations(id TEXT PRIMARY KEY,service TEXT NOT NULL,request_key TEXT NOT NULL,digest TEXT NOT NULL,"
							 "proposal_id TEXT NOT NULL,project TEXT NOT NULL,title TEXT NOT NULL,reference TEXT,data_class TEXT NOT NULL,state TEXT NOT NULL,"
							 "final INTEGER NOT NULL,reason TEXT,summary TEXT,result_url TEXT,withdrawing INTEGER NOT NULL,created_at INTEGER NOT NULL,"
							 "updated_at INTEGER NOT NULL,UNIQUE(service, request_key));CREATE INDEX idx_service_delegations_open ON service_delegations(final)";
constexpr const char* kSelect = "SELECT id,service,request_key,digest,proposal_id,project,title,reference,state,final,reason,summary,result_url,withdrawing,"
								"created_at,updated_at FROM service_delegations ";

constexpr std::pair<State, std::string_view> kStates[] = {{State::AwaitingApproval, "awaiting-approval"}, {State::Queued, "queued"}, {State::Running, "running"},
	{State::Done, "done"}, {State::Failed, "failed"}, {State::NeedsHuman, "needs-human"}, {State::Rejected, "rejected"}, {State::Unknown, "unknown"},
	{State::Dismissed, "dismissed"}, {State::Expired, "expired"}, {State::Withdrawn, "withdrawn"}};

State parse_state(const std::string& text) {
	for (const auto& [state, name] : kStates) {
		if (name == text) return state;
	}
	throw std::runtime_error("service_delegations has an unknown state: " + text);
}

//サービスと鍵で決まる番号。同じ要求は、控えが無くても同じ提案に行き着く
std::string id_of(const std::string& service, const std::string& request_key) {
	return "dlg_" + lapilli::crypto::sha256_hex(service + "\n" + request_key).substr(0, 40);
}

std::optional<std::string> reason_of(const std::string& text) { return text.empty() ? std::nullopt : std::optional(text); }

Progress ended(State state, std::optional<std::string> reason = std::nullopt, std::optional<Outcome> result = std::nullopt) {
	return {state, true, std::move(reason), std::move(result)};
}

Progress progress_of_task(const federation::TaskView& task) {
	using federation::AssignmentState;
	const auto verdict = task.verdict ? reason_of(task.verdict->reason) : std::nullopt;
	const auto& result = task.result;
	switch (task.state) {
	case AssignmentState::Queued: return {State::Queued, false, std::nullopt, std::nullopt};
	case AssignmentState::Leased: return {State::Running, false, std::nullopt, std::nullopt};
	case AssignmentState::Done:
		if (result) return ended(State::Done, std::nullopt, Outcome{result->summary, result->result_url});
		return ended(State::Done, verdict);	//精査で、もう済んでいると分かった
	case AssignmentState::Failed:
		if (result && result->outcome == federation::name_of(federation::TaskOutcome::Failed)) return ended(State::Failed, result->summary, Outcome{result->summary, result->result_url});
		return ended(State::Failed, "引き受ける作業者がいませんでした。作業は始まっていません。");
	case AssignmentState::NeedsHuman:
		if (task.result_unknown) return {State::Unknown, false, result ? reason_of(result->summary) : std::nullopt, std::nullopt};
		return ended(State::NeedsHuman, verdict);
	case AssignmentState::Rejected: return ended(State::Rejected, verdict);
	}
	return {State::Unknown, false, std::nullopt, std::nullopt};
}

} // namespace

std::string_view name_of(State state) {
	for (const auto& [value, name] : kStates) {
		if (value == state) return name;
	}
	return "unknown";
}

Progress progress_of(const Json& proposal, const std::optional<federation::TaskView>& task, bool withdrawing) {
	const auto state = proposal.at("state").get<std::string>();
	if (state == "dismissed") return ended(withdrawing ? State::Withdrawn : State::Dismissed);
	if (state == "expired") return ended(State::Expired);
	if (state == "launch_failed") return {State::AwaitingApproval, false, org::text_of(proposal, "launch_error"), std::nullopt};
	if (state != "approved" && state != "launched") return {State::AwaitingApproval, false, std::nullopt, std::nullopt};
	if (task) return progress_of_task(*task);
	if (withdrawing) return ended(State::Withdrawn);
	if (state == "approved") return {State::Queued, false, std::nullopt, std::nullopt};	//積んでいる途中
	return {State::Unknown, false, "台帳に見つかりません。作業の有無を確かめてください。", std::nullopt};
}

struct Desk::Row {
	Delegation view;
	std::string digest;
	std::string proposal_id;
	bool withdrawing = false;
};

void ensure_schema(lapilli::sqlite::Database& db) { org::ensure_table(db, "service_delegations", kDdl); }

Desk::Desk(lapilli::sqlite::Database db, DeskPorts ports)
	: ports_(std::move(ports)), store_(std::move(db), {"final", "withdrawing", "created_at", "updated_at", "total"}) {}

std::optional<Desk::Row> Desk::row_of(const std::string& id) {
	const auto found = store_.read([&](org::Tx& tx) { return tx.first(std::string(kSelect) + "WHERE id = ?", {id}); });
	if (!found) return std::nullopt;
	const auto text = [&](const char* name) { return found->at(name).get<std::string>(); };
	const auto number = [&](const char* name) { return found->at(name).get<std::int64_t>(); };
	Row row;
	row.view = {text("id"), text("service"), text("request_key"), text("project"), text("title"), org::text_of(*found, "reference"),
		{parse_state(text("state")), number("final") != 0, org::text_of(*found, "reason"), std::nullopt}, number("created_at"), number("updated_at")};
	if (auto summary = org::text_of(*found, "summary")) row.view.progress.result = Outcome{std::move(*summary), org::text_of(*found, "result_url")};
	row.digest = text("digest");
	row.proposal_id = text("proposal_id");
	row.withdrawing = number("withdrawing") != 0;
	return row;
}

void Desk::refresh(Row& row) {
	auto& view = row.view;
	if (view.progress.final) return;
	const auto proposal = ports_.proposal(row.proposal_id);
	if (!proposal) return;	//提案が消えた。最後に見た姿のまま残す
	auto next = progress_of(*proposal, ports_.task(proposals::task_origin(row.proposal_id)), row.withdrawing);
	const auto now = ports_.now_ms();
	if (next.state == State::Unknown && view.progress.state == State::Unknown && view.updated_at <= now - kUnknownFinalMs) next.final = true;
	if (next == view.progress) return;
	const auto& result = next.result;
	store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE service_delegations SET state=?,final=?,reason=?,summary=?,result_url=?,updated_at=? WHERE id=?",
			{std::string(name_of(next.state)), next.final ? 1 : 0, org::or_null(next.reason), result ? Json(result->summary) : Json(nullptr),
				result ? org::or_null(result->result_url) : Json(nullptr), now, view.id});
	});
	view.progress = std::move(next);
	view.updated_at = now;
	changed_.push_back(view);
}

void Desk::tell(std::vector<Delegation> changed) const {
	if (!ports_.changed) return;
	for (const auto& item : changed) ports_.changed(item);
}

std::expected<Desk::Submitted, Problem> Desk::submit(const Submission& input) {
	proposals::Draft draft;
	const auto id = id_of(input.service, input.request_key);
	draft.kind = "agent-request";
	draft.source_key = kSourcePrefix + id;
	draft.project = input.project;
	draft.title = input.title;
	draft.body = input.body;
	draft.task_reference = input.reference;
	draft.origin_ref = input.request_key;
	draft.issuer = input.service;
	try {
		draft = proposals::normalize_draft(std::move(draft));
	} catch (const proposals::ProposalError&) {
		return std::unexpected(Problem::invalid);
	}
	const auto digest = lapilli::crypto::sha256_hex(lapilli::json::stringify(
		Json::array({org::or_null(draft.project), draft.title, draft.body, org::or_null(draft.task_reference), std::string(federation::name_of(input.data_class))})));
	Submitted out;
	std::vector<Delegation> changed;
	{
		const std::lock_guard lock(mutex_);
		auto row = row_of(id);
		if (!row) {
			const auto waiting = store_.read([&](org::Tx& tx) {
				return tx.first("SELECT COUNT(*) AS total FROM service_delegations WHERE service = ? AND state = 'awaiting-approval'", {input.service});
			});
			if (waiting->at("total").get<std::int64_t>() >= kMaxAwaiting) return std::unexpected(Problem::busy);
			draft.project = ports_.project_code(draft.project.value_or(""));
			if (!draft.project) return std::unexpected(Problem::project_unregistered);
			//機密の段は、承認のときに提案の側から読む。提案より先に行を書けば、段の無いまま承認されることは無い。
			//  提案の番号は後から入る。ここで止まっても、同じ要求が来れば続きから進む
			const auto now = ports_.now_ms();
			store_.write([&](org::Tx& tx) {
				return tx.exec("INSERT INTO service_delegations(id,service,request_key,digest,proposal_id,project,title,reference,data_class,state,final,withdrawing,created_at,updated_at)"
							   " VALUES (?,?,?,?,'',?,?,?,?,'awaiting-approval',0,0,?,?)",
					{id, input.service, input.request_key, digest, *draft.project, draft.title, org::or_null(draft.task_reference), std::string(federation::name_of(input.data_class)), now, now});
			});
			row = row_of(id);
			out.created = true;
		}
		if (row->digest != digest) return std::unexpected(Problem::conflict);
		if (row->proposal_id.empty()) {
			draft.project = row->view.project;
			row->proposal_id = ports_.propose(draft).proposal.at("id").get<std::string>();
			store_.write([&](org::Tx& tx) { return tx.exec("UPDATE service_delegations SET proposal_id=? WHERE id=?", {row->proposal_id, id}); });
		}
		refresh(*row);
		out.delegation = row->view;
		changed.swap(changed_);
	}
	tell(std::move(changed));
	return out;
}

std::optional<Delegation> Desk::find(const std::string& service, const std::string& id) {
	const std::lock_guard lock(mutex_);
	const auto row = row_of(id);
	return row && row->view.service == service ? std::optional(row->view) : std::nullopt;
}

std::expected<Desk::Withdrawn, Problem> Desk::withdraw(const std::string& service, const std::string& id, const std::string& reason) {
	Withdrawn out;
	std::vector<Delegation> changed;
	{
		const std::lock_guard lock(mutex_);
		auto row = row_of(id);
		if (!row || row->view.service != service) return std::unexpected(Problem::not_found);
		refresh(*row);
		if (!row->view.progress.final) {
			const auto mark = [&](bool withdrawing) {
				row->withdrawing = withdrawing;
				store_.write([&](org::Tx& tx) { return tx.exec("UPDATE service_delegations SET withdrawing=? WHERE id=?", {withdrawing ? 1 : 0, id}); });
			};
			//先に印を残す。取り下げた直後に止まっても、持ち主の見送りと見分けられる
			mark(true);
			bool taken = ports_.withdraw_proposal(row->proposal_id, reason.empty() ? service + " が取り下げました" : reason);
			if (!taken) {
				const auto task = ports_.task(proposals::task_origin(row->proposal_id));
				taken = task && ports_.withdraw_task(task->task_id);
			}
			if (!taken) mark(false);
			refresh(*row);
		}
		out.withdrawn = row->view.progress.state == State::Withdrawn;
		out.delegation = row->view;
		changed.swap(changed_);
	}
	tell(std::move(changed));
	return out;
}

void Desk::sync() {
	std::vector<Delegation> changed;
	{
		const std::lock_guard lock(mutex_);
		const auto open = store_.read([](org::Tx& tx) { return tx.query("SELECT id FROM service_delegations WHERE final = 0 AND proposal_id <> '' ORDER BY created_at, id"); });
		for (const auto& item : open) {
			if (auto row = row_of(item.at("id").get<std::string>())) refresh(*row);
		}
		changed.swap(changed_);
	}
	tell(std::move(changed));
}

std::optional<federation::TaskDataClass> Desk::data_class(const std::string& source_key) {
	if (!source_key.starts_with(kSourcePrefix)) return std::nullopt;
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT data_class FROM service_delegations WHERE id = ?", {source_key.substr(std::string_view(kSourcePrefix).size())});
	});
	//行が無いなら、段が分からない。分からないまま低い段で配らない
	if (!row) throw std::runtime_error("the delegation behind " + source_key + " is missing");
	return federation::parse_data_class(row->at("data_class").get<std::string>());
}

} // namespace concordia::delegation
