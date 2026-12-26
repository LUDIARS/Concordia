// Domain: taskflow
// P9 の 3 段め (計画の決定 61): Actio のチャット連携の中継が TS 版 (native/parity/tools/actio_chat.mjs) と同じか。
// 鍵の選び方 (TS 版は起動の配線の中にあって単独では動かせない)・入口の守り・同時の数は C++ 版のテストで見る。
#include "actio/chat_proxy.hpp"
#include "http/actio_chat_routes.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

actio::ChatEnv env_reader(const Json& env) {
	return [env](const char* name) { return env.contains(name) ? std::optional(env.at(name).get<std::string>()) : std::nullopt; };
}

lapilli::http::ServerRequest post(const std::string& path, const std::string& body, const std::string& authorization = "Bearer s") {
	lapilli::http::ServerRequest request;
	request.method = "POST";
	request.path = path;
	request.body = body;
	if (!authorization.empty()) request.headers.emplace_back("authorization", authorization);
	return request;
}

} // namespace

LAPILLI_TEST("通す操作・所属の確かめ方・覚え方・答え方は TS 版と同じ") {
	const auto data = load_fixture("actio_chat.json");
	const std::string guild = "123456789012345678";
	std::int64_t now = 0;
	Json replies;
	Json calls = Json::array();
	actio::ChatProxy::Deps deps;
	deps.now_ms = [&] { return now; };
	deps.credentials = [&](const actio::ChatRequest& request) -> std::optional<actio::ChatCredentials> {
		if (request.team_id == "team") return actio::ChatCredentials{"tok", guild};
		if (request.team_id == "other") return actio::ChatCredentials{"tok", "555555"};
		if (request.team_id == "slack") return actio::ChatCredentials{"xoxb", std::nullopt};
		return std::nullopt;
	};
	deps.fetch = [&](const lapilli::http::ClientRequest& request) {
		calls.push_back(Json{{"url", request.url}, {"method", request.method}, {"auth", lapilli::http::header_value(request.headers, "authorization").value()},
			{"body", request.body.empty() ? Json(nullptr) : Json(request.body)}});
		lapilli::http::ClientResponse response;
		response.status = 201;
		response.body = R"({"made":true})";
		for (const auto& [tail, reply] : replies.items()) {
			if (!request.url.ends_with(tail)) continue;
			response.status = reply.at(0).get<int>();
			response.body = reply.at(1).dump();
			if (response.status == 0) throw std::runtime_error("network");
			return response;
		}
		response.headers.emplace_back("retry-after", "7");
		return response;
	};
	actio::ChatProxy proxy(std::move(deps));
	http::ActioChatRouteDeps routes;
	routes.secret = "s";
	routes.proxy = &proxy;
	for (const auto& step : data.at("steps")) {
		now = step.at("at").get<std::int64_t>();
		replies = step.at("replies");
		calls = Json::array();
		const auto& body = step.at("body");
		const auto text = body.is_string() ? body.get<std::string>() : body.dump();
		const auto response = http::handle_actio_chat(routes, post("/v1/actio-chat/request", text)).value();
		const auto retry = lapilli::http::header_value(response.headers, "retry-after");
		const Json answer{{"status", response.status}, {"body", lapilli::json::parse(response.body)}, {"retry_after", retry ? Json(*retry) : Json(nullptr)}};
		LAPILLI_CHECK(same(answer, step.at("answer"), text));
		LAPILLI_CHECK(same(calls, step.at("calls"), "calls of " + text));
	}
	//ID の形でない親は URL に載せない
	calls = Json::array();
	const Json hostile{{"teamId", "team"}, {"platform", "discord"}, {"workspaceId", guild}, {"method", "POST"}, {"path", "/guilds/" + guild + "/channels"}, {"body", Json{{"parent_id", "../users/@me"}}}};
	LAPILLI_CHECK_EQ(http::handle_actio_chat(routes, post("/v1/actio-chat/request", hostile.dump()))->status, 403);
	LAPILLI_CHECK(calls.empty());
}

LAPILLI_TEST("共有秘密と宛先の設定の読み方は TS 版と同じ") {
	const auto data = load_fixture("actio_chat.json");
	for (const auto& expected : data.at("secrets")) {
		Json actual{{"env", expected.at("env")}};
		try {
			actual["value"] = actio::read_chat_secret(env_reader(expected.at("env")));
		} catch (const std::exception& error) {
			actual["error"] = error.what();
		}
		LAPILLI_CHECK(same(actual, expected, "secret"));
	}
	for (const auto& expected : data.at("destinations")) {
		Json actual{{"env", expected.at("env")}};
		try {
			actual["value"] = Json::array();
			for (const auto& d : actio::read_chat_destinations(env_reader(expected.at("env")))) {
				actual["value"].push_back(Json{{"teamId", d.team_id}, {"subsidiaryId", d.subsidiary_id}, {"workspaceId", d.workspace_id}, {"hq", d.headquarters_credential}});
			}
		} catch (const std::exception& error) {
			actual.erase("value");
			actual["error"] = error.what();
		}
		auto wanted = expected;
		if (wanted.contains("value")) {
			for (auto& row : wanted["value"]) {
				row["hq"] = row.value("credentialSource", Json("")) == "headquarters";
				row.erase("credentialSource");
			}
		}
		LAPILLI_CHECK(same(actual, wanted, "destination"));
	}
}

LAPILLI_TEST("鍵はチームの会社の物を使い、決めた宛先は会社・サーバーが合うときだけ通す") {
	TempDb files;
	auto db = files.open();
	org::ensure_schema(db);
	const auto company = [&](const std::string& id, const std::string& more) {
		db.exec("INSERT INTO subsidiaries(id, name, enabled, platform, mode, guild_id, bot_token_enc, created_at, updated_at) VALUES ('" + id + "', '" + id + "', " + more + ", 1, 1)");
	};
	company("lab", "1, 'discord', 'subsidiary', '111111', 'lab-token'");
	company("off", "0, 'discord', 'subsidiary', '222222', 'off-token'");
	company("bare", "1, 'discord', 'subsidiary', '333333', NULL");
	company("desk", "1, 'slack', 'desk', NULL, NULL");
	db.exec("INSERT INTO teams(id, name, slug, subsidiary_id, created_at, updated_at) VALUES ('t-hq', 'a', 'a', NULL, 1, 1), ('t-lab', 'b', 'b', 'lab', 1, 1), ('t-off', 'c', 'c', 'off', 1, 1), "
			"('t-bare', 'd', 'd', 'bare', 1, 1), ('t-desk', 'e', 'e', 'desk', 1, 1), ('t-bound', 'f', 'f', NULL, 1, 1), ('t-bound-hq', 'g', 'g', NULL, 1, 1), ('t-bound-bare', 'h', 'h', NULL, 1, 1)");
	org::Store store(std::move(db));
	const std::vector<actio::ChatDestination> destinations = {{"t-bound", "lab", "111111", false}, {"t-bound-hq", "lab", "111111", true}, {"t-bound-bare", "bare", "333333", false}};
	actio::HeadquartersChat hq{"hq-token", true, "999999", "xoxb"};
	const auto pick = [&](const std::string& team, const std::string& platform, const std::string& workspace) {
		const auto found = actio::chat_credentials(store, destinations, hq, [](const std::string& value) { return std::optional(value); }, {team, platform, workspace, "", "GET", std::nullopt});
		return found ? found->token + "@" + found->workspace_id.value_or("-") : std::string("none");
	};
	LAPILLI_CHECK_EQ(pick("nope", "discord", "1"), std::string("none"));
	LAPILLI_CHECK_EQ(pick("t-hq", "discord", "1"), std::string("hq-token@999999"));
	LAPILLI_CHECK_EQ(pick("t-hq", "slack", "1"), std::string("xoxb@-"));
	LAPILLI_CHECK_EQ(pick("t-lab", "discord", "1"), std::string("lab-token@111111"));
	LAPILLI_CHECK_EQ(pick("t-lab", "slack", "1"), std::string("none"));
	LAPILLI_CHECK_EQ(pick("t-off", "discord", "1"), std::string("none"));
	LAPILLI_CHECK_EQ(pick("t-bare", "discord", "1"), std::string("none"));
	LAPILLI_CHECK_EQ(pick("t-desk", "slack", "1"), std::string("xoxb@-"));
	LAPILLI_CHECK_EQ(pick("t-bound", "discord", "111111"), std::string("lab-token@111111"));
	LAPILLI_CHECK_EQ(pick("t-bound", "discord", "999999"), std::string("none"));
	LAPILLI_CHECK_EQ(pick("t-bound", "slack", "111111"), std::string("none"));
	LAPILLI_CHECK_EQ(pick("t-bound-bare", "discord", "333333"), std::string("none"));
	LAPILLI_CHECK_EQ(pick("t-bound-hq", "discord", "111111"), std::string("hq-token@111111"));
	hq.discord_enabled = false;
	LAPILLI_CHECK_EQ(pick("t-bound-hq", "discord", "111111"), std::string("none"));
}

LAPILLI_TEST("中継の口は共有秘密・本文の大きさ・同時の数で断り、LLM の口は使えないと答える") {
	http::ActioChatRouteDeps deps;
	const auto status = [&](const lapilli::http::ServerRequest& request) { return http::handle_actio_chat(deps, request)->status; };
	LAPILLI_CHECK(!http::handle_actio_chat(deps, post("/v1/actio-chats", "")).has_value());
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/request", "{}")), 503);
	actio::ChatProxy proxy({[](const actio::ChatRequest&) { return std::nullopt; }, [](const lapilli::http::ClientRequest&) { return lapilli::http::ClientResponse{}; }, [] { return std::int64_t{0}; }});
	deps.secret = "s";
	deps.proxy = &proxy;
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/request", "{}", "")), 401);
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/request", "{}", "Bearer x")), 401);
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/request", "{}")), 400);
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/request", std::string(200001, 'x'))), 413);
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/review", "{}")), 503);
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/other", "{}")), 404);
	*deps.running = 4;
	LAPILLI_CHECK_EQ(status(post("/v1/actio-chat/request", "{}")), 429);
	LAPILLI_CHECK_EQ(deps.running->load(), 4);
}
