#include "ana/skills_bench.hpp"

namespace concordia::ana::test {
namespace {
const std::string message = "00000000-0000-4000-8000-000000000001";
Json accepted() { return {{"code", 202}, {"body", {{"id", message}, {"duplicate", false}}}}; }
Json status(const std::string& state) {
	return {{"code", 200}, {"body", {{"id", message}, {"state", state}, {"reason", "provider_accepted"}}}};
}

struct Trial : SkillsBench {
	Trial() : SkillsBench("receipt-total", fixture("skills/sample"), std::filesystem::temp_directory_path() / (shared::random_uuid() + ".sqlite")) {}
	~Trial() {
		engine.reset();
		store.reset();
		for (const char* tail : {"", "-wal", "-shm"}) std::filesystem::remove(path.string() + tail);
	}
};
} // namespace

LAPILLI_TEST("typed chain, approval, idempotence, restart, delta, scoped reads") {
	Trial b;
	b.exchange = [](const Json& request) { return request.at("method") == "POST" ? accepted() : status("pending"); };
	LAPILLI_CHECK(!b.start().existing);
	b.drive();
	LAPILLI_CHECK(b.requests.empty());
	LAPILLI_CHECK(b.start().existing);
	LAPILLI_CHECK(b.decide(DecisionChoice::allow) == AnswerOutcome::allowed);
	b.drive();
	LAPILLI_CHECK(b.requests.size() == 2);
	LAPILLI_CHECK(b.requests.front().at("body").at("text") == "1,280円");
	const auto first = b.read();
	LAPILLI_CHECK(first.at("chainState") == "pending");
	b.boot();
	LAPILLI_CHECK(b.start().existing);
	b.exchange = [](const Json&) { return status("sent"); };
	b.clock += 2000;
	b.drive();
	const auto after = b.read(first.at("seq"));
	LAPILLI_CHECK(after.at("chainState") == "succeeded");
	LAPILLI_CHECK(after.at("trace").size() == 2);
	LAPILLI_CHECK(b.requests.size() == 3 && b.requests.back().at("method") == "GET");
	const auto envelope = b.read().dump();
	LAPILLI_CHECK(envelope.find("1,280円") == std::string::npos && envelope.find("total") == std::string::npos);
	LAPILLI_CHECK(b.read(after.at("seq")).at("trace").empty());
	b.caller.actor = "other";
	LAPILLI_CHECK(!connect::read_chain(*b.store, b.caller));
	LAPILLI_CHECK(!connect::execute(*b.engine, b.plan, b.caller, b.plan.trigger));
	b.caller.service = "other";
	LAPILLI_CHECK(!connect::read_chain(*b.store, b.caller));
}

LAPILLI_TEST("typed trigger and actions can be substituted without changing the engine") {
	SkillsBench b("build-count", {{"event", "sample-job"}}, ":memory:");
	b.start();
	b.drive();
	LAPILLI_CHECK(b.read().at("chainState") == "succeeded");
	LAPILLI_CHECK(b.requests.empty());
	LAPILLI_CHECK(!connect::execute(*b.engine, b.plan, b.caller, "qs.receipt.committed"));
}

LAPILLI_TEST("deny drift, type errors, untrusted bindings, arbitrary commands and stale permissions") {
	Trial b;
	for (const auto& grant : {connect::Grant{"raw", "shopping-line"}, connect::Grant{"committed-total-jpy", "other"},
		connect::Grant{"committed-total-jpy", std::nullopt}})
		LAPILLI_CHECK(!connect::compile_skills(b.lock, b.flow, *b.registry, *b.engine, b.caller.project, grant));
	auto invalid = b.flow;
	invalid["states"][1]["with"]["summary"] = {{"ref", "missing"}};
	LAPILLI_CHECK(!connect::compile_skills(b.lock, invalid, *b.registry, *b.engine, b.caller.project, b.grant));
	for (const auto key : {"url", "shell", "prompt"}) {
		auto lock = b.lock;
		lock[key] = "forbidden";
		LAPILLI_CHECK(!connect::compile_skills(lock, b.flow, *b.registry, *b.engine, b.caller.project, b.grant));
	}
	auto changed = b.lock;
	changed["binding"]["route"] = "other";
	LAPILLI_CHECK(!connect::compile_skills(changed, b.flow, *b.registry, *b.engine, b.caller.project, b.grant));
	b.start();
	b.drive();
	b.authorized = false;
	LAPILLI_CHECK(b.decide(DecisionChoice::allow) == AnswerOutcome::forbidden);
	b.drive();
	LAPILLI_CHECK(b.requests.empty());
}

LAPILLI_TEST("ineligible, stale and cancelled totals never cross the boundary") {
	for (const auto& delta : Json::array({Json{{"committed", false}}, Json{{"ocr", "pending"}}, Json{{"kind", "invoice"}},
		Json{{"purpose", "expense"}}, Json{{"purpose", "unknown"}}, Json{{"total", 0}}, Json{{"total", 12.3}},
		Json{{"currency", "USD"}}, Json{{"card", "private"}}, Json{{"total", nullptr}}})) {
		Trial b;
		b.summary.update(delta);
		b.start();
		b.drive();
		LAPILLI_CHECK(b.read().at("chainState") == "cancelled");
		LAPILLI_CHECK(b.requests.empty());
	}
	for (const auto choice : {DecisionChoice::allow, DecisionChoice::deny}) {
		Trial b;
		b.start();
		b.drive();
		b.summary["total"] = 1300;
		b.decide(choice);
		b.drive();
		LAPILLI_CHECK(b.requests.empty());
	}
}

LAPILLI_TEST("unobserved POST is reconciled after restart, never issued twice") {
	Trial b;
	b.exchange = [](const Json& request) { return request.at("method") == "POST" ? accepted() : status("sent"); };
	b.providers.at("conexus")->deliveries = {SyntheticProvider::Delivery::reply_lost};
	b.start();
	b.drive();
	b.decide(DecisionChoice::allow);
	b.drive();
	b.boot();
	b.clock += 10000;
	b.drive();
	LAPILLI_CHECK(b.read().at("chainState") == "succeeded");
	LAPILLI_CHECK(b.requests.size() == 2 && b.requests.back().at("method") == "GET");
}

LAPILLI_TEST("HTTP refusals, timeout and uncertain status cannot replay a write") {
	for (const int code : {401, 403, 429, 0, 503, 202}) {
		Trial b;
		b.exchange = [code](const Json& request) -> Json {
			if (code != 202) return {{"code", code}, {"body", Json::object()}};
			return request.at("method") == "POST" ? accepted() : status("uncertain");
		};
		b.start();
		b.drive();
		b.decide(DecisionChoice::allow);
		b.drive();
		b.boot();
		b.start();
		b.clock += 90000;
		b.drive();
		LAPILLI_CHECK(b.read().at("chainState") != "succeeded");
		LAPILLI_CHECK(b.requests.size() == (code == 202 ? 2u : 1u));
	}
}
} // namespace concordia::ana::test
