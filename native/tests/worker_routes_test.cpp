// Domain: session-runs
// ワーカー用 Cc の口: 渡す物、付ける物、断る物。管制は偽物。
#include "http/nexus_caller.hpp"
#include "http/session_run_routes.hpp"
#include "http/worker_routes.hpp"
#include "config/role.hpp"

#include <lapilli/test/check.hpp>

#include <string>
#include <vector>

using namespace concordia;
using lapilli::http::ServerRequest;

namespace {

struct FakeControl final : http::WorkerControl {
	std::vector<std::string> asked;
	http::ControlAnswer answer{200, R"({"ok":true})"};
	http::ControlAnswer launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) override {
		asked.push_back(std::string(name_of(call)) + "|" + site + "|" + token + "|" + body);
		return answer;
	}
	http::ControlAnswer attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) override {
		asked.push_back(std::string(name_of(call)) + "|" + proof + "|" + body);
		return answer;
	}
};

struct World {
	FakeControl control;
	http::WorkerRouteDeps deps{&control, "exchange-secret", [] { return lapilli::Json{{"ok", true}}; }};
	lapilli::http::ServerResponse send(const std::string& method, const std::string& path, const std::string& body = "", lapilli::http::Headers headers = {}, const std::string& from = "127.0.0.1") {
		ServerRequest request;
		request.method = method;
		request.path = path;
		request.target = path;
		request.body = body;
		request.headers = std::move(headers);
		request.remote_address = from;
		return http::handle_worker(deps, request);
	}
};

const lapilli::http::Headers kSite = {{"x-concordia-site-id", " site-a "}, {"authorization", "Bearer site-token"}};

} // namespace

LAPILLI_TEST("起動役の要求は、名乗りと本文をそのまま管制へ渡し、答えをそのまま返す") {
	World world;
	world.control.answer = {409, R"({"error":"x"})"};
	LAPILLI_CHECK_EQ(world.send("GET", "/v1/nexus/session-runs", "", kSite).status, 409);
	const auto launched = world.send("POST", "/v1/nexus/session-runs/launch", "{ broken", kSite);
	LAPILLI_CHECK_EQ(launched.body, std::string(R"({"error":"x"})"));
	LAPILLI_CHECK_EQ(lapilli::http::header_value(launched.headers, "cache-control").value_or(""), std::string("private, no-store"));
	(void)world.send("POST", "/v1/nexus/session-runs/receipt", "{}", kSite);
	LAPILLI_CHECK(world.control.asked == (std::vector<std::string>{"reserved|site-a|site-token|", "launch|site-a|site-token|{ broken", "receipt|site-a|site-token|{}"}));
}

LAPILLI_TEST("claim には、来た見出しでなくこの環境の交換用の資格を付け、答えには出さない") {
	World world;
	const auto answer = world.send("POST", "/v1/session-runs/attempts/claim", "{}", {{std::string(http::kExchangeCredentialHeader), "from-runner"}});
	LAPILLI_CHECK_EQ(answer.status, 200);
	LAPILLI_CHECK(answer.body.find("exchange-secret") == std::string::npos);
	(void)world.send("POST", "/v1/session-runs/attempts/report", "r", {{"authorization", "Bearer key-1"}});
	(void)world.send("POST", "/v1/session-runs/attempts/finish", "f", {{"authorization", "Bearer key-1"}});
	LAPILLI_CHECK(world.control.asked == (std::vector<std::string>{"claim|exchange-secret|{}", "report|key-1|r", "finish|key-1|f"}));
}

LAPILLI_TEST("名乗りの無い要求、知らない道、別の PC とブラウザからの要求は、管制へ渡さない") {
	World world;
	LAPILLI_CHECK_EQ(world.send("GET", "/v1/nexus/session-runs").status, 401);
	LAPILLI_CHECK_EQ(world.send("POST", "/v1/session-runs/attempts/report", "{}").status, 401);
	LAPILLI_CHECK_EQ(world.send("GET", "/v1/nexus/session-runs/launch", "", kSite).status, 405);
	LAPILLI_CHECK_EQ(world.send("POST", "/v1/nexus/session-runs", "", kSite).status, 405);
	LAPILLI_CHECK_EQ(world.send("GET", "/v1/session-runs/attempts/claim").status, 405);
	for (const char* path : {"/v1/nexus/session-runs/reserved", "/v1/session-runs", "/v1/session-runs/attempts", "/v1/session-runs/attempts/other", "/v1/admin/session-runs", "/"}) {
		LAPILLI_CHECK_EQ(world.send("POST", path, "{}", kSite).status, 404);
	}
	LAPILLI_CHECK_EQ(world.send("GET", "/v1/nexus/session-runs", "", kSite, "100.70.1.2").status, 403);
	auto browser = kSite;
	browser.emplace_back("origin", "http://localhost");
	LAPILLI_CHECK_EQ(world.send("GET", "/v1/nexus/session-runs", "", browser).status, 403);
	LAPILLI_CHECK(world.control.asked.empty());
	LAPILLI_CHECK_EQ(world.send("GET", "/health").status, 200);
}

LAPILLI_TEST("役は決まった語だけで、無ければ 1 台で全部やる") {
	LAPILLI_CHECK(config::read_role(config::MapEnv()) == config::Role::single);
	LAPILLI_CHECK(config::read_role(config::MapEnv({{"CONCORDIA_ROLE", "control"}})) == config::Role::control);
	LAPILLI_CHECK(config::read_role(config::MapEnv({{"CONCORDIA_ROLE", "worker"}})) == config::Role::worker);
	bool refused = false;
	try {
		(void)config::read_role(config::MapEnv({{"CONCORDIA_ROLE", "Worker"}}));
	} catch (const std::invalid_argument&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}
