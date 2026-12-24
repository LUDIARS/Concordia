// Domain: management
// CDGD の MCP server を TS 版 (本物の SDK) の期待値 (parity/tools/management_mcp.mjs) と突き合わせる (計画の決定 66)。
#include "management/mcp_server.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using lapilli::json::Json;
using test::load_fixture;
using test::same;

namespace {

//道具の呼び方そのものが誤りのときの文は SDK の内側の物なので、番号だけを比べる
Json comparable(Json answers) {
	for (auto& answer : answers) {
		if (answer.contains("error") && answer.at("error").at("code") == -32603) answer["error"].erase("message");
	}
	return answers;
}

std::string config_error(const Json& env) {
	try {
		(void)management::read_mcp_config(test::env_of(env));
		return {};
	} catch (const std::runtime_error& error) {
		return error.what();
	}
}

} // namespace

LAPILLI_TEST("受け答えと Cc へ出す要求は TS 版の MCP server と同じ") {
	const auto data = load_fixture("management_mcp.json");
	Json asked = Json::array();
	Json response;
	const management::McpServer server({"http://cc.test", "tok", {{"id", "secret"}}}, [&](const lapilli::http::ClientRequest& request) {
		Json headers = Json::object();
		for (const auto& [name, value] : request.headers) headers[name] = value;
		asked.push_back(Json{{"url", request.url}, {"method", request.method}, {"headers", headers}, {"body", request.body.empty() ? Json(nullptr) : Json(request.body)}});
		if (response.value("lost", false)) throw std::runtime_error("reset");
		lapilli::http::ClientResponse out;
		out.status = response.at("status").get<int>();
		out.body = response.at("text").get<std::string>();
		return out;
	});
	for (const auto& step : data.at("steps")) {
		asked = Json::array();
		response = step.at("response");
		const auto answer = server.handle(lapilli::json::stringify(step.at("message")));
		const auto what = lapilli::json::stringify(step.at("message")).substr(0, 200);
		LAPILLI_CHECK(same(comparable(answer ? Json::array({lapilli::json::parse(*answer)}) : Json::array()), comparable(step.at("answers")), what));
		LAPILLI_CHECK(same(asked, step.at("asked"), what));
	}
	LAPILLI_CHECK(!server.handle("not json") && !server.handle("[]") && !server.handle(R"({"jsonrpc":"2.0","id":null,"method":"ping"})"));
}

LAPILLI_TEST("設定は env から読み、足りなければ起動しない") {
	const auto data = load_fixture("management_mcp.json");
	for (const auto& row : data.at("bases")) {
		auto env = row.at("env");
		env["CONCORDIA_MANAGEMENT_TOKEN"] = " t ";
		const auto config = management::read_mcp_config(test::env_of(env));
		LAPILLI_CHECK(config.base_url == row.at("base").get<std::string>() && config.token == "t" && !config.access);
	}
	LAPILLI_CHECK_EQ(config_error(Json::object()), "CONCORDIA_MANAGEMENT_TOKEN is required");
	LAPILLI_CHECK(config_error(Json{{"CONCORDIA_MANAGEMENT_TOKEN", "t"}, {"CONCORDIA_MANAGEMENT_CF_CLIENT_ID", "id"}}).ends_with("must be set together"));
	LAPILLI_CHECK_EQ(config_error(Json{{"CONCORDIA_MANAGEMENT_TOKEN", "t"}, {"CONCORDIA_MANAGEMENT_CF_CLIENT_ID", "id"}, {"CONCORDIA_MANAGEMENT_CF_CLIENT_SECRET", "s"}}), "");
}
