// Domain: ana-engine
#include "ana/ledger/ledger.hpp"

#include <initializer_list>

namespace concordia::ana::ledger {

namespace {

//ID には使えない文字で区切るので、つないだ鍵が別の組と重ならない
std::string joined(std::initializer_list<std::string_view> parts) {
	std::string out;
	for (const auto part : parts) {
		if (!out.empty()) out += '|';
		out += part;
	}
	return out;
}

template <class T>
std::optional<T> load(LedgerTx& tx, std::string_view kind, const std::string& id, T (*read)(const Json&)) {
	const auto body = tx.load(kind, id);
	if (!body) return std::nullopt;
	return read(*body);
}
template <class T>
std::vector<T> read_all(const std::vector<Json>& rows, T (*read)(const Json&)) {
	std::vector<T> out;
	out.reserve(rows.size());
	for (const auto& row : rows) out.push_back(read(row));
	return out;
}

std::string event_key(std::string_view tenant, std::string_view reporter, std::string_view event_id) { return joined({tenant, reporter, event_id}); }
std::string seq_key(std::string_view kick, std::int64_t attempt, std::string_view execution, std::int64_t seq) {
	return joined({kick, std::to_string(attempt), execution, std::to_string(seq)});
}
std::optional<KnownEvent> known_event(LedgerTx& tx, std::string_view scope, const std::string& value) {
	const auto id = tx.owner(scope, value);
	if (!id) return std::nullopt;
	const auto body = tx.load("event", *id);
	if (!body) return std::nullopt;
	return KnownEvent{body->at("digest").get<std::string>(), body->at("receipt").get<std::string>()};
}

} // namespace

std::optional<Work> work(LedgerTx& tx, const std::string& id) { return load(tx, "work", id, work_from); }
std::optional<Run> run(LedgerTx& tx, const std::string& id) { return load(tx, "run", id, run_from); }
std::optional<Kick> kick(LedgerTx& tx, const std::string& id) { return load(tx, "kick", id, kick_from); }
std::optional<Decision> decision(LedgerTx& tx, const std::string& key) { return load(tx, "decision", key, decision_from); }
std::optional<Approval> approval(LedgerTx& tx, const std::string& id) { return load(tx, "approval", id, approval_from); }

void save(LedgerTx& tx, const Work& value) {
	RecordKeys keys;
	if (value.open && value.basis) keys.unique.emplace_back("work.task", joined({value.tenant, value.project, value.basis->task_id}));
	tx.save("work", value.id, to_json(value), keys);
}

void save(LedgerTx& tx, const Run& value) {
	RecordKeys keys;
	keys.unique.emplace_back("run.start", joined({value.tenant, value.project, value.flow, value.start_key}));
	keys.lookup.emplace_back("work", value.work);
	if (!is_terminal(value.status)) {
		keys.unique.emplace_back("run.work", value.work);
		if (!value.entity.empty()) keys.unique.emplace_back("run.entity", joined({value.tenant, value.project, value.flow, value.entity}));
		keys.lookup.emplace_back("open", "1");
	}
	tx.save("run", value.id, to_json(value), keys);
}

void save(LedgerTx& tx, const Kick& value) {
	RecordKeys keys;
	//同じ論理効果の同じ試行で、処分の済んでいない kick は 1 つだけ
	if (value.disposition == KickDisposition::none) keys.unique.emplace_back("kick.attempt", joined({value.idem, std::to_string(value.attempt)}));
	keys.lookup.emplace_back("run", value.run);
	keys.lookup.emplace_back("work", value.work);
	if (value.waiting_to_send()) keys.lookup.emplace_back("outbox", "1");
	if (value.unresolved()) keys.lookup.emplace_back("unresolved", "1");
	tx.save("kick", value.id, to_json(value), keys);
}

void save(LedgerTx& tx, const Decision& value) {
	RecordKeys keys;
	keys.lookup.emplace_back("id", value.id);
	if (value.status == DecisionStatus::open) {
		keys.unique.emplace_back("decision.step", value.step);
		keys.lookup.emplace_back("open", "1");
	}
	tx.save("decision", value.key(), to_json(value), keys);
}

void save(LedgerTx& tx, const Approval& value) {
	tx.save("approval", value.id, to_json(value), {.unique = {{"approval.decision", value.decision}}, .lookup = {}});
}

std::vector<Run> open_runs(LedgerTx& tx) { return read_all(tx.find("run", "open", "1"), run_from); }
std::vector<Run> recent_runs(LedgerTx& tx, std::int64_t limit) { return read_all(tx.recent("run", limit), run_from); }
std::vector<Run> runs_of(LedgerTx& tx, const std::string& work) { return read_all(tx.find("run", "work", work), run_from); }
std::vector<Kick> kicks_of_work(LedgerTx& tx, const std::string& work) { return read_all(tx.find("kick", "work", work), kick_from); }
std::vector<Kick> kicks_of_run(LedgerTx& tx, const std::string& run) { return read_all(tx.find("kick", "run", run), kick_from); }
std::vector<Kick> outbox(LedgerTx& tx) { return read_all(tx.find("kick", "outbox", "1"), kick_from); }
std::vector<Kick> unresolved(LedgerTx& tx) { return read_all(tx.find("kick", "unresolved", "1"), kick_from); }
std::vector<Decision> versions(LedgerTx& tx, const std::string& decision_id) { return read_all(tx.find("decision", "id", decision_id), decision_from); }
std::vector<Decision> open_decisions(LedgerTx& tx) { return read_all(tx.find("decision", "open", "1"), decision_from); }

std::optional<std::string> work_of_task(LedgerTx& tx, const std::string& tenant, const std::string& project, const std::string& task) {
	return tx.owner("work.task", joined({tenant, project, task}));
}
std::optional<std::string> run_of_start(LedgerTx& tx, const std::string& tenant, const std::string& project, const std::string& flow, const std::string& start_key) {
	return tx.owner("run.start", joined({tenant, project, flow, start_key}));
}

void keep_flow(LedgerTx& tx, const FlowDefinition& flow) {
	if (!tx.load("flow", flow.digest)) tx.save("flow", flow.digest, flow.raw, {});
}
std::optional<Json> flow_json(LedgerTx& tx, const std::string& digest) { return tx.load("flow", digest); }
void keep_catalog(LedgerTx& tx, const Catalog& catalog) {
	if (!tx.load("catalog", catalog.decl_rev)) tx.save("catalog", catalog.decl_rev, catalog.raw, {});
}
std::vector<Json> catalogs(LedgerTx& tx) { return tx.recent("catalog", 10000); }

PublicationBundle evidence(LedgerTx& tx, const Work& work) {
	if (const auto body = tx.load("evidence", work.id)) {
		auto bundle = parse_publication_bundle(*body);
		if (!bundle) throw std::runtime_error("ana ledger: broken evidence: " + bundle.error().text());
		return std::move(*bundle);
	}
	PublicationBundle out;
	out.work_id = work.id;
	if (work.publication) out.target = *work.publication;
	return out;
}
void save_evidence(LedgerTx& tx, const PublicationBundle& bundle) { tx.save("evidence", bundle.work_id, to_json(bundle), {}); }

std::optional<KnownEvent> event_by_id(LedgerTx& tx, const std::string& tenant, const std::string& reporter, const std::string& event_id) {
	return known_event(tx, "event.id", event_key(tenant, reporter, event_id));
}
std::optional<KnownEvent> event_by_seq(LedgerTx& tx, const std::string& kick, std::int64_t attempt, const std::string& execution, std::int64_t seq) {
	return known_event(tx, "event.seq", seq_key(kick, attempt, execution, seq));
}
void save_event(LedgerTx& tx, const InboxEvent& event) {
	const auto id = event_key(event.tenant, event.reporter, event.event_id);
	const Json body = {{"kick", event.kick}, {"seq", event.seq}, {"digest", event.digest}, {"receipt", event.receipt}, {"receivedAt", event.received_at}};
	tx.save("event", id, body,
		{.unique = {{"event.id", id}, {"event.seq", seq_key(event.kick, event.attempt, event.execution, event.seq)}}, .lookup = {{"kick", event.kick}}});
}
std::vector<std::int64_t> event_seqs(LedgerTx& tx, const std::string& kick) {
	std::vector<std::int64_t> out;
	for (const auto& row : tx.find("event", "kick", kick)) out.push_back(row.at("seq").get<std::int64_t>());
	return out;
}

} // namespace concordia::ana::ledger
