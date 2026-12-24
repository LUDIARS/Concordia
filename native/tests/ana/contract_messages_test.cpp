// Domain: ana-engine
#include "ana/contract/cbor.hpp"
#include "ana/contract/messages.hpp"
#include "fixture.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::ana;
using concordia::ana::test::fixture;

namespace {
template <class T>
std::string text_of(const Checked<T>& value) { return value ? std::string() : value.error().text(); }
//読んで書き戻すと同じ内容になる
template <class T>
void round_trip(const Checked<T>& parsed, const Json& original) {
	LAPILLI_CHECK_EQ(text_of(parsed), std::string());
	LAPILLI_CHECK_EQ(*cbor::digest(to_json(*parsed)), *cbor::digest(original));
}
}

LAPILLI_TEST("the worked example of the design round-trips") {
	const auto m = fixture("messages");
	round_trip(parse_execute_request(m["execute"]), m["execute"]);
	round_trip(parse_execute_reply(m["executeReply"]), m["executeReply"]);
	round_trip(parse_get_status_request(m["getStatus"]), m["getStatus"]);
	round_trip(parse_cancel_request(m["cancel"]), m["cancel"]);
	round_trip(parse_report_event_request(m["reportEvent"]), m["reportEvent"]);
	round_trip(parse_report_event_reply(m["reportEventReply"]), m["reportEventReply"]);
	round_trip(parse_get_result_request(m["getResult"]), m["getResult"]);
	round_trip(parse_get_result_reply(m["getResultReply"]), m["getResultReply"]);
	round_trip(parse_result(m["cancelledResult"], "r"), m["cancelledResult"]);
	round_trip(parse_result(m["failedResult"], "r"), m["failedResult"]);
}

LAPILLI_TEST("terminal kinds never mix their fields") {
	const auto m = fixture("messages");
	auto cancelled = m["cancelledResult"];
	cancelled["error"] = {{"kind", "store-busy"}, {"retryable", false}};
	LAPILLI_CHECK(!parse_result(cancelled, "r"));
	auto failed = m["failedResult"];
	failed["cancelId"] = "stop-4";
	LAPILLI_CHECK(!parse_result(failed, "r"));
	auto timed_out = m["failedResult"];
	timed_out["status"] = "timed_out";
	LAPILLI_CHECK(!parse_result(timed_out, "r"));
	timed_out.erase("error");
	LAPILLI_CHECK(parse_result(timed_out, "r").has_value());
}

LAPILLI_TEST("events agree with their snapshot and origin") {
	const auto event = fixture("messages")["reportEvent"];
	auto other = event;
	other["origin"]["kick"] = "k2";
	LAPILLI_CHECK(!parse_report_event_request(other));
	auto running = event;
	running["kind"] = "running";
	LAPILLI_CHECK(!parse_report_event_request(running));
	auto no_result = event;
	no_result.erase("result");
	LAPILLI_CHECK(!parse_report_event_request(no_result));
	auto claims_run = event;
	claims_run["origin"]["run"] = "r1";
	LAPILLI_CHECK(!parse_report_event_request(claims_run));
}

LAPILLI_TEST("a retry must name the kick before it") {
	auto execute = fixture("messages")["execute"];
	execute["target"]["attempt"] = 2;
	LAPILLI_CHECK(!parse_execute_request(execute));
	execute["previousKick"] = "k0";
	LAPILLI_CHECK(parse_execute_request(execute).has_value());
	execute["previousKick"] = "k1";
	LAPILLI_CHECK(!parse_execute_request(execute));
}

LAPILLI_TEST("results are held to the pinned declaration") {
	const auto m = fixture("messages");
	const auto catalog = *parse_catalog(fixture("catalog-conflux-record"));
	const auto& action = *catalog.action("build.record.register");
	const auto target = *parse_target(m["execute"]["target"], "t");
	const auto reply = *parse_get_result_reply(m["getResultReply"]);
	LAPILLI_CHECK(!check_result(*reply.result, reply.snapshot, target, action));
	auto result = *reply.result;
	result.outcome = "registered";
	LAPILLI_CHECK(check_result(result, reply.snapshot, target, action).has_value());
	result = *reply.result;
	result.refs.erase("artifact");
	LAPILLI_CHECK(check_result(result, reply.snapshot, target, action).has_value());
	result = *reply.result;
	result.refs["next-state"] = "done";
	LAPILLI_CHECK(check_result(result, reply.snapshot, target, action).has_value());
	result = *reply.result;
	result.entities.clear();
	LAPILLI_CHECK(check_result(result, reply.snapshot, target, action).has_value());
	auto later = target;
	later.attempt = 2;
	LAPILLI_CHECK(check_result(*reply.result, reply.snapshot, later, action).has_value());
	LAPILLI_CHECK(check_result(*reply.result, reply.snapshot, target, *catalog.action("build.record.read")).has_value());
}

LAPILLI_TEST("inputHash moves with the target and not with the kick") {
	InputIdentity input{"org", "demo", "concordia", "person-1", "r1", "register-1", {}, {{"build", "b7"}}};
	input.pin = parse_target(fixture("messages")["execute"]["target"], "t")->pin;
	const auto base = *input_hash(input);
	LAPILLI_CHECK_EQ(*input_hash(input), base);
	auto other = input;
	other.args["build"] = "b8";
	LAPILLI_CHECK(*input_hash(other) != base);
	other = input;
	other.pin.revision = 13;
	LAPILLI_CHECK(*input_hash(other) != base);
	other = input;
	other.subject_ref = "person-2";
	LAPILLI_CHECK(*input_hash(other) != base);
}
