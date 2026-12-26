#include "ana/connect/skill_chain.hpp"
#include "ana/contract/cbor.hpp"

namespace concordia::ana::connect {
namespace {
std::string key(const Caller& c) {
	return cbor::digest(Json::array({c.tenant, c.project, c.service, c.chain, "1"})).value();
}
bool valid(const Caller& c) {
	return is_id(c.tenant) && is_id(c.project) && is_service_code(c.service) && is_id(c.actor) && is_id(c.chain);
}
} // namespace

Checked<SkillPlan> compile_skills(const Json& manifest, const Json& definition, const ServiceRegistry& services,
	const Engine& engine, const std::string& project, const Grant& grant) {
	const auto reject = [](std::string why) { return std::unexpected(ContractError{"manifest", std::move(why)}); };
	auto flow = parse_flow(definition);
	if (!flow) return std::unexpected(flow.error());
	if (const auto errors = engine.check(project, *flow); !errors.empty()) return std::unexpected(errors.front());
	if (flow->on.size() != 1 || !flow->once_per_entity || flow->by_person || flow->by_schedule || flow->publication)
		return reject("event flow required");
	if (!manifest.is_object() || !manifest.contains("triggerDigest") || !manifest.at("triggerDigest").is_string())
		return reject("missing trigger");
	const auto source = services.catalog(manifest.at("triggerDigest").get<std::string>());
	const auto& event = flow->on.front();
	const auto event_fields = [](const Fields& fields) {
		const auto it = fields.find("event");
		return fields.size() == 1 && it != fields.end() && it->second.required && it->second.type == FieldType::id;
	};
	if (!source || !source->event(event) || !event_fields(source->event(event)->fields) || !event_fields(flow->inputs))
		return reject("incompatible trigger");

	EventPin lock{{}, {}, flow->digest, {}};
	Json skills = Json::object();
	bool source_bound = false;
	std::size_t writes = 0;
	std::int64_t units = 1;
	for (const auto& state : flow->states) {
		if (state.end) continue;
		if (!state.ask || state.max_visits != 1 || state.fallback.read_subject || state.retry) return reject("unsupported branch");
		units += state.repoll ? state.repoll->max_rounds : 1;
		auto pin = services.resolve(project, *state.ask);
		if (!pin) return reject("unbound skill");
		const auto action = services.action(*pin);
		if (!action || action->exec.launch || action->auth.person) return reject("relay only");
		lock.actions.emplace(*state.ask, *pin);
		if (pin->service == source->service && pin->decl_rev == source->decl_rev) source_bound = true;
		if (action->exec.write) {
			++writes;
			if (!action->auth.human_approval || !state.decision || action->exec.max_attempts != 1) return reject("approval required");
			const auto route = state.with.find("route");
			if (route == state.with.end() || route->second.source != Binding::Source::constant ||
				!grant.route || !is_name(*grant.route) || route->second.name != *grant.route ||
				!manifest.contains("binding") || !manifest.at("binding").is_object() ||
				manifest.at("binding").value("route", Json()) != route->second.name) return reject("route mismatch");
		}
		Json evidence = Json::array();
		for (const auto& outcome : action->outcomes) evidence.push_back(outcome.name);
		skills[*state.ask] = {{"service", pin->service}, {"version", pin->version.text()}, {"declRev", pin->decl_rev},
			{"effect", action->exec.write ? "external-send" : pin->service == "cc" ? "pure" : "read"}, {"evidence", evidence}};
	}
	if (!source_bound) return reject("unbound event source");
	if (writes > 1 || units > 256 || !manifest.contains("binding")) return reject("budget");
	const Json& binding = manifest.at("binding");
	if (!binding.is_object() || binding.size() != (writes ? 4u : 2u) || !binding.contains("revision") ||
		!binding.at("revision").is_number_integer() || binding.at("revision") != 1 || !binding.contains("data") ||
		!binding.at("data").is_array() || binding.at("data").size() != 1 || !binding.at("data")[0].is_string() ||
		!is_name(grant.data) || binding.at("data")[0] != grant.data || (!writes && grant.route) ||
		(writes && binding.value("optIn", Json()) != "explicit"))
		return reject("binding");
	const Json expected = {{"schema", "1.0.0"}, {"flow", flow->flow}, {"version", flow->rev}, {"flowDigest", flow->digest},
		{"provider", source->service}, {"trigger", event}, {"triggerDigest", source->decl_rev}, {"skills", skills},
		{"binding", binding}, {"runtimeAI", false}, {"maxWrites", writes}};
	auto revision = cbor::digest(manifest);
	const auto digest = cbor::digest(expected);
	if (!revision || !digest || *digest != *revision) return reject("unreviewed definition or provider");
	return SkillPlan{*flow, std::move(lock), source->service, event, *revision};
}

std::expected<Started, StartFailure> execute(Engine& engine, const SkillPlan& plan, const Caller& caller, std::string_view trigger) {
	if (!valid(caller) || caller.service != plan.provider || trigger != plan.trigger)
		return std::unexpected(StartFailure{"forbidden", "unbound event", {}});
	StartRequest request;
	request.by = "event";
	request.flow = plan.flow.flow;
	request.project = caller.project;
	request.start_key = key(caller);
	request.entity = cbor::digest(Json::array({caller.actor, caller.chain, plan.revision})).value();
	request.inputs = {{"event", caller.chain}};
	request.title = request.flow;
	request.event_pin = plan.pin;
	request.event_pin->tenant = caller.tenant;
	request.event_pin->actor_hash = cbor::digest(caller.actor).value();
	return engine.start(request);
}

// Replay the append-only ANA journal. Only final local step outcomes are exposed.
// Intermediate amounts, transport arguments and replies never enter the envelope.
std::expected<Json, std::string> read_chain(LedgerStore& store, const Caller& caller, std::int64_t after_seq) {
	std::expected<Json, std::string> out = std::unexpected("CHAIN_NOT_FOUND");
	if (!valid(caller) || after_seq < 0) return std::unexpected("CHAIN_INVALID_ARGUMENT");
	store.transact([&](LedgerTx& tx) {
		const auto record = tx.load("event-chain", key(caller));
		if (!record || record->at("actor") != cbor::digest(caller.actor).value()) return;
		const auto run = ledger::run(tx, record->at("run").get<std::string>());
		if (!run || run->tenant != caller.tenant || run->project != caller.project) return;
		std::int64_t seq = 1;
		Json trace = Json::array();
		Json root = {{"unit", "1"}, {"name", "workflow"}, {"status", "running"}, {"seq", 1}, {"startedAt", format_time(run->created_at)}};
		std::string effect = "none";
		std::string state = "pending";
		std::int64_t cursor = 0;
		while (state == "pending") {
			const auto batch = tx.history(run->id, cursor, 256);
			if (batch.empty()) break;
			for (const auto& entry : batch) {
				cursor = entry.seq;
				if (entry.kind == "result.succeeded" || entry.kind == "result.failed" || entry.kind == "result.cancelled" || entry.kind == "result.timed_out") {
					const auto kick = ledger::kick(tx, entry.body.at("kick").get<std::string>());
					if (!kick || seq >= 256) { out = std::unexpected("CHAIN_LIMIT_EXCEEDED"); return; }
					const auto status = entry.kind.substr(7);
					Json row = {{"unit", "1." + std::to_string(seq)}, {"name", kick->state}, {"status", status},
						{"seq", seq + 1}, {"finishedAt", format_time(entry.at)}};
					if (seq > 1) row["after"] = "1." + std::to_string(seq - 1);
					if (entry.body.at("effect") != "none") effect = entry.body.at("effect").get<std::string>();
					if (status == "succeeded") row["result"] = {{"outcome", entry.body.at("outcome")}};
					else row["effect"] = entry.body.at("effect");
					if (status == "failed") row["error"] = {{"kind", entry.body.at("error")}, {"retryable", false}};
					if (++seq > after_seq) trace.push_back(std::move(row));
				} else if (entry.kind == "run.completed" || entry.kind == "run.failed" || entry.kind == "run.cancelled" || entry.kind == "run.timed_out") {
					state = entry.kind == "run.completed" ? "succeeded" : entry.kind.substr(4);
					root["status"] = state;
					root["seq"] = ++seq;
					root["finishedAt"] = format_time(entry.at);
					if (state != "succeeded") root["effect"] = effect;
					if (state == "failed") root["error"] = {{"kind", "child-failed"}, {"retryable", false}};
					break;
				}
			}
		}
		if (after_seq > seq) { out = std::unexpected("CHAIN_INVALID_ARGUMENT"); return; }
		if (state == "pending" && after_seq == 0) trace.insert(trace.begin(), root);
		if (state != "pending" && after_seq < seq) trace.push_back(root);
		Json envelope = {{"chain", caller.chain}, {"call", "1"}, {"seq", seq}, {"chainState", state}, {"trace", std::move(trace)}};
		if (state == "succeeded") envelope["data"] = {{"verified", true}};
		out = std::move(envelope);
	});
	return out;
}
} // namespace concordia::ana::connect
