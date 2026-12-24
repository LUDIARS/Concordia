// Domain: ana-engine
#include "ana/contract/catalog.hpp"
#include "fixture.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>

using namespace concordia::ana;
using concordia::ana::test::fixture;

namespace {
Json sample() { return fixture("catalog-conflux-record"); }
std::string refusal(const Json& value) {
	const auto parsed = parse_catalog(value);
	return parsed ? std::string() : parsed.error().text();
}
bool refuses(const std::function<void(Json&)>& change, const std::string& where) {
	auto value = sample();
	change(value);
	return refusal(value).find(where) != std::string::npos;
}
}

LAPILLI_TEST("the design example is a valid catalog") {
	const auto catalog = parse_catalog(sample());
	LAPILLI_CHECK_EQ(refusal(sample()), std::string());
	LAPILLI_CHECK_EQ(catalog->answers.size(), std::size_t{2});
	const Action* action = catalog->action("build.record.register");
	LAPILLI_CHECK(action != nullptr && action->auth.human_approval && action->auth.person && action->exec.write && action->exec.job);
	LAPILLI_CHECK_EQ(*action->auth.role, std::string("reviewer"));
	LAPILLI_CHECK(is_hash(catalog->decl_rev));
}

LAPILLI_TEST("declRev does not depend on key order") {
	auto value = sample();
	Json shuffled = Json::object();
	std::vector<std::string> keys;
	for (const auto& item : value.items()) keys.push_back(item.key());
	std::ranges::reverse(keys);
	for (const auto& key : keys) shuffled[key] = value[key];
	LAPILLI_CHECK_EQ(parse_catalog(value)->decl_rev, parse_catalog(shuffled)->decl_rev);
	value["revision"] = 13;
	LAPILLI_CHECK(parse_catalog(value)->decl_rev != parse_catalog(sample())->decl_rev);
}

LAPILLI_TEST("missing, unknown, duplicated and dangling declarations are refused") {
	LAPILLI_CHECK(refuses([](Json& c) { c.erase("machines"); }, "machines"));
	LAPILLI_CHECK(refuses([](Json& c) { c["endpoint"] = "http://x"; }, "endpoint"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["command"] = "rm"; }, "command"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][1]["subject"] = "build.record.read"; }, "重複"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][1]["events"] = Json::array({"build.other"}); }, "build.other"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][1]["outcomes"][0]["touches"][0]["state"] = "gone"; }, "touches"));
	LAPILLI_CHECK(refuses([](Json& c) { c["machines"][0]["transitions"][0]["from"] = "registered"; }, "終端からの辺"));
	LAPILLI_CHECK(refuses([](Json& c) { c["schema"] = "2.0.0"; }, "schema"));
	LAPILLI_CHECK(refuses([](Json& c) { c["service"] = nullptr; }, "service"));
}

LAPILLI_TEST("exec, auth and lifecycle constraints hold together") {
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][1]["exec"].erase("heartbeatMs"); }, "heartbeatMs"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["exec"]["heartbeatMs"] = 10; }, "heartbeatMs"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["exec"]["waitMs"] = 9000; }, "waitMs"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["exec"]["maxAttempts"] = 9; }, "maxAttempts"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][1]["auth"].erase("role"); }, "role"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["auth"]["role"] = "reviewer"; }, "role"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["auth"]["resource"].push_back("other"); }, "resource"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["lifecycle"]["state"] = "deprecated"; }, "sunset"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][1]["errors"][1]["effect"] = "unknown"; }, "retryable"));
	LAPILLI_CHECK(refuses([](Json& c) { c["answers"][0]["outcomes"][0]["name"] = "failed"; }, "同じ名前"));
}

LAPILLI_TEST("values are checked against the declared fields") {
	const auto catalog = *parse_catalog(sample());
	const auto& needs = catalog.action("build.record.read")->needs;
	const Json good = {{"build", "b7"}, {"commit", std::string(40, 'a')}, {"variant", "v2"}};
	LAPILLI_CHECK(!check_values(needs, good, "args"));
	auto missing = good;
	missing.erase("commit");
	LAPILLI_CHECK_EQ(check_values(needs, missing, "args")->path, std::string("args.commit"));
	auto extra = good;
	extra["note"] = "x";
	LAPILLI_CHECK_EQ(check_values(needs, extra, "args")->path, std::string("args.note"));
	auto wrong = good;
	wrong["commit"] = "abc123";
	LAPILLI_CHECK(check_values(needs, wrong, "args").has_value());
}

LAPILLI_TEST("the same action version cannot change meaning") {
	const auto before = *parse_catalog(sample());
	auto relaxed = sample();
	relaxed["revision"] = 13;
	relaxed["answers"][1]["auth"]["approval"] = "none";
	relaxed["answers"][1]["auth"].erase("role");
	LAPILLI_CHECK(check_same_version_same_meaning(before, *parse_catalog(relaxed)).has_value());
	relaxed["answers"][1]["version"] = "2.0.0";
	LAPILLI_CHECK(!check_same_version_same_meaning(before, *parse_catalog(relaxed)));
	auto wording = sample();
	wording["revision"] = 13;
	wording["answers"][1]["summary"] = "表示だけの変更";
	LAPILLI_CHECK(!check_same_version_same_meaning(before, *parse_catalog(wording)));
}
