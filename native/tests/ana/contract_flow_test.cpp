// Domain: ana-engine
#include "ana/contract/flow.hpp"
#include "fixture.hpp"

#include <lapilli/test/check.hpp>

#include <functional>

using namespace concordia::ana;
using concordia::ana::test::fixture;

namespace {
const Catalog& catalog() {
	static const Catalog value = *parse_catalog(fixture("catalog-conflux-record"));
	return value;
}
std::vector<ContractError> check(const Json& value) {
	const auto flow = parse_flow(value);
	if (!flow) return {flow.error()};
	return check_flow(*flow, [](std::string_view subject) { return catalog().action(subject); });
}
std::string all(const std::vector<ContractError>& errors) {
	std::string out;
	for (const auto& error : errors) out += error.text() + "\n";
	return out;
}
bool refuses(const std::function<void(Json&)>& change, const std::string& where) {
	auto value = fixture("flow-record-build");
	change(value);
	return all(check(value)).find(where) != std::string::npos;
}
}

LAPILLI_TEST("the design example flow passes the pre-start check") {
	LAPILLI_CHECK_EQ(all(check(fixture("flow-record-build"))), std::string());
}

LAPILLI_TEST("every branch needs a destination, including denied and expired") {
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["result"].erase("denied"); }, "denied"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["result"].erase("expired"); }, "expired"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["result"].erase("timed_out"); }, "timed_out"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][1]["result"].erase("pending"); }, "pending"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][1]["result"]["maybe"] = "done"; }, "起こらない結論"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][1]["result"]["ready"] = "nowhere"; }, "状態が無い"));
}

LAPILLI_TEST("a human-approved action cannot run without a card") {
	LAPILLI_CHECK(refuses([](Json& f) {
		f["states"][0].erase("decision");
		f["states"][0]["result"].erase("denied");
		f["states"][0]["result"].erase("expired");
	}, "人の許可"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["decision"]["role"] = "anyone"; }, "役割"));
}

LAPILLI_TEST("inputs must be typed, required and always available") {
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["with"].erase("seq"); }, "seq"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["with"]["build"] = {{"input", "commit"}}; }, "型が合わない"));
	LAPILLI_CHECK(refuses([](Json& f) { f["inputs"]["build"]["required"] = false; }, "省略できる値"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["with"]["artifact"] = {{"ref", "artifact"}}; }, "必ず揃うとは限らない"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["with"]["artifact"] = {{"const", "obj"}}; }, "定数は"));
}

LAPILLI_TEST("loops need an explicit bound and every state must reach an end") {
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][1]["result"]["pending"] = "verify"; }, "maxVisits"));
	auto bounded = fixture("flow-record-build");
	bounded["states"][1]["result"]["pending"] = "verify";
	bounded["states"][1]["maxVisits"] = 3;
	LAPILLI_CHECK_EQ(all(check(bounded)), std::string());
	LAPILLI_CHECK(refuses([](Json& f) { f["states"].push_back({{"id", "island"}, {"summary", "x"}, {"end", "failed"}}); }, "到達できない"));
}

LAPILLI_TEST("fallback reads must be equivalent reads and writes never fall back") {
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["fallback"] = {{"maxProbes", 1}, {"backoffMs", 1}, {"budgetMs", 1}, {"readSubject", "build.record.read"}}; }, "書込の代替"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][1]["fallback"]["readSubject"] = "build.record.read"; }, "readSubject"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["repoll"] = {{"on", {"recorded"}}, {"everyMs", 1}, {"maxRounds", 1}, {"exceeded", "blocked"}, {"reason", "x"}}; }, "読取だけ"));
}

LAPILLI_TEST("scripts, dynamic destinations and unknown providers are refused") {
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["script"] = "x"; }, "script"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][1]["ask"] = "build.other.read"; }, "1 つに決まらない"));
	LAPILLI_CHECK(refuses([](Json& f) { f["states"][0]["retry"]["maxAttempts"] = 3; }, "maxAttempts"));
	LAPILLI_CHECK(refuses([](Json& f) { f["criteria"][0]["outcome"] = "pending"; }, "criteria"));
}

LAPILLI_TEST("a person-only state branches on approved, denied and expired") {
	auto value = fixture("flow-record-build");
	value["states"][1]["result"]["ready"] = "confirm";
	value["states"].push_back({{"id", "confirm"}, {"summary", "人が結果を見る"},
		{"decision", {{"role", "owner"}, {"command", "登録の結果を受け入れる"}, {"reason", "最後は人が見る"}, {"expiresMs", 1000}}},
		{"result", {{"approved", "done"}, {"denied", "verify-failed"}, {"expired", "verify-failed"}}}});
	LAPILLI_CHECK_EQ(all(check(value)), std::string());
}

LAPILLI_TEST("written words stay in the definition and go only where they are declared") {
	const auto with_text = [](const Json& texts, const Json& binding) {
		return [texts, binding](Json& f) {
			f["texts"] = texts;
			if (!binding.is_null()) f["states"][0]["with"]["artifact"] = binding;
		};
	};
	LAPILLI_CHECK(refuses(with_text({{"ask", "頼む"}}, {{"text", "ask"}}), "文を受け取る値ではない"));
	LAPILLI_CHECK(refuses(with_text({{"ask", "頼む"}}, nullptr), "使っていない文"));
	LAPILLI_CHECK(refuses(with_text(Json::object(), {{"text", "ask"}}), "文が無い"));
	LAPILLI_CHECK(refuses(with_text({{"ask", ""}}, {{"text", "ask"}}), "16 KiB"));
	LAPILLI_CHECK(refuses(with_text({{"ask", std::string("a\0b", 3)}}, {{"text", "ask"}}), "16 KiB"));
	LAPILLI_CHECK(refuses(with_text({{"ask", std::string(16 * 1024 + 1, 'x')}}, {{"text", "ask"}}), "16 KiB"));
	LAPILLI_CHECK(refuses([](Json& f) { f["inputs"]["words"] = {{"type", "text"}, {"required", false}}; }, "はじめの値にできない"));
	//改行のある文は書ける。文が変われば、定義のダイジェストも変わる
	auto one = fixture("flow-record-build");
	with_text({{"ask", "1 行目\n2 行目"}}, {{"text", "ask"}})(one);
	auto two = one;
	two["texts"]["ask"] = "1 行目\n3 行目";
	LAPILLI_CHECK(parse_flow(one).has_value());
	LAPILLI_CHECK(parse_flow(one)->digest != parse_flow(two)->digest);
	LAPILLI_CHECK_EQ(parse_flow(one)->texts.begin()->second, std::string("1 行目\n2 行目"));
}
