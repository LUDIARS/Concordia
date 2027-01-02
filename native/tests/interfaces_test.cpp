// Domain: http-interface
// CLI・MCP・クライアントの鍵 (計画の決定 81、spec/feature/cc-interfaces.md)。
#include "federation/task_ledger.hpp"
#include "http/routes.hpp"
#include "hub_fixture.hpp"
#include "interfaces/cli.hpp"
#include "interfaces/mcp.hpp"
#include "nexus_inbound_support.hpp"
#include "support/test_paths.hpp"

#include <lapilli/test/check.hpp>

#include <fstream>
#include <iterator>
#include <set>
#include <sstream>

using namespace concordia;
using interfaces::Level;
using lapilli::json::Json;
using lapilli::json::stringify;

namespace {

constexpr std::int64_t kNow = 1'798'765'432'000;

struct Fixture {
	std::int64_t now = kNow;
	int uuid = 0;
	hub::HubConfig config;
	hub::NullCardSink sink;
	hub::HubBoard board{config, sink};
	hub::NotifyThrottle throttle{{}};
	test::TempDb files;
	interfaces::ClientStore clients{files.open(), org::Clock{[this] { return now; }, [this] { return "00000000-0000-4000-8000-00000000000" + std::to_string(uuid++); }}};
	federation::TaskLedger ledger{{[](const std::string&, const federation::Frame&) { return false; }, {}, [this] { return now; }, [this](std::string_view prefix) { return std::string(prefix) + std::to_string(uuid++); }}};
	bool enabled = true;

	http::Routes routes() {
		http::RouteDeps deps;
		deps.mode = config::ModeDecision{config::Mode::solo, std::string("owner")};
		deps.board = &board;
		deps.throttle = &throttle;
		deps.clock = [this] { return now; };
		deps.tasks = &ledger;
		deps.interfaces.store = &clients;
		deps.interfaces.enabled = enabled;
		return http::Routes(std::move(deps));
	}
	lapilli::http::ServerResponse call(const std::string& token, const std::string& method, const std::string& target, std::string body = {}, const std::string& remote = "127.0.0.1",
		http::RequestContext context = {}) {
		auto request = test::InboundSites::request(method, target, std::move(body));
		request.remote_address = remote;
		if (!token.empty()) request.headers.emplace_back("x-concordia-client-token", token);
		return routes().handle(request, context);
	}
	std::string issue(std::vector<std::string> grants, std::optional<std::string> owner = std::nullopt) { return clients.create("test", grants, owner).token; }
};

std::string error_of(const lapilli::http::ServerResponse& response) { return lapilli::json::parse(response.body).value("error", std::string()); }

//CLI と MCP が送った要求を覚え、決めた答えを返す
struct FakeCc {
	std::vector<lapilli::http::ClientRequest> asked;
	int status = 200;
	std::string body = R"({"ok":true})";
	interfaces::Fetch fetch() {
		return [this](const lapilli::http::ClientRequest& request) {
			asked.push_back(request);
			if (status == 0) throw std::runtime_error("reset");
			lapilli::http::ClientResponse out;
			out.status = status;
			out.body = body;
			return out;
		};
	}
	[[nodiscard]] std::string header(const std::string& name) const {
		for (const auto& [key, value] : asked.back().headers) {
			if (key == name) return value;
		}
		return {};
	}
};

struct Cli {
	FakeCc cc;
	std::ostringstream out, err;
	std::vector<std::string> replies;	//端末で打つ字
	bool interactive = false;
	std::optional<std::string> admin;

	int run(const std::vector<std::string>& args) {
		out.str("");
		err.str("");
		const auto next = [this](const std::string&) {
			if (replies.empty()) return std::string();
			auto line = replies.front();
			replies.erase(replies.begin());
			return line;
		};
		interfaces::CliDeps deps{{"http://cc.test", "cci_test"}, admin, cc.fetch(), {interactive, next, next},
			[](const std::string& path) { return path == "body.md" ? std::optional<std::string>("長い\n文") : std::nullopt; }, &out, &err};
		return interfaces::run_cli(args, deps);
	}
};

} // namespace

LAPILLI_TEST("操作の一覧: 名前は 1 つずつで、道の欄と入力が合い、どの操作も自分自身に照らされる") {
	std::set<std::string> names, tools;
	for (const auto& operation : interfaces::catalog()) {
		LAPILLI_CHECK(names.insert(operation.name()).second);
		LAPILLI_CHECK(tools.insert(operation.tool_name()).second);
		Json input = Json::object();
		std::size_t in_path = 0;
		for (const auto& [where, field] : operation.inputs) {
			if (where == interfaces::Where::Path) {
				++in_path;
				LAPILLI_CHECK(field.required && operation.path.find(":" + field.name) != std::string::npos);
				input[field.name] = "a/b";
			} else if (where == interfaces::Where::Query) {
				input[field.name] = field.schema.contains("enum") ? field.schema.at("enum").at(0) : Json("1");
			} else {
				input[field.name] = 1;
			}
		}
		LAPILLI_CHECK_EQ(static_cast<std::size_t>(std::count(operation.path.begin(), operation.path.end(), ':')), in_path);
		if (operation.level == Level::Read) LAPILLI_CHECK_EQ(operation.method, "GET");
		if (operation.level == Level::Write) LAPILLI_CHECK(operation.method != "GET" && operation.method != "DELETE");
		const auto call = interfaces::call_of(operation, input);
		const auto* found = interfaces::match_operation(test::InboundSites::request(call.method, call.path, call.body ? stringify(*call.body) : ""));
		LAPILLI_CHECK(found == &operation);
	}
}

LAPILLI_TEST("操作の一覧: どの道も C++ 版の口にある") {
	Fixture f;
	const auto routes = f.routes();
	std::string missing;
	//組み立てていないと道ごと消える機能 (組織モードだけの物・DB が要る物)。サーバーを立てて確かめる
	//画面だけの操作 (web_only) は、本物の Cc を動かす monad/tests/answers.mjs が、1 つずつ呼んで確かめる
	const std::set<std::string> kNeedsServer = {"desk", "testing", "confirms", "services", "teams", "dictionary", "changes", "rules"};
	for (const auto& operation : interfaces::catalog()) {
		if (kNeedsServer.contains(operation.group) || !operation.web_only.empty() || operation.name() == "clients.revoke") continue;
		Json input = Json::object();
		for (const auto& [where, field] : operation.inputs) {
			if (where == interfaces::Where::Path) input[field.name] = "1";
		}
		const auto call = interfaces::call_of(operation, input);
		const auto response = routes.handle(test::InboundSites::request(call.method, call.path, call.body ? stringify(*call.body) : ""), test::InboundSites::admin());
		//組み立てていない機能は 503 などを返す。道が無い・写していないだけが誤り
		const auto body = lapilli::json::try_parse(response.body).value_or(Json::object());
		const auto error = body.is_object() && body.contains("error") ? body.at("error") : Json(nullptr);
		if (response.status == 405 || error == Json("not_ported") || (response.status == 404 && error == Json("not_found"))) missing += operation.name() + " " + std::to_string(response.status) + "\n";
	}
	LAPILLI_CHECK_EQ(missing, "");
}

LAPILLI_TEST("仕様書の表は一覧から作った物と同じ") {
	std::ifstream file(std::string(CONCORDIA_PARITY_DIR) + "/../../../spec/feature/cc-interfaces.md", std::ios::binary);
	std::string text(std::istreambuf_iterator<char>(file), {});
	std::erase(text, '\r');
	const std::string begin = "<!-- catalog:begin -->\n", end = "<!-- catalog:end -->";
	const auto from = text.find(begin);
	LAPILLI_CHECK(from != std::string::npos);
	LAPILLI_CHECK(text.substr(from + begin.size(), text.find(end) - from - begin.size()) == interfaces::catalog_markdown());
}

LAPILLI_TEST("鍵の付いた要求は、一覧にあって権限のある操作だけを通す") {
	Fixture f;
	const auto reader = f.issue({"tasks:read"});
	LAPILLI_CHECK_EQ(f.call(reader, "GET", "/v1/federation/tasks").status, 200);
	//管理者でない tailnet からも、鍵があれば読める
	LAPILLI_CHECK_EQ(f.call(reader, "GET", "/v1/federation/tasks", {}, "100.64.1.2").status, 200);
	LAPILLI_CHECK_EQ(f.call("", "GET", "/v1/federation/tasks", {}, "100.64.1.2").status, 403);
	LAPILLI_CHECK_EQ(error_of(f.call(reader, "GET", "/v1/federation/tasks", {}, "203.0.113.5")), "remote_not_allowed");
	LAPILLI_CHECK_EQ(error_of(f.call(reader, "GET", "/v1/project-codes")), "grant_missing");
	LAPILLI_CHECK_EQ(error_of(f.call(reader, "GET", "/v1/privacy/people/discord/1")), "operation_not_listed");
	LAPILLI_CHECK_EQ(error_of(f.call(reader, "GET", "/v1/federation/tasks?x=1")), "operation_not_listed");
	LAPILLI_CHECK_EQ(error_of(f.call("cci_wrong", "GET", "/v1/federation/tasks")), "invalid_client_token");
	http::RequestContext tunnel;
	tunnel.public_side = true;
	LAPILLI_CHECK_EQ(error_of(f.call(reader, "GET", "/v1/federation/tasks", {}, "127.0.0.1", tunnel)), "not_public");
	f.enabled = false;
	LAPILLI_CHECK_EQ(error_of(f.call(reader, "GET", "/v1/federation/tasks")), "interfaces_disabled");
	LAPILLI_CHECK_EQ(f.call("", "GET", "/v1/federation/tasks").status, 200);
}

LAPILLI_TEST("人の権限が要る操作は、どの鍵でも、管理トークンを添えても通らない") {
	Fixture f;
	const auto all = f.issue({"*:read", "*:write"});
	std::string passed;
	for (const auto& operation : interfaces::catalog()) {
		if (operation.level != Level::Human && operation.web_only.empty()) continue;
		//同じ道の、段の違う操作と見分けられるように、中身も送る (desk.submit と desk.submit-for)
		Json input = Json::object();
		for (const auto& [where, field] : operation.inputs) input[field.name] = "1";
		const auto call = interfaces::call_of(operation, input);
		const auto response = f.call(all, call.method, call.path, call.body ? stringify(*call.body) : "", "127.0.0.1", test::InboundSites::admin());
		if (response.status != 403 || error_of(response) != "human_only") passed += operation.name() + " " + std::to_string(response.status) + " " + error_of(response) + "\n";
	}
	LAPILLI_CHECK_EQ(passed, "");
	LAPILLI_CHECK(f.ledger.list().empty());
	LAPILLI_CHECK(!interfaces::is_grant("cards:human") && !interfaces::is_grant("*:human") && !interfaces::is_grant("nope:read") && interfaces::is_grant("cards:read"));
	//同じ道でも、人の作業を「済み」にするのは人だけ
	LAPILLI_CHECK_EQ(error_of(f.call(all, "PATCH", "/v1/control/cards/c1", R"({"done":true})")), "human_only");
	LAPILLI_CHECK_EQ(error_of(f.call(all, "PATCH", "/v1/control/cards/c1", R"({"priority":"high","done":true})")), "operation_not_listed");
}

LAPILLI_TEST("鍵: 平文は発行のときだけ、失効すれば使えない、書いた操作は名前だけを残す") {
	Fixture f;
	const auto admin = test::InboundSites::admin();
	LAPILLI_CHECK_EQ(f.call("", "POST", "/v1/admin/interface-clients", R"({"name":"ai","grants":["testing:write"]})").status, 403);	//管理トークンが設定されていない
	LAPILLI_CHECK_EQ(f.call("", "POST", "/v1/admin/interface-clients", R"({"name":"ai","grants":["cards:human"]})", "127.0.0.1", admin).status, 400);
	const auto made = f.call("", "POST", "/v1/admin/interface-clients", R"({"name":"ai","grants":["testing:write","cards:read"],"owner_user_id":"user-a"})", "127.0.0.1", admin);
	LAPILLI_CHECK_EQ(made.status, 201);
	const auto body = lapilli::json::parse(made.body);
	const auto token = body.at("token").get<std::string>();
	const auto id = body.at("client").at("id").get<std::string>();
	const auto self = lapilli::json::parse(f.call(token, "GET", "/v1/interfaces/self").body);
	LAPILLI_CHECK_EQ(self.at("operations"), Json::array({"cards.list", "testing.claim", "testing.release"}));
	f.call(token, "POST", "/v1/testing/claim", R"({"session_id":"ai","service":"x","note":"見せない文"})");
	const auto listed = f.call("", "GET", "/v1/admin/interface-clients", {}, "127.0.0.1", admin);
	LAPILLI_CHECK(listed.body.find(token) == std::string::npos && listed.body.find("sha256") == std::string::npos);
	const auto calls = f.call("", "GET", "/v1/admin/interface-clients/calls", {}, "127.0.0.1", admin);
	LAPILLI_CHECK_EQ(lapilli::json::parse(calls.body).at("calls").at(0).at("operation"), Json("testing.claim"));
	LAPILLI_CHECK(calls.body.find("見せない文") == std::string::npos);
	LAPILLI_CHECK_EQ(f.call("", "POST", "/v1/admin/interface-clients/" + id + "/revoke", "{}", "127.0.0.1", admin).status, 200);
	LAPILLI_CHECK_EQ(error_of(f.call(token, "GET", "/v1/interfaces/self")), "invalid_client_token");
	LAPILLI_CHECK_EQ(f.call("", "POST", "/v1/admin/interface-clients/" + id + "/revoke", "{}", "127.0.0.1", admin).status, 404);
	f.now += 91LL * 24 * 3600 * 1000;
	f.clients.sweep();
	LAPILLI_CHECK(f.clients.calls(10).empty());
}

LAPILLI_TEST("CLI: 欄を型どおりに読み、鍵を付けて呼ぶ") {
	Cli cli;
	LAPILLI_CHECK_EQ(cli.run({"cards", "list", "--state", "open"}), 0);
	LAPILLI_CHECK_EQ(cli.cc.asked.back().url, "http://cc.test/v1/control/cards?state=open");
	LAPILLI_CHECK_EQ(cli.cc.header("x-concordia-client-token"), "cci_test");
	LAPILLI_CHECK_EQ(cli.run({"desk", "submit", "--client-request-id", "r1", "--body-file", "body.md"}), 0);
	LAPILLI_CHECK_EQ(lapilli::json::parse(cli.cc.asked.back().body), (Json{{"client_request_id", "r1"}, {"body", "長い\n文"}}));
	LAPILLI_CHECK_EQ(cli.run({"hooks", "list", "--limit", "20"}), 0);
	LAPILLI_CHECK(cli.cc.asked.back().url.ends_with("/v1/harness/audit?limit=20"));
	const auto sent = cli.cc.asked.size();
	for (const auto& args : std::vector<std::vector<std::string>>{{"cards", "nope"}, {"cards"}, {"cards", "list", "--state", "x"}, {"cards", "list", "--state"}, {"cards", "list", "--other", "1"},
			 {"hooks", "list", "--limit", "x"}, {"desk", "submit", "--client-request-id", "r"}, {"desk", "submit", "--body-file", "none"}, {}}) {
		LAPILLI_CHECK_EQ(cli.run(args), 2);
	}
	LAPILLI_CHECK_EQ(cli.cc.asked.size(), sent);
	cli.cc.status = 403;
	LAPILLI_CHECK_EQ(cli.run({"cards", "list"}), 1);
	cli.cc.status = 0;
	LAPILLI_CHECK_EQ(cli.run({"cards", "list"}), 1);
	LAPILLI_CHECK_EQ(cli.run({"testing", "release", "--session-id", "s"}), 4);
	LAPILLI_CHECK(cli.out.str().find("result_unknown") != std::string::npos);
	LAPILLI_CHECK_EQ(cli.run({"help", "cards"}), 0);
	LAPILLI_CHECK(cli.out.str().find("--priority high|normal|low") != std::string::npos);
}

LAPILLI_TEST("CLI: 人の権限が要る操作は、端末の前の人が y と打ったときだけ、管理トークンで呼ぶ") {
	Cli cli;
	cli.admin = "admin-secret";
	const std::vector<std::string> run = {"proposals", "run", "--id", "lp_1", "--commander", "claude", "--stages", "design,implement"};
	LAPILLI_CHECK_EQ(cli.run(run), 3);
	cli.interactive = true;
	cli.replies = {"yes"};
	LAPILLI_CHECK_EQ(cli.run(run), 3);
	LAPILLI_CHECK(cli.cc.asked.empty());
	cli.replies = {"y"};
	LAPILLI_CHECK_EQ(cli.run(run), 0);
	LAPILLI_CHECK_EQ(cli.cc.header("x-concordia-admin-token"), "admin-secret");
	LAPILLI_CHECK_EQ(cli.cc.header("x-concordia-client-token"), "");
	LAPILLI_CHECK_EQ(lapilli::json::parse(cli.cc.asked.back().body), (Json{{"stages", Json::array({"design", "implement"})}, {"commander", "claude"}}));
	LAPILLI_CHECK(cli.err.str().find("admin-secret") == std::string::npos && cli.out.str().find("admin-secret") == std::string::npos);
	//トークンが env に無ければ端末で聞く。空なら動かさない
	cli.admin.reset();
	cli.replies = {"y", " typed "};
	LAPILLI_CHECK_EQ(cli.run(run), 0);
	LAPILLI_CHECK_EQ(cli.cc.header("x-concordia-admin-token"), "typed");
	cli.replies = {"y", ""};
	LAPILLI_CHECK_EQ(cli.run(run), 3);
	LAPILLI_CHECK_EQ(cli.run({"cards", "answer", "--id", "c", "--answer", "はい"}), 3);
}

LAPILLI_TEST("結果が分からない失敗を、断られたのと分ける") {
	const auto call = [](const char* method, int status, std::string body) {
		FakeCc cc;
		cc.status = status;
		cc.body = std::move(body);
		return interfaces::send({.base_url = "http://cc.test", .client_token = ""}, cc.fetch(), {method, "/x", std::nullopt});
	};
	const std::string timed_out = R"({"error":"handler_timeout"})";
	LAPILLI_CHECK(call("POST", 503, timed_out).unknown);
	LAPILLI_CHECK(call("POST", 500, "{}").unknown);
	LAPILLI_CHECK(call("POST", 0, "").unknown);
	LAPILLI_CHECK(!call("GET", 503, timed_out).unknown);
	LAPILLI_CHECK(!call("GET", 0, "").unknown);
	LAPILLI_CHECK(!call("POST", 503, R"({"error":"desk_disabled"})").unknown);
	LAPILLI_CHECK(!call("POST", 409, "[]").unknown);
	LAPILLI_CHECK(!call("POST", 200, "").unknown);
}

LAPILLI_TEST("MCP: 読む物と書く物だけを道具にし、鍵の権限とグループで絞る") {
	FakeCc cc;
	const interfaces::RemoteConfig config{.base_url = "http://cc.test", .client_token = "cci_test"};
	const auto all = interfaces::make_mcp_service(config, cc.fetch(), {}, std::nullopt);
	for (const auto& tool : all.tools) {
		const auto found = std::find_if(interfaces::catalog().begin(), interfaces::catalog().end(), [&](const auto& operation) { return operation.tool_name() == tool.name; });
		LAPILLI_CHECK(found->level != Level::Human);
	}
	cc.body = R"({"name":"ai","grants":[],"operations":["cards.list","cards.triage"]})";
	const auto allowed = interfaces::allowed_operations(config, cc.fetch());
	const auto names = [](const interfaces::McpService& service) {
		Json out = Json::array();
		for (const auto& tool : service.tools) out.push_back(tool.name);
		return out;
	};
	LAPILLI_CHECK_EQ(names(interfaces::make_mcp_service(config, cc.fetch(), {}, allowed)), Json::array({"cards_list", "cards_triage"}));
	LAPILLI_CHECK_EQ(names(interfaces::make_mcp_service(config, cc.fetch(), interfaces::parse_mcp_options({"--groups", "cards,settings", "--read-only"}), std::nullopt)),
		Json::array({"cards_list", "settings_list", "settings_state"}));
	const auto service = interfaces::make_mcp_service(config, cc.fetch(), {}, allowed);
	const auto ask = [&](const char* name, const Json& arguments) {
		const auto line = interfaces::answer_line(service, stringify(Json{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", name}, {"arguments", arguments}}}}));
		return lapilli::json::parse(*line).at("result");
	};
	cc.body = R"({"cards":[]})";
	const auto listed = ask("cards_list", Json{{"state", "open"}});
	LAPILLI_CHECK(!listed.contains("isError"));
	LAPILLI_CHECK_EQ(cc.asked.back().url, "http://cc.test/v1/control/cards?state=open");
	const auto sent = cc.asked.size();
	LAPILLI_CHECK(ask("cards_list", Json{{"state", "x"}}).value("isError", false));
	LAPILLI_CHECK(ask("cards_done", Json{{"id", "c"}}).value("isError", false));
	LAPILLI_CHECK_EQ(cc.asked.size(), sent);
	cc.status = 503;
	LAPILLI_CHECK(ask("cards_list", Json::object()).value("isError", false));
	bool refused = false;
	try {
		(void)interfaces::allowed_operations(config, cc.fetch());
	} catch (const std::runtime_error&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}
