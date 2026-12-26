#pragma once
#include "ana/connect/money_message.hpp"
#include "ana/connect/skill_chain.hpp"
#include "ana/engine_bench.hpp"

namespace concordia::ana::test {

struct SkillsBench {
	using Exchange = std::function<Json(const Json&)>;
	std::string name;
	Json lock, flow, summary;
	connect::Caller caller;
	std::int64_t clock = 1800000000000;
	std::filesystem::path path;
	FakeVault vault;
	std::map<std::string, std::shared_ptr<SyntheticProvider>> providers;
	std::unique_ptr<ServiceRegistry> registry;
	std::unique_ptr<SqliteLedgerStore> store;
	std::unique_ptr<Engine> engine;
	connect::SkillPlan plan;
	connect::Grant grant;
	bool authorized = true;
	connect::MoneyCapabilities money;
	Exchange exchange;
	std::vector<Json> requests;

	SkillsBench(std::string flow_name, Json sample, std::filesystem::path db)
		: name(std::move(flow_name)), lock(fixture("skills/" + name + "-manifest")), flow(fixture("skills/" + name + "-flow")),
		  summary(std::move(sample)), caller{"t1", "sandbox", lock.at("provider"), "owner", summary.at("event")}, path(std::move(db)) {
		grant = name == "receipt-total" ? connect::Grant{"committed-total-jpy", "shopping-line"} : connect::Grant{"count", std::nullopt};
		for (const auto& entry : lock.at("skills")) {
			const auto service = entry.at("service").get<std::string>();
			if (providers.contains(service)) continue;
			const auto data = fixture("skills/" + service);
			if (const auto catalog = parse_catalog(data); !catalog) throw std::runtime_error(catalog.error().text());
			auto provider = std::make_shared<SyntheticProvider>(data, std::make_shared<Books>(), [this] { return clock; });
			provider->answer = [this, service](const ExecuteRequest& request) { return answer(*providers.at(service), request); };
			providers[service] = std::move(provider);
		}
		boot();
	}

	void boot() {
		money = {};
		engine.reset();
		store.reset();
		registry = std::make_unique<ServiceRegistry>();
		for (const auto& [service, provider] : providers) {
			std::set<std::string> subjects;
			for (const auto& item : lock.at("skills").items()) if (item.value().at("service") == service) subjects.insert(item.key());
			registry->add({service, provider, subjects, {"sandbox"}, true}); // U16: synthetic providers only
			if (const auto error = registry->refresh(service, {"t1", "sandbox", "c", "d", std::nullopt})) throw std::runtime_error(error->text());
		}
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		store = std::make_unique<SqliteLedgerStore>(lapilli::sqlite::Database::open(path.string(), options));
		Policy policy;
		policy.tenant = caller.tenant;
		policy.max_reissues = 0;
		engine = std::make_unique<Engine>(EngineDeps{*store, *registry, vault, [this](const auto& person, const auto& role, const auto&) {
			return authorized && role == "owner" && person == caller.actor;
		}, {}, [this] { return clock; }, [](std::string_view prefix) { return std::string(prefix) + "-" + shared::random_uuid(); }, {}, {}, policy});
		engine->begin("fixture");
		const auto compiled = connect::compile_skills(lock, flow, *registry, *engine, caller.project, grant);
		if (!compiled) throw std::runtime_error(compiled.error().text());
		plan = *compiled;
		engine->add_flow(plan.flow);
	}

	Started start() {
		const auto started = connect::execute(*engine, plan, caller, plan.trigger);
		if (!started) throw std::runtime_error(started.error().code);
		return *started;
	}
	void drive() {
		for (int i = 0; i < 40 && engine->drive(); ++i) {}
	}
	AnswerOutcome decide(DecisionChoice choice) {
		std::vector<Decision> pending;
		store->transact([&](LedgerTx& tx) { pending = ledger::open_decisions(tx); });
		if (pending.empty()) return AnswerOutcome::not_found;
		const auto& d = pending.at(0);
		return engine->answer({d.id, d.rev, choice, {caller.actor, true}, {}}).outcome;
	}
	Json read(std::int64_t after = 0) {
		return connect::read_chain(*store, caller, after).value();
	}

	std::optional<Result> answer(SyntheticProvider& provider, const ExecuteRequest& r) {
		const auto& subject = r.target.pin.subject;
		const auto ok = [&](std::string result, Json refs = Json::object()) {
			return provider.succeeded(r, std::move(result), std::move(refs));
		};
		if (subject == "build.count.read") return ok("ready", {{"count", 3}});
		if (subject == "metrics.count.check" && r.args.at("count") == 3) return ok("valid");
		auto gateway = [&](Json operation) {
			requests.push_back(std::move(operation));
			const auto response = exchange(requests.back());
			return connect::GatewayResponse{response.at("code"), response.at("body")};
		};
		connect::MoneyPorts ports{
			[&](const std::string& event) -> std::optional<Json> {
				if (event != caller.chain || !authorized) return std::nullopt;
				return summary;
			},
			[&](const connect::Message& msg) {
				return gateway({{"method", "POST"}, {"path", "/v1/messages"}, {"key", msg.key}, {"body", msg.body}});
			},
			[&](const std::string& id) {
				return gateway({{"method", "GET"}, {"path", "/v1/messages/" + id}});
			}};
		const auto answer = money.apply(r, caller.chain, grant.route.value_or(""), authorized, ports);
		if (!answer.failure.empty()) return provider.failed(r, answer.failure, false, answer.effect);
		return provider.succeeded(r, answer.outcome, answer.refs, answer.effect);
	}
};
} // namespace concordia::ana::test
