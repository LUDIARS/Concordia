// Domain: worker-gate
// 公開の 443 でつなぐ道。管制の口と子の道は本物で、127.0.0.1 の平文の HTTP と WebSocket でつなぐ (TLS は入り口が終わらせる前提。TLS を通す試験は tests/e2e/session_run_loop.mjs)。
// 台帳も本物。
#include "interfaces/worker_token_command.hpp"
#include "review_relay_support.hpp"
#include "session_runs_support.hpp"
#include "state_mirror/mirror.hpp"
#include "worker/config.hpp"
#include "worker/gate_control.hpp"
#include "worker_gate/runtime.hpp"

#include <lapilli/http/client.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

using namespace concordia;
using namespace concordia::worker_gate;
using lapilli::Json;
using session_runs::AttemptCall;
using session_runs::LauncherCall;
using worker::GateControl;
using worker::GatePlace;

namespace {

const std::string kName = "concordia_worker_vm";

std::uint16_t free_port() {
	lapilli::http::Server probe({}, [](lapilli::http::ServerRequest&&, const lapilli::http::Responder&) {});
	return probe.listen();
}
void wait_until(const std::function<bool()>& ready) {
	for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20); std::chrono::steady_clock::now() < until;) {
		if (ready()) return;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	throw lapilli::test::Failure("it never came");
}

struct World {
	test::RunWorld runs;
	test::TempDb gate_data;
	std::atomic<std::int64_t> now = test::kRunStart;
	std::uint16_t port = free_port();
	std::string base = "http://127.0.0.1:" + std::to_string(port);
	std::vector<std::string> logs;
	std::mutex logs_mutex;
	std::function<session_runs::CallAnswer(const std::string&, const std::string&)> state = [](const std::string& worker, const std::string& body) { return session_runs::CallAnswer{200, Json{{"from", worker}, {"body", body}}}; };
	std::function<session_runs::CallAnswer(const std::string&, const std::string&)> review;
	std::unique_ptr<Runtime> gate;

	World() {
		runs.ready();
		open();
	}
	void open() {
		gate = std::make_unique<Runtime>(gate_data.open(), GateConfig{.url = *parse_gate_url(base), .port = port},
			Runtime::Parts{.ledger = runs.ledger.get(), .sites = &runs.net.sites,
				.state = [this](const std::string& worker, const std::string& body) { return state(worker, body); },
				.harness = {},
				.think = [](const std::string& worker, const std::string& body) { return session_runs::CallAnswer{200, Json{{"from", worker}, {"bytes", body.size()}}}; },
				.loop = [](const std::string& site, const std::string& body) { return session_runs::CallAnswer{200, Json{{"site", site}, {"body", body}}}; },
				.review = [this](const std::string& worker, const std::string& body) { return review ? review(worker, body) : session_runs::error_answer(503, "review_not_open"); },
				.others = {{"concordia_worker_office", {"site-b"}}},
				.now_ms = [this] { return now.load(); },
				.log = [this](const std::string& line) {
					const std::lock_guard lock(logs_mutex);
					logs.push_back(line);
				}});
		(void)gate->start();
	}
	GatePlace place(const std::string& token, const std::string& name = kName) const { return {.control = *parse_gate_url(base), .worker = name, .token = token}; }
	//管制の画面で出したトークン
	GatePlace issued(int days = 90) { return place(gate->tokens().issue(kName, {"site-a"}, days, "user-1").value().token); }
	GatePlace rotated() { return place(token_routes(*gate).rotate(kName, 90, "user-2").value().token); }
	bool revoke() { return token_routes(*gate).revoke(kName, "user-2"); }
	std::unique_ptr<GateControl> connect(const GatePlace& where, bool use_socket) {
		return std::make_unique<GateControl>(where, GateControl::Options{.now_ms = [this] { return now.load(); }, .log = {}, .use_socket = use_socket});
	}
	worker::ControlAnswer reserved(GateControl& control) { return control.launcher(LauncherCall::Reserved, "site-a", runs.net.tokens.at("site-a"), ""); }
	static Json json(const worker::ControlAnswer& answer, int status = 200) {
		LAPILLI_CHECK_EQ(answer.status, status);
		return lapilli::json::parse(answer.body);
	}

	struct Told {
		int status = 0;
		Json body;
	};
	//要求を手で作って送る。more は同じ名前の見出しを置き換える。空の値なら付けない
	Told send(const std::string& token, const std::string& message, const std::map<std::string, std::string>& more = {}, const std::string& path = kCallPath, const std::string& method = "POST") const {
		std::map<std::string, std::string> headers{{"authorization", bearer(token)}, {kWorkerHeader, kName}};
		for (const auto& [name, value] : more) headers[name] = value;
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = base + path;
		for (const auto& [name, value] : headers) {
			if (!value.empty()) request.headers.emplace_back(name, value);
		}
		if (method == "POST") request.body = message;
		const auto response = lapilli::http::fetch(request);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json())};
	}
	static std::string hello(const Json& more = Json::object()) { return test::merged(Json{{"v", kGateVersion}, {"id", "a"}, {"call", "hello"}}, more).dump(); }
};

} // namespace

LAPILLI_TEST("トークンの見出しと、管制の URL は、決まった形だけを読む") {
	const auto token = std::string(kTokenPrefix) + std::string(43, 'a');
	LAPILLI_CHECK_EQ(read_bearer(bearer(token)).value(), token);
	LAPILLI_CHECK_EQ(read_bearer("bearer " + token).value(), token);
	for (const auto& bad : std::vector<std::string>{"", token, "Basic " + token, "Bearer", "Bearer ", "Bearer  " + token, "Bearer " + token + "a", "Bearer " + token.substr(1), "Bearer " + token.substr(0, token.size() - 1) + "="}) LAPILLI_CHECK(!read_bearer(bad));
	LAPILLI_CHECK(!read_bearer(std::nullopt));
	for (const char* url : {"https://cc.example.com", "https://cc.example.com:8443/", "http://127.0.0.1:1"}) LAPILLI_CHECK(parse_gate_url(url).has_value());
	for (const char* url : {"http://cc.example.com", "https://cc.example.com/x", "https://cc.example.com/?a=1", "https://u@cc.example.com", "wss://cc.example.com", ""}) LAPILLI_CHECK(!parse_gate_url(url));
}

LAPILLI_TEST("トークンは 1 台に 1 つ。1 つの拠点を 2 台に任せず、平文は残さない") {
	World world;
	auto& list = world.gate->tokens();
	const auto why = [&](const std::string& name, const std::set<std::string>& sites, int days = 90) { return list.issue(name, sites, days, "o").error_or("made"); };
	for (const char* name : {"concordia", "concordia_worker_", "concordia-worker-a", "concordia_worker_a-b", "concordia_worker_A"}) LAPILLI_CHECK_EQ(why(name, {"site-a"}), std::string("invalid_name"));
	LAPILLI_CHECK_EQ(why("concordia_worker_" + std::string(34, 'a'), {"site-a"}), std::string("invalid_name"));
	LAPILLI_CHECK_EQ(why("concordia_worker_office", {"site-a"}), std::string("name_taken"));
	LAPILLI_CHECK_EQ(why(kName, {}), std::string("invalid_sites"));
	LAPILLI_CHECK_EQ(why(kName, {"site-none"}), std::string("invalid_sites"));
	LAPILLI_CHECK_EQ(why(kName, {"site-b"}), std::string("site_taken"));
	for (const int days : {0, -1, kMostTokenDays + 1}) LAPILLI_CHECK_EQ(why(kName, {"site-a"}, days), std::string("invalid_days"));
	const auto made = list.issue(kName, {"site-a"}, 1, "user-1");
	LAPILLI_CHECK(made && is_token(made->token) && made->expires_at == world.now + 86'400'000);
	LAPILLI_CHECK_EQ(why(kName, {"site-a"}), std::string("already_issued"));
	LAPILLI_CHECK_EQ(why("concordia_worker_third", {"site-a"}), std::string("site_taken"));
	LAPILLI_CHECK(list.serves(kName, "site-a") && !list.serves(kName, "site-b") && !list.serves("concordia_worker_third", "site-a"));
	//一覧にも DB のファイルにも、平文は無い
	LAPILLI_CHECK_EQ(list.view().at(0).at("issuedBy").get<std::string>(), std::string("user-1"));
	LAPILLI_CHECK(list.view().dump().find(made->token) == std::string::npos);
	for (const auto& file : std::filesystem::directory_iterator(world.gate_data.dir)) {
		std::ifstream in(file.path(), std::ios::binary);
		LAPILLI_CHECK(std::string(std::istreambuf_iterator<char>(in), {}).find(made->token) == std::string::npos);
	}
	//起動し直しても残る
	world.gate.reset();
	world.open();
	LAPILLI_CHECK_EQ(world.gate->tokens().open(made->token).value().worker, kName);
	//期限が来たら、その場で使えない。名前も拠点も空く
	world.now += 86'400'000;
	LAPILLI_CHECK(!world.gate->tokens().open(made->token) && !world.gate->tokens().serves(kName, "site-a") && world.gate->tokens().view().empty());
	LAPILLI_CHECK(world.gate->tokens().issue("concordia_worker_third", {"site-a"}, 1, "user-1").has_value());
	LAPILLI_CHECK(world.gate->tokens().revoke("concordia_worker_third", "user-1") && !world.gate->tokens().revoke("concordia_worker_third", "user-1"));
}

LAPILLI_TEST("WSS でも、要求 1 つずつの道でも、予約から結果まで同じに進む") {
	World world;
	const auto me = world.issued();
	for (const bool socket : {true, false}) {
		const auto control = world.connect(me, socket);
		if (socket) wait_until([&] { return control->route() == "wss"; });
		const auto run = world.runs.submit(world.runs.order(socket ? "wss" : "https")).body.at("run");
		const auto rows = World::json(world.reserved(*control)).at("reserved");
		LAPILLI_CHECK_EQ(rows.size(), std::size_t{1});
		const auto ask = test::FakeLauncher::ask_of(rows[0]).dump();
		const auto launch = [&] { return World::json(control->launcher(LauncherCall::Launch, "site-a", world.runs.net.tokens.at("site-a"), ask)); };
		LAPILLI_CHECK(launch().at("granted").get<bool>());
		LAPILLI_CHECK_EQ(launch().at("reason").get<std::string>(), std::string("already_launched"));
		test::FakeRunner runner{world.runs, rows[0].at("attemptId").get<std::string>()};
		const auto claimed = World::json(control->attempt(AttemptCall::Claim, world.runs.credentials.at("claude-a"), runner.claim_body().dump()));
		LAPILLI_CHECK(claimed.at("granted").get<bool>());
		const auto finished = control->attempt(AttemptCall::Finish, claimed.at("key").get<std::string>(), runner.finish_body().dump());
		LAPILLI_CHECK_EQ(World::json(finished).at("status").get<std::string>(), std::string("accepted"));
		LAPILLI_CHECK_EQ(world.runs.state(run.at("requestId").get<std::string>()), std::string("succeeded"));
		LAPILLI_CHECK(control->connected());
		LAPILLI_CHECK_EQ(control->route(), std::string(socket ? "wss" : "https"));
	}
	const auto view = world.gate->gate().workers();
	LAPILLI_CHECK(view.at(0).at("lastSeenAt").is_string() && view.at(0).at("lastUsedAt").is_string());
	for (const auto& line : world.logs) LAPILLI_CHECK(line.find(world.runs.credentials.at("claude-a")) == std::string::npos && line.find(me.token) == std::string::npos);
}

LAPILLI_TEST("トークンの無い・違う要求、ブラウザ、別の Host、別の道は断る") {
	World world;
	const auto token = world.issued().token;
	LAPILLI_CHECK_EQ(world.send(token, World::hello()).body.at("status").get<int>(), 200);
	const auto path = worker_path(kName, false);
	LAPILLI_CHECK_EQ(world.send(token, World::hello(), {}, path).status, 200);
	LAPILLI_CHECK_EQ(world.send(token, World::hello(), {}, path + "?x=1").status, 404);
	LAPILLI_CHECK_EQ(world.send(token, World::hello(), {}, worker_path("concordia_worker_other", false)).status, 404);
	LAPILLI_CHECK_EQ(world.send(token, World::hello(), {{kWorkerHeader, "concordia_worker_other"}}, worker_path("concordia_worker_other", false)).status, 403);
	const auto other = std::string(kTokenPrefix) + std::string(43, 'a');
	for (const auto& headers : {std::map<std::string, std::string>{{"authorization", ""}}, {{"authorization", token}}, {{"authorization", bearer(other)}}, {{"authorization", bearer(token + "x")}}}) {
		LAPILLI_CHECK_EQ(world.send(token, World::hello(), headers).status, 401);
	}
	for (const char* name : {"", "concordia_worker_other"}) LAPILLI_CHECK_EQ(world.send(token, World::hello(), {{kWorkerHeader, name}}).status, 403);
	LAPILLI_CHECK_EQ(world.send(token, World::hello(), {{"origin", world.base}}).status, 403);
	LAPILLI_CHECK_EQ(world.send(token, World::hello(), {{"host", "localhost:" + std::to_string(world.port)}}).status, 403);
	for (const char* path : {"/", "/v1/health", "/v1/admin/session-runs", "/v1/admin/worker-tokens", "/worker", "/worker/call/", "/worker/call?x=1"}) LAPILLI_CHECK_EQ(world.send(token, World::hello(), {}, path).status, 404);
	LAPILLI_CHECK_EQ(world.send(token, "", {}, kSocketPath, "GET").status, 405);
	//形の違う要求
	for (const std::string& bad : {std::string(), std::string("x"), std::string("[]"), World::hello(Json{{"v", 1}}), World::hello(Json{{"id", ""}}), World::hello(Json{{"id", std::string(65, 'a')}})}) {
		LAPILLI_CHECK_EQ(world.send(token, bad).body.value("refused", ""), std::string("bad_request"));
	}
	for (const auto& call : {Json{{"call", "other"}}, Json{{"call", "launcher"}, {"params", Json{{"call", "launch"}}}}, Json{{"call", "launcher"}}}) LAPILLI_CHECK_EQ(world.send(token, World::hello(call)).body.at("status").get<int>(), 400);
	//大きすぎる物は、読み終える前に断って切る
	const auto big = [&] {
		try {
			return world.send(token, std::string(2 * kMaxFrame, 'a')).body.contains("status");
		} catch (const std::exception&) {
			return false;
		}
	};
	LAPILLI_CHECK(!big());
}

LAPILLI_TEST("取り消すと、つながっている WSS もその場で切れ、もうつなげない") {
	World world;
	const auto me = world.issued();
	const auto line = world.connect(me, true);
	const auto short_one = world.connect(me, false);
	wait_until([&] { return line->route() == "wss"; });
	LAPILLI_CHECK_EQ(world.reserved(*short_one).status, 200);
	LAPILLI_CHECK(world.revoke());
	wait_until([&] { return line->route() != "wss"; });
	for (auto* control : {line.get(), short_one.get()}) LAPILLI_CHECK_EQ(control->launcher(LauncherCall::Launch, "site-a", world.runs.net.tokens.at("site-a"), "{}").status, 504);
	LAPILLI_CHECK(short_one->probe().find("トークン") != std::string::npos);
	LAPILLI_CHECK(world.gate->gate().workers().empty());
	//出し直した物では、またつながる
	const auto again = world.connect(world.issued(), true);
	wait_until([&] { return again->route() == "wss"; });
}

LAPILLI_TEST("入れ替えると、前のトークンは短い間だけ残り、期限が来た接続は次の要求で切れる") {
	World world;
	const auto old = world.issued();
	const auto before = world.connect(old, true);
	wait_until([&] { return before->route() == "wss"; });
	const auto fresh = world.rotated();
	LAPILLI_CHECK_EQ(world.reserved(*before).status, 200);	//まだ切れない
	LAPILLI_CHECK(world.gate->gate().workers().at(0).at("previousUntil").is_string());
	LAPILLI_CHECK_EQ(world.connect(fresh, false)->probe(), std::string());
	world.now += kTokenOverlapMs;
	(void)before->recover("{}");
	wait_until([&] { return before->route() != "wss"; });
	LAPILLI_CHECK(!before->probe().empty());
	LAPILLI_CHECK_EQ(world.connect(fresh, false)->probe(), std::string());
	//続けて入れ替えても、使えるのは 2 つまで
	(void)world.rotated();
	(void)world.rotated();
	LAPILLI_CHECK(!world.gate->tokens().open(fresh.token));
	LAPILLI_CHECK_EQ(world.gate->tokens().rotate("concordia_worker_none", 1, "o").error(), std::string("worker_not_found"));
}

LAPILLI_TEST("任せていない拠点の仕事と、その起動先は扱えない") {
	World world;
	const auto control = world.connect(world.issued(), false);
	LAPILLI_CHECK_EQ(control->launcher(LauncherCall::Reserved, "site-b", world.runs.net.tokens.at("site-b"), "").status, 403);
	const auto run = world.runs.submit(world.runs.order("one")).body.at("run").at("requestId").get<std::string>();
	test::FakeRunner runner{world.runs, world.runs.reserved().at(0).at("attemptId").get<std::string>()};
	LAPILLI_CHECK_EQ(control->attempt(AttemptCall::Claim, world.runs.credentials.at("claude-b"), runner.claim_body().dump()).status, 403);
	LAPILLI_CHECK_EQ(world.runs.state(run), std::string("reserved"));
	//別の機械のトークンを置いた取り違えは、理由が分かる
	LAPILLI_CHECK(world.connect(world.place(world.rotated().token, "concordia_worker_other"), false)->probe().find("別の名前") != std::string::npos);
}

LAPILLI_TEST("続けて送りすぎると、待つ時間を付けて断り、子はその間は送らない") {
	World world;
	const auto control = world.connect(world.issued(), false);
	const auto call = [&] { return World::json(control->launcher(LauncherCall::Receipt, "site-a", "t", "{}"), 503).at("error").get<std::string>(); };
	int served = 0;
	while (control->launcher(LauncherCall::Receipt, "site-a", "t", "{}").status == 401 && served < 200) ++served;
	LAPILLI_CHECK(served >= 40 && served < 100);
	LAPILLI_CHECK_EQ(call(), std::string("control_unavailable"));
	world.now += 1'001;
	LAPILLI_CHECK_EQ(control->launcher(LauncherCall::Receipt, "site-a", "t", "{}").status, 401);
}

LAPILLI_TEST("要求 1 つずつの道では、仕事が無い間は 30 秒おきに聞き、その間は前の答えを返す") {
	World world;
	const auto control = world.connect(world.issued(), false);
	const auto count = [&] { return World::json(world.reserved(*control)).at("reserved").size(); };
	LAPILLI_CHECK_EQ(count(), std::size_t{0});
	(void)world.runs.submit(world.runs.order("one"));
	world.now += 25'000;
	LAPILLI_CHECK_EQ(count(), std::size_t{0});	//まだ聞いていない
	LAPILLI_CHECK_EQ(control->launcher(LauncherCall::Reserved, "site-a", "wrong", "").status, 401);	//前の答えは、同じトークンの相手にだけ
	world.now += 9'000;
	LAPILLI_CHECK_EQ(count(), std::size_t{1});
	(void)world.runs.submit(world.runs.order("two", Json{{"input", Json{{"date", "2"}}}}));
	world.now += 6'000;	//仕事がある間は 5 秒おき
	LAPILLI_CHECK_EQ(count(), std::size_t{2});
	world.now += 6'000;
	LAPILLI_CHECK_EQ(count(), std::size_t{2});	//変わっていない (中身は送られてこない)
	//管制が居なければ、間を空ける。控えた答えを、今の答えとして返さない
	world.gate.reset();
	world.now += 6'000;
	LAPILLI_CHECK_EQ(world.reserved(*control).status, 503);
	world.open();
	LAPILLI_CHECK_EQ(world.reserved(*control).status, 503);	//まだ聞かない
	world.now += 70'000;
	LAPILLI_CHECK_EQ(count(), std::size_t{2});
}

LAPILLI_TEST("間の入り口が答えた物は、届いたか分からないと数え、Retry-After の間は何も送らない") {
	std::atomic<int> asked = 0;
	auto entrance = std::make_unique<lapilli::http::Server>(lapilli::http::ServerOptions{}, lapilli::http::synchronous([&](const lapilli::http::ServerRequest&) {
		++asked;
		auto out = lapilli::http::ServerResponse::text(429, "<html>slow down</html>");
		out.headers.emplace_back("retry-after", "30");
		return out;
	}));
	const auto port = entrance->listen();
	entrance->start();
	std::atomic<std::int64_t> now = 1'000'000;
	const GatePlace me{.control = *parse_gate_url("http://127.0.0.1:" + std::to_string(port)), .worker = kName, .token = std::string(kTokenPrefix) + std::string(43, 'a')};
	GateControl control(me, {.now_ms = [&] { return now.load(); }, .log = {}, .use_socket = false});
	LAPILLI_CHECK_EQ(control.recover("{}").status, 504);
	LAPILLI_CHECK_EQ(control.recover("{}").status, 503);
	LAPILLI_CHECK_EQ(asked.load(), 1);
	now += 30'001;
	LAPILLI_CHECK_EQ(control.recover("{}").status, 504);
	LAPILLI_CHECK_EQ(asked.load(), 2);
	entrance->stop();
	entrance->wait();
	entrance.reset();
	now += 60'001;
	LAPILLI_CHECK_EQ(control.recover("{}").status, 503);	//つながらなければ、送っていないと分かる
}

LAPILLI_TEST("接続が切れたら要求 1 つずつの道に替え、開き直したら WSS に戻る") {
	World world;
	GateControl control(world.issued(), {.now_ms = [&] { return world.now.load(); }, .log = {}, .use_socket = true});
	wait_until([&] { return control.route() == "wss"; });
	world.gate.reset();
	wait_until([&] { return control.route() == "https"; });
	world.open();
	wait_until([&] { return control.recover("{}").status == 400; });	//どちらの道でも、台帳の答えが返る
	wait_until([&] { return control.route() == "wss"; });
	(void)world.runs.submit(world.runs.order("one"));
	LAPILLI_CHECK_EQ(World::json(world.reserved(control)).at("reserved").size(), std::size_t{1});
	//同じ機械の 2 本目は、前の 1 本と替わる
	LAPILLI_CHECK(world.gate->gate().workers().at(0).at("connected").get<bool>());
}

LAPILLI_TEST("子の設定は、URL の形で道が決まり、トークンの値は理由に出ない") {
	const auto token = std::string(kTokenPrefix) + std::string(43, 'a');
	std::map<std::string, std::string, std::less<>> secrets{{"CONCORDIA_WORKER_TOKEN", token}, {"CONCORDIA_WORKER_EXCHANGE_CREDENTIAL", std::string(43, 's')}};
	const auto take = [&](std::string_view name) {
		const auto found = secrets.find(name);
		return found == secrets.end() ? std::nullopt : std::optional(found->second);
	};
#ifdef _WIN32
	const std::string endpoint = R"(\\.\pipe\worker)";
	const std::string state = R"(C:\worker.db)";
#else
	const std::string endpoint = "/run/worker.sock";
	const std::string state = "/run/worker.db";
#endif
	std::map<std::string, std::string, std::less<>> env{{"CONCORDIA_WORKER_NAME", kName}, {"CONCORDIA_WORKER_CONTROL_URL", "https://cc.example.com"}, {"CONCORDIA_WORKER_ENDPOINT", endpoint}, {"CONCORDIA_WORKER_STATE_PATH", state}};
	const auto read = [&] { return worker::read_config(config::MapEnv(env), take); };
	const auto config = read();
	LAPILLI_CHECK(config && config->name == kName && std::get<GatePlace>(config->route).token == token);
	secrets["CONCORDIA_WORKER_TOKEN"] = token + "x";
	LAPILLI_CHECK(read().error().starts_with("CONCORDIA_WORKER_TOKEN") && read().error().find(token) == std::string::npos);
	secrets["CONCORDIA_WORKER_TOKEN"] = std::string(kTokenPrefix) + std::string(43, 'b');
	LAPILLI_CHECK_EQ(read()->settings_hash(), config->settings_hash());	//入れ替えても、控えは続けて使える
	//Revisor を読むのに、Cernere の設定も鍵も要らない
	env["CONCORDIA_WORKER_REVISOR_URL"] = "http://127.0.0.1:4240";
	LAPILLI_CHECK(read().error().starts_with("CONCORDIA_WORKER_REVISOR_URL"));
	env["CONCORDIA_WORKER_STATE"] = "1";
	LAPILLI_CHECK_EQ(read()->revisor_url, std::string("http://127.0.0.1:4240"));
	//審査を頼む鍵は、読む先と公開の道がそろった時だけ受ける。値は印に入れない
	const auto reading = read()->settings_hash();
	secrets["CONCORDIA_WORKER_REVISOR_TOKEN"] = "revisor-secret";
	LAPILLI_CHECK(read()->revisor_token == "revisor-secret" && read()->settings_hash() != reading);
	env.erase("CONCORDIA_WORKER_REVISOR_URL");
	LAPILLI_CHECK(read().error().starts_with("CONCORDIA_WORKER_REVISOR_TOKEN") && read().error().find("revisor-secret") == std::string::npos);
	secrets.erase("CONCORDIA_WORKER_REVISOR_TOKEN");
	env["CONCORDIA_WORKER_REVISOR_URL"] = "http://revisor.example.com";
	LAPILLI_CHECK(read().error().starts_with("CONCORDIA_WORKER_REVISOR_URL"));
	env.erase("CONCORDIA_WORKER_REVISOR_URL");
	env["CONCORDIA_WORKER_CONTROL_URL"] = "http://cc.example.com";
	LAPILLI_CHECK(read().error().starts_with("CONCORDIA_WORKER_CONTROL_URL"));
	env["CONCORDIA_WORKER_NAME"] = "somebody";
	LAPILLI_CHECK(read().error().starts_with("CONCORDIA_WORKER_NAME"));
}

LAPILLI_TEST("管制の設定は、2 つそろった時だけ開く") {
	const auto read = [](const char* url, const char* port) {
		std::map<std::string, std::string, std::less<>> env;
		if (url != nullptr) env["CONCORDIA_WORKER_GATE_URL"] = url;
		if (port != nullptr) env["CONCORDIA_WORKER_GATE_PORT"] = port;
		return read_gate_config(config::MapEnv(env));
	};
	LAPILLI_CHECK(!*read(nullptr, nullptr));
	LAPILLI_CHECK((*read("https://cc.example.com", "11114"))->port == 11114);
	LAPILLI_CHECK(read("https://cc.example.com", nullptr).error().starts_with("CONCORDIA_WORKER_GATE_PORT"));
	LAPILLI_CHECK(read("http://cc.example.com", "11114").error().starts_with("CONCORDIA_WORKER_GATE_URL"));
}

LAPILLI_TEST("状態の報告は、送り手の名前をトークンで決めて渡す。受ける所の無い記録は 503") {
	World world;
	const auto me = world.issued();
	for (const bool socket : {false, true}) {
		const auto control = world.connect(me, socket);
		if (socket) wait_until([&] { return control->route() == "wss"; });
		const auto taken = World::json(control->put(chain::RelayCall::State, "封筒"));
		LAPILLI_CHECK_EQ(taken.at("from").get<std::string>(), kName);
		LAPILLI_CHECK_EQ(taken.at("body").get<std::string>(), std::string("封筒"));
		LAPILLI_CHECK_EQ(World::json(control->put(chain::RelayCall::Harness, "{}"), 503).at("error").get<std::string>(), std::string("harness_not_kept"));
	}
}

LAPILLI_TEST("考える仕事は、出す時に任せると選んだワーカーだけが運べる。入れ替えても変わらず、大きな本文も通る") {
	World world;
	const auto plain = world.connect(world.issued(), false);
	LAPILLI_CHECK_EQ(World::json(plain->put(chain::RelayCall::Think, "{}"), 403).at("error").get<std::string>(), std::string("thinking_not_allowed"));
	LAPILLI_CHECK(!world.gate->tokens().view().at(0).at("thinking").get<bool>());
	LAPILLI_CHECK(world.revoke());
	auto me = world.place(world.gate->tokens().issue(kName, {"site-a"}, 90, "user-1", {.thinking = true, .loop_site = {}}).value().token);
	for (const bool socket : {false, true}) {
		const auto control = world.connect(me, socket);
		if (socket) wait_until([&] { return control->route() == "wss"; });
		const auto taken = World::json(control->put(chain::RelayCall::Think, std::string(900 * 1024, 'x')));
		LAPILLI_CHECK_EQ(taken.at("from").get<std::string>(), kName);
		LAPILLI_CHECK_EQ(taken.at("bytes").get<int>(), 900 * 1024);
		LAPILLI_CHECK_EQ(control->put(chain::RelayCall::Think, std::string(1100 * 1024, 'x')).status, 400);
		LAPILLI_CHECK_EQ(control->put(chain::RelayCall::State, std::string(300 * 1024, 'x')).status, 400);	//ほかの本文の上限は広げない
		me = world.rotated();
	}
	LAPILLI_CHECK(world.gate->tokens().view().at(0).at("thinking").get<bool>());
}

LAPILLI_TEST("オートループは、出す時に任せたワーカーだけが、任せた拠点 1 つの物として運べる") {
	World world;
	const auto why = [](const worker::ControlAnswer& answer) { return World::json(answer, 403).at("error").get<std::string>(); };
	LAPILLI_CHECK_EQ(why(world.connect(world.issued(), false)->put(chain::RelayCall::Loop, "{}")), std::string("loop_not_allowed"));
	LAPILLI_CHECK(world.gate->tokens().view().at(0).at("loopSite").is_null());
	LAPILLI_CHECK(world.revoke());
	//任せていない拠点は選べない
	LAPILLI_CHECK_EQ(world.gate->tokens().issue(kName, {"site-a"}, 90, "user-1", {.thinking = false, .loop_site = "site-b"}).error(), std::string("invalid_loop_site"));
	auto me = world.place(world.gate->tokens().issue(kName, {"site-a"}, 90, "user-1", {.thinking = false, .loop_site = "site-a"}).value().token);
	for (const bool socket : {false, true}) {
		const auto control = world.connect(me, socket);
		if (socket) wait_until([&] { return control->route() == "wss"; });
		//拠点は、本文に何と書いてもトークンの物
		const auto taken = World::json(control->put(chain::RelayCall::Loop, R"({"site":"site-b"})"));
		LAPILLI_CHECK_EQ(taken.at("site").get<std::string>(), std::string("site-a"));
		LAPILLI_CHECK_EQ(taken.at("body").get<std::string>(), std::string(R"({"site":"site-b"})"));
		LAPILLI_CHECK_EQ(why(control->put(chain::RelayCall::Think, "{}")), std::string("thinking_not_allowed"));	//許しは別々
		me = world.rotated();
	}
	LAPILLI_CHECK_EQ(world.gate->tokens().view().at(0).at("loopSite").get<std::string>(), std::string("site-a"));
	LAPILLI_CHECK(world.runs.net.sites.revoke("site-a"));
	LAPILLI_CHECK_EQ(why(world.connect(me, false)->put(chain::RelayCall::Loop, "{}")), std::string("site_not_active"));
}

//組織ごとに、管制 (トークンの登録簿・台帳・写し) は別。ワーカーの名前は、別の組織と同じこともある
struct Organization {
	test::ReviewDesk desk{{kName}};
	test::TempDb mirror_data;
	std::unique_ptr<state_mirror::Mirror> mirror;
	World world;

	Organization() {
		mirror = std::make_unique<state_mirror::Mirror>(mirror_data.open(), [this] { return world.now.load(); });
		world.state = [this](const std::string& worker, const std::string& body) { return session_runs::CallAnswer{200, mirror->receive({worker, worker, 1}, body)}; };
		world.review = [this](const std::string& worker, const std::string& body) {
			auto out = desk.ledger->answer(worker, body);
			return session_runs::CallAnswer{out.status, std::move(out.body)};
		};
	}
	GatePlace trusted() { return world.place(world.gate->tokens().issue(kName, {"site-a"}, 90, "user-1", {.reviews = true, .loop_site = {}}).value().token); }
	static std::string envelope() {
		return Json{{"schemaVersion", 1}, {"environmentId", kName}, {"workerId", kName}, {"generation", 1}, {"source", "revisor"}, {"epoch", "epoch-0000000000000001"}, {"sequence", 1}, {"kind", "snapshot"},
			{"observedAt", "2026-12-30T00:00:00.000Z"}, {"items", Json::array()}, {"part", 1}, {"last", true}}.dump();
	}
	static std::string work() { return Json{{"contract", review_relay::kContract}, {"op", "work"}}.dump(); }
};

LAPILLI_TEST("審査の頼みは、出す時に任せると選んだワーカーだけが運べる") {
	Organization ours;
	const auto plain = ours.world.connect(ours.world.issued(), false);
	LAPILLI_CHECK_EQ(World::json(plain->put(chain::RelayCall::Review, Organization::work()), 403).at("error").get<std::string>(), std::string("reviews_not_allowed"));
	LAPILLI_CHECK(!ours.world.gate->tokens().reviews(kName) && !ours.world.gate->tokens().view().at(0).at("reviews").get<bool>());
	LAPILLI_CHECK(ours.world.revoke());
	auto me = ours.trusted();
	const auto id = ours.desk.placed(test::submit_order(kName));
	for (const bool socket : {false, true}) {
		const auto control = ours.world.connect(me, socket);
		if (socket) wait_until([&] { return control->route() == "wss"; });
		LAPILLI_CHECK_EQ(World::json(control->put(chain::RelayCall::Review, Organization::work())).at("orders")[0].at("id").get<std::string>(), id);
		LAPILLI_CHECK_EQ(control->put(chain::RelayCall::Think, "{}").status, 403);	//許しは別々
		me = ours.world.rotated();
	}
}

//実在の Cernere やトークンは使わない。2 つの管制は、同じ機械の中に開いた試験の物
LAPILLI_TEST("組織の分離: 別の組織のトークンは、同じ名前のワーカーでも、状態の報告も審査の頼みも断られる") {
	Organization ours;
	Organization theirs;
	const auto mine = ours.trusted();
	const auto other = theirs.trusted();
	const auto id = ours.desk.placed(test::submit_order(kName));
	LAPILLI_CHECK_EQ(mine.worker, other.worker);
	for (const bool socket : {false, true}) {
		//正しい組織は、どちらもできる
		const auto control = ours.world.connect(mine, socket);
		if (socket) wait_until([&] { return control->route() == "wss"; });
		LAPILLI_CHECK_EQ(World::json(control->put(chain::RelayCall::Review, Organization::work())).at("orders")[0].at("id").get<std::string>(), id);
		LAPILLI_CHECK(World::json(control->put(chain::RelayCall::State, Organization::envelope())).at("accepted").get<bool>());
	}
	const auto before = std::pair(ours.mirror->view(), ours.desk.ledger->list());
	//別の組織のワーカーが、つなぎ先だけを、こちらの管制にした
	auto crossed = other;
	crossed.control = mine.control;
	for (const bool socket : {false, true}) {
		const auto control = ours.world.connect(crossed, socket);
		for (const auto call : {chain::RelayCall::State, chain::RelayCall::Review}) {
			LAPILLI_CHECK(control->put(call, call == chain::RelayCall::State ? Organization::envelope() : Organization::work()).status >= 500);
		}
		LAPILLI_CHECK(control->route() != "wss" && !control->connected());
	}
	//断る理由はトークンで、見出しの名前では決まらない
	const auto ask = [&](const std::string& call, const std::string& body) { return Json{{"v", kGateVersion}, {"id", "a"}, {"call", call}, {"params", {{"body", body}}}}.dump(); };
	for (const auto& [call, body] : {std::pair{"state", Organization::envelope()}, std::pair{"review", Organization::work()}}) {
		LAPILLI_CHECK_EQ(ours.world.send(other.token, ask(call, body)).status, 401);
		LAPILLI_CHECK_EQ(ours.world.send(mine.token, ask(call, body)).body.at("status").get<int>(), 200);
	}
	LAPILLI_CHECK(before == std::pair(ours.mirror->view(), ours.desk.ledger->list()));
	//向こうの管制から、こちらの頼みは見えない
	const auto back = theirs.world.connect(other, false);
	LAPILLI_CHECK(World::json(back->put(chain::RelayCall::Review, Organization::work())).at("orders").empty());
	LAPILLI_CHECK_EQ(World::json(back->put(chain::RelayCall::Review, Json{{"contract", review_relay::kContract}, {"op", "begin"}, {"id", id}}.dump()), 404).at("error").get<std::string>(), std::string("order_not_found"));
	LAPILLI_CHECK_EQ(ours.desk.state(id), std::string("waiting"));
}

LAPILLI_TEST("欄を足す前に作られた表のトークンには、何も任せない") {
	World world;
	const auto me = world.issued();
	world.gate.reset();
	{
		auto db = world.gate_data.open();
		for (const char* column : {"thinking", "loop_site", "reviews"}) db.exec(std::string("ALTER TABLE worker_tokens DROP COLUMN ") + column);
	}
	world.open();
	const auto control = world.connect(me, false);
	LAPILLI_CHECK_EQ(world.reserved(*control).status, 200);
	LAPILLI_CHECK_EQ(control->put(chain::RelayCall::Think, "{}").status, 403);
	LAPILLI_CHECK_EQ(control->put(chain::RelayCall::Loop, "{}").status, 403);
	LAPILLI_CHECK_EQ(control->put(chain::RelayCall::Review, "{}").status, 403);
}

LAPILLI_TEST("ある人が出したトークンを、まとめて取り消せる。ほかの人が出した物は残る") {
	World world;
	auto& list = world.gate->tokens();
	world.runs.net.now = world.now;
	const auto me = world.issued();	//user-1 が出した
	const auto control = world.connect(me, true);
	wait_until([&] { return control->route() == "wss"; });
	const auto deps = token_routes(*world.gate);
	LAPILLI_CHECK(deps.revoke_issued_by("user-9", "user-2").empty());
	LAPILLI_CHECK(list.live(list.view().at(0).at("tokenId").get<std::string>()));
	LAPILLI_CHECK(deps.revoke_issued_by("user-1", "user-2") == std::vector<std::string>{kName});
	wait_until([&] { return control->route() != "wss"; });
	LAPILLI_CHECK(list.view().empty());
	//入れ替えた物は、入れ替えた人が出した物と数える
	(void)list.issue(kName, {"site-a"}, 90, "user-1");
	(void)list.rotate(kName, 90, "user-2");
	LAPILLI_CHECK(list.revoke_issued_by("user-1", "user-3") == std::vector<std::string>{kName});	//残っていた前の物だけ
	LAPILLI_CHECK_EQ(list.view().size(), std::size_t{1});
}

LAPILLI_TEST("管制自身の発行は既定で停止、ローカルの管理者だけ。別の発行者の鍵を回転・失効しない") {
	World world;
	auto deps = token_routes(*world.gate);
	http::RequestContext admin;
	admin.admin_actor = web_sso::AdminActor::Allowed;
	lapilli::http::ServerRequest req;
	req.method = "POST";
	req.path = "/v1/admin/worker-tokens/control/issue";
	req.body = Json{{"site", "site-a"}}.dump();
	req.remote_address = "127.0.0.1";
	req.headers.emplace_back("host", "127.0.0.1");
	req.headers.emplace_back("x-concordia-admin-token", "fixture");
	const auto send = [&] { return http::handle_worker_tokens(deps, req, admin).value().status; };
	LAPILLI_CHECK_EQ(send(), 403);
	deps.local_enrollment = true;
	req.remote_address = "192.0.2.1";
	LAPILLI_CHECK_EQ(send(), 403);
	req.remote_address = "::1";
	req.headers.emplace_back("X-Concordia-Admin-Token", "duplicate");
	LAPILLI_CHECK_EQ(send(), 403);
	req.headers.pop_back();
	LAPILLI_CHECK(world.gate->tokens().view().empty());
	const std::string other = "concordia_worker_ctl_foreign";
	auto issued = world.gate->tokens().issue(other, {"site-a"}, 1, "user-1");
	LAPILLI_CHECK(issued.has_value());
	req.body = Json{{"worker", other}}.dump();
	for (const auto* action : {"rotate", "revoke"}) {
		req.path = std::string("/v1/admin/worker-tokens/control/") + action;
		LAPILLI_CHECK_EQ(send(), 404);
	}
	LAPILLI_CHECK(world.gate->tokens().open(issued->token).has_value());
}

LAPILLI_TEST("トークンを出せるのは Cernere でログインした人だけ。端末からの頼みは、その人が許すまで何も変えず、値は頼んだ端末だけに 1 度渡す") {
	World world;
	const auto deps = token_routes(*world.gate);
	const std::string root = "/v1/admin/worker-tokens";
	const auto call = [&](const http::RequestContext& who, const std::string& method, const std::string& path, const Json& body = Json::object(), bool screen = true) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = path;
		request.remote_address = "127.0.0.1";
		request.headers.emplace_back("host", "cc.example.com");
		if (screen) {
			request.headers.emplace_back("origin", "https://cc.example.com");
			request.headers.emplace_back("sec-fetch-site", "same-origin");
		}
		if (method == "POST") request.body = body.dump();
		const auto response = http::handle_worker_tokens(deps, request, who).value();
		return std::pair(response.status, lapilli::json::parse(response.body));
	};
	http::RequestContext person;	//Cernere でログインした組織の管理者
	person.public_side = true;
	person.viewer.is_admin = true;
	person.web_identity = web_sso::EnterpriseSession{.user_id = "user-1", .project_key = "cc", .organization_id = "org", .organization_role = "owner", .expires_at = 1};
	http::RequestContext admin;	//管理トークンだけ
	admin.admin_actor = web_sso::AdminActor::Allowed;
	admin.viewer.is_admin = true;
	auto assistant = person;
	assistant.assistant.emplace();
	const Json ask{{"worker", kName}, {"sites", Json::array({"site-a"})}, {"days", 30}};
	LAPILLI_CHECK_EQ(call(admin, "POST", root, ask).first, 403);
	LAPILLI_CHECK_EQ(call({}, "POST", root, ask).first, 403);
	LAPILLI_CHECK_EQ(call(assistant, "POST", root, ask).first, 403);
	LAPILLI_CHECK_EQ(call(person, "POST", root, ask, false).first, 403);
	for (const auto& bad : {Json{{"worker", kName}}, Json{{"worker", kName}, {"sites", "site-a"}, {"days", 1}}, test::merged(ask, Json{{"by", "x"}}), test::merged(ask, Json{{"thinking", "yes"}}), test::merged(ask, Json{{"reviews", "yes"}}), test::merged(ask, Json{{"loopSite", true}}), test::merged(ask, Json{{"loopSite", "site-b"}}), test::merged(ask, Json{{"days", "1"}}), test::merged(ask, Json{{"sites", Json::array({"site-a", "site-a"})}})}) LAPILLI_CHECK_EQ(call(person, "POST", root, bad).first, 400);
	LAPILLI_CHECK(world.gate->tokens().view().empty());

	//端末。画面の人は、合言葉が出た後に決める
	const auto terminal = [&](const std::vector<std::string>& args, const std::string& decision) {
		std::ostringstream out;
		std::ostringstream err;
		int asked = 0;
		interfaces::CliDeps cli;
		cli.config.base_url = "http://cc.test";
		cli.config.sleep = [&](std::int64_t) {
			if (++asked != 2 || decision.empty()) return void(world.now += kTokenRequestMs / 4);
			const auto text = err.str();
			const auto at = text.find("\n\n  ") + 4;
			const auto place = root + "/requests/" + text.substr(at, 9);
			LAPILLI_CHECK_EQ(call(admin, "POST", place + "/approve").first, 403);
			LAPILLI_CHECK_EQ(call(admin, "GET", place).first, 403);
			LAPILLI_CHECK_EQ(call(person, "GET", place).second.at("worker").get<std::string>(), kName);
			const auto decided = call(person, "POST", place + "/" + decision);
			LAPILLI_CHECK(decided.first == 200 && !decided.second.contains("token"));
			LAPILLI_CHECK_EQ(call(person, "POST", place + "/" + decision).first, 404);
		};
		cli.admin_token = "admin";
		cli.fetch = [&](const lapilli::http::ClientRequest& request) {
			const auto [status, body] = call(admin, request.method, request.url.substr(cli.config.base_url.size()), lapilli::json::parse(request.body), false);
			lapilli::http::ClientResponse response;
			response.status = status;
			response.body = body.dump();
			return response;
		};
		cli.out = &out;
		cli.err = &err;
		const int code = interfaces::run_worker_token(args, cli);
		return std::pair(code, out.str());
	};
	const std::vector<std::string> issue{"issue", "--worker", kName, "--sites", "site-a", "--days", "30", "--thinking", "yes", "--reviews", "yes", "--loop-site", "site-a"};
	LAPILLI_CHECK(terminal(issue, "") == std::pair(1, std::string()));	//だれも許さなければ、時間切れ
	LAPILLI_CHECK(terminal(issue, "decline") == std::pair(1, std::string()));
	LAPILLI_CHECK(world.gate->tokens().view().empty());
	const auto [code, said] = terminal(issue, "approve");
	LAPILLI_CHECK(code == 0 && said.back() == '\n' && world.gate->tokens().open(said.substr(0, said.size() - 1)).has_value());
	LAPILLI_CHECK_EQ(call(admin, "GET", root).second.at("workers").at(0).at("issuedBy").get<std::string>(), std::string("user-1"));
	LAPILLI_CHECK(world.gate->tokens().thinks(kName) && world.gate->tokens().reviews(kName) && world.gate->tokens().loop_site(kName) == "site-a");
	LAPILLI_CHECK_EQ(terminal({"rotate", "--worker", kName}, "approve").first, 0);
	LAPILLI_CHECK(terminal({"revoke", "--worker", kName}, "approve") == std::pair(0, std::string()));
	LAPILLI_CHECK_EQ(terminal({"revoke", "--worker", kName}, "approve").first, 1);	//もう無い
	LAPILLI_CHECK_EQ(call(person, "POST", root, ask).first, 200);
	const auto all = root + "/revoke-issued-by";
	LAPILLI_CHECK_EQ(call(admin, "POST", all, Json{{"issuedBy", "user-1"}}).first, 403);
	LAPILLI_CHECK_EQ(call(person, "POST", all, Json::object()).first, 400);
	LAPILLI_CHECK_EQ(call(person, "POST", all, Json{{"issuedBy", "user-1"}}).second.at("workers").at(0).get<std::string>(), kName);
	LAPILLI_CHECK(world.gate->tokens().view().empty());
	for (const auto& bad : std::vector<std::vector<std::string>>{{}, {"issue"}, {"issue", "--worker", kName}, {"revoke", "--worker", kName, "--days", "1"}, {"issue", "--worker", kName, "--sites", "site-a", "--thinking", "no"}, {"rotate", "--worker", kName, "--days", "x"}, {"take", "--worker", kName}}) LAPILLI_CHECK_EQ(terminal(bad, "").first, 2);
}
