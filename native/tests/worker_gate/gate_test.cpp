// Domain: worker-gate
// 公開の 443 でつなぐ道。管制の口と子の道は本物で、127.0.0.1 の平文の HTTP と WebSocket でつなぐ (TLS は入り口が終わらせる前提。TLS を通す試験は tests/e2e/session_run_loop.mjs)。
// 台帳も本物。Cernere の一覧は、手で書き替える偽物 (本物の一覧の読み方は tests/chain/run_relay_test.cpp と通しの試験で見る)。
#include "session_runs_support.hpp"
#include "worker/config.hpp"
#include "worker/gate_control.hpp"
#include "worker_gate/runtime.hpp"

#include <portus/tls_mutual.hpp>

#include <lapilli/http/client.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>

using namespace concordia;
using namespace concordia::worker_gate;
using lapilli::Json;
using session_runs::AttemptCall;
using session_runs::LauncherCall;
using worker::GateControl;
using worker::Identity;

namespace {

const std::string kName = "concordia_worker_vm";

std::uint16_t free_port() {
	lapilli::http::Server probe({}, [](lapilli::http::ServerRequest&&, const lapilli::http::Responder&) {});
	return probe.listen();
}
std::optional<std::string> post(const std::string& url, const std::string& body) {
	lapilli::http::ClientRequest request;
	request.method = "POST";
	request.url = url;
	request.body = body;
	const auto response = lapilli::http::try_fetch(request);
	return response ? std::optional(response->body) : std::nullopt;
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
	std::atomic<bool> authority = true;	//つながっているか
	std::atomic<bool> listed = true;
	std::mutex cernere_mutex;
	std::set<std::string> scopes{chain::kRunRelayScope};
	std::set<std::pair<std::string, std::string>> keys;	//認めた (名前, 鍵の指紋)
	std::function<void()> changed;
	PrivateKey key = PrivateKey::generate();
	std::uint16_t port = free_port();
	std::string base = "http://127.0.0.1:" + std::to_string(port);
	std::vector<std::string> logs;
	std::mutex logs_mutex;
	std::unique_ptr<Runtime> gate;

	World() {
		runs.ready();
		open();
	}
	void open() {
		gate = std::make_unique<Runtime>(gate_data.open(), GateConfig{.url = *parse_gate_url(base), .port = port, .key = key},
			Runtime::Parts{.ledger = runs.ledger.get(), .sites = &runs.net.sites,
				.state = [](const std::string& worker, const std::string& body) { return session_runs::CallAnswer{200, Json{{"from", worker}, {"body", body}}}; },
				.harness = {},
				.authority = {.listed = [this] { return listed.load(); },
					.admits =
						[this](const std::string& worker, const std::string& fingerprint) {
							const std::lock_guard lock(cernere_mutex);
							return keys.contains({worker, fingerprint});
						},
					.allows =
						[this](const std::string&, const std::string& scope) {
							const std::lock_guard lock(cernere_mutex);
							return scopes.contains(scope);
						},
					.open = [this] { return authority.load(); }, .on_change = [this](std::function<void()> next) { changed = std::move(next); }},
				.others = {{"concordia_worker_office", {"site-b"}}},
				.now_ms = [this] { return now.load(); },
				.log = [this](const std::string& line) {
					const std::lock_guard lock(logs_mutex);
					logs.push_back(line);
				}});
		(void)gate->start();
	}
	//Cernere での登録と失効
	void admit(const Identity& identity, bool yes = true) {
		{
			const std::lock_guard lock(cernere_mutex);
			const std::pair entry(identity.node, key_fingerprint(identity.key.public_key()));
			if (yes) keys.insert(entry);
			else keys.erase(entry);
		}
		if (changed) changed();
	}
	std::string invitation(const std::string& name = kName) {
		LAPILLI_CHECK(gate->assignments().assign(name, {"site-a"}, "owner") == Assignments::Assign::Made);
		return gate->workers().at(0).at("invitation").get<std::string>();
	}
	Identity enrolled() {
		(void)invitation();
		Identity out{.control = *parse_gate_url(base), .node = kName, .key = PrivateKey::generate(), .control_key = key.public_key()};
		admit(out);
		return out;
	}
	std::unique_ptr<GateControl> connect(const Identity& identity, bool use_socket) {
		return std::make_unique<GateControl>(identity, GateControl::Options{.now_ms = [this] { return now.load(); }, .log = {}, .use_socket = use_socket});
	}
	worker::ControlAnswer reserved(GateControl& control) { return control.launcher(LauncherCall::Reserved, "site-a", runs.net.tokens.at("site-a"), ""); }
	static Json json(const worker::ControlAnswer& answer, int status = 200) {
		LAPILLI_CHECK_EQ(answer.status, status);
		return lapilli::json::parse(answer.body);
	}

	//包みを手で作って送る。答えの中身 (署名を確かめた物) を返す。署名が無ければ null
	struct Told {
		int status = 0;
		Json body;
	};
	Told send(const std::string& frame, const std::string& path = kCallPath, const lapilli::http::Headers& headers = {}) const {
		lapilli::http::ClientRequest request;
		request.method = "POST";
		request.url = base + path;
		request.headers = headers;
		request.body = frame;
		const auto response = lapilli::http::fetch(request);
		const auto got = parse_frame(response.body);
		if (!got || got->public_key != key.public_key() || !opens(*got, Direction::Answer)) return {response.status, nullptr};
		return {response.status, lapilli::json::parse(got->payload)};
	}
	std::string epoch(const Identity& identity) const {
		return send(seal(identity.key, Direction::Ask, identity.node, Json{{"v", 1}, {"id", "first"}, {"at", now.load()}, {"epoch", ""}, {"call", "hello"}}.dump())).body.at("epoch").get<std::string>();
	}
	Json hello(const Identity& identity, const std::string& id, const Json& more = Json::object()) const {
		return test::merged(Json{{"v", 1}, {"id", id}, {"at", now.load()}, {"epoch", epoch(identity)}, {"call", "hello"}}, more);
	}
};

} // namespace

LAPILLI_TEST("包みの署名は、向き・送り手・鍵・中身のどれが変わっても通らない") {
	const auto key = PrivateKey::generate();
	const auto text = seal(key, Direction::Ask, "concordia_worker_a", R"({"a":"x.y"})");
	const auto frame = *parse_frame(text);
	LAPILLI_CHECK(opens(frame, Direction::Ask) && frame.public_key == key.public_key());
	LAPILLI_CHECK_EQ(frame.payload, std::string(R"({"a":"x.y"})"));
	LAPILLI_CHECK(!opens(frame, Direction::Answer));
	auto other = frame;
	other.sender = "concordia_worker_b";
	LAPILLI_CHECK(!opens(other, Direction::Ask));
	other = frame;
	other.public_key = PrivateKey::generate().public_key();
	LAPILLI_CHECK(!opens(other, Direction::Ask));
	other = frame;
	other.payload += " ";
	LAPILLI_CHECK(!opens(other, Direction::Ask));
	for (const char* bad : {"", ".", "a", "a.b", "a.b.c", "a.b.c.d", "A.b.c.d", "<html>502</html>"}) LAPILLI_CHECK(!parse_frame(bad));
	LAPILLI_CHECK(!parse_frame(std::string(kMaxFrame + 1, 'a')));
	LAPILLI_CHECK(!verify(key.public_key(), "x", "short") && !verify("short", "x", std::string(64, 'a')));
	LAPILLI_CHECK_EQ(PrivateKey::from_seed(key.seed())->public_key(), key.public_key());
	//Cernere が登録で出す指紋と同じ
	LAPILLI_CHECK_EQ(key_fingerprint(key.public_key()), portus::tls_public_key_sha256(public_key_pem(key.public_key())).value());
	for (const char* url : {"https://cc.example.com", "https://cc.example.com:8443/", "http://127.0.0.1:1"}) LAPILLI_CHECK(parse_gate_url(url).has_value());
	for (const char* url : {"http://cc.example.com", "https://cc.example.com/x", "https://cc.example.com/?a=1", "https://u@cc.example.com", "wss://cc.example.com", ""}) LAPILLI_CHECK(!parse_gate_url(url));
}

LAPILLI_TEST("初めの設定: 案内から鍵を作り、直す時は鍵を残し、Cernere に登録するまで何もできない") {
	World world;
	test::TempDb folder;
	const auto path = (test::rooted(folder.dir) / "identity.json").string();
	const auto line = world.invitation();
	for (const char* bad : {"", "ccw1.", "ccw1.e30", "hello"}) LAPILLI_CHECK(!worker::set_up(path, bad, false));
	const auto made = worker::set_up(path, line, false);
	LAPILLI_CHECK(made.has_value());
	LAPILLI_CHECK_EQ(made->node, kName);
	LAPILLI_CHECK_EQ(made->control_key, world.key.public_key());
	//案内にも一覧にも、秘密は無い
	for (const auto& secret : {made->key.seed(), world.key.seed()}) LAPILLI_CHECK(world.gate->workers().dump().find(lapilli::crypto::base64url_encode(secret)) == std::string::npos);
	const auto control = world.connect(*made, false);
	LAPILLI_CHECK(control->probe().find("Cernere") != std::string::npos);
	LAPILLI_CHECK_EQ(world.reserved(*control).status, 504);	//署名の無い断り
	LAPILLI_CHECK(world.gate->workers().at(0).at("keySha256").is_null());
	world.admit(*made);
	LAPILLI_CHECK_EQ(control->probe(), std::string());
	LAPILLI_CHECK_EQ(world.gate->workers().at(0).at("keySha256").get<std::string>(), key_fingerprint(made->key.public_key()));
	//もう一度貼っても、鍵は変わらない。作り直しと別の名前は、そう言った時だけ
	LAPILLI_CHECK_EQ(worker::set_up(path, line, false)->key.public_key(), made->key.public_key());
	const auto other = encode_invitation({.url = world.base, .worker = "concordia_worker_other", .control_key = world.key.public_key()});
	LAPILLI_CHECK(!worker::set_up(path, other, false));
	LAPILLI_CHECK(!worker::set_up(path, encode_invitation({.url = world.base, .worker = "concordia", .control_key = world.key.public_key()}), true));
	const auto renewed = worker::set_up(path, line, true);
	LAPILLI_CHECK(renewed && renewed->key.public_key() != made->key.public_key());
	{ std::ofstream(path) << "{"; }
	LAPILLI_CHECK(!worker::set_up(path, line, false));	//壊れた物を、黙って作り直さない
	LAPILLI_CHECK(worker::set_up(path, line, true).has_value());
}

LAPILLI_TEST("任せる名前と拠点は決まっていて、1 つの拠点を 2 つのワーカーに任せない") {
	World world;
	auto& list = world.gate->assignments();
	using Assign = Assignments::Assign;
	//Cernere の登録の名前 (storage_slug) に使えない形は、初めから断る
	for (const char* name : {"concordia", "concordia_worker_", "concordia-worker-a", "concordia_worker_a-b", "concordia_worker_A"}) LAPILLI_CHECK(list.assign(name, {"site-a"}, "o") == Assign::InvalidName);
	LAPILLI_CHECK(list.assign("concordia_worker_" + std::string(34, 'a'), {"site-a"}, "o") == Assign::InvalidName);
	LAPILLI_CHECK(list.assign("concordia_worker_office", {"site-a"}, "o") == Assign::NameTaken);
	LAPILLI_CHECK(list.assign(kName, {}, "o") == Assign::InvalidSites);
	LAPILLI_CHECK(list.assign(kName, {"site-none"}, "o") == Assign::InvalidSites);
	LAPILLI_CHECK(list.assign(kName, {"site-b"}, "o") == Assign::SiteTaken);
	LAPILLI_CHECK(list.assign(kName, {"site-a"}, "o") == Assign::Made && list.assign(kName, {"site-a"}, "o") == Assign::Made);
	LAPILLI_CHECK(list.assign("concordia_worker_third", {"site-a"}, "o") == Assign::SiteTaken);
	LAPILLI_CHECK(list.serves(kName, "site-a") && !list.serves(kName, "site-b"));
	LAPILLI_CHECK(list.unassign(kName) && !list.unassign(kName) && !list.serves(kName, "site-a"));
	LAPILLI_CHECK(list.assign("concordia_worker_third", {"site-a"}, "o") == Assign::Made);
	world.gate.reset();
	world.open();
	LAPILLI_CHECK(world.gate->assignments().serves("concordia_worker_third", "site-a"));	//起動し直しても残る
}

LAPILLI_TEST("WSS でも、要求 1 つずつの道でも、予約から結果まで同じに進む") {
	World world;
	const auto identity = world.enrolled();
	for (const bool socket : {true, false}) {
		const auto control = world.connect(identity, socket);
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
	const auto view = world.gate->workers();
	LAPILLI_CHECK(view.at(0).at("lastSeenAt").is_string());
	LAPILLI_CHECK(view.dump().find(lapilli::crypto::base64url_encode(identity.key.public_key())) == std::string::npos);
	for (const auto& line : world.logs) LAPILLI_CHECK(line.find(world.runs.credentials.at("claude-a")) == std::string::npos);
}

LAPILLI_TEST("ブラウザ・別の Host・別の道・署名の合わない要求は、理由を分けずに断る") {
	World world;
	const auto identity = world.enrolled();
	const auto good = [&](const std::string& id) { return seal(identity.key, Direction::Ask, identity.node, world.hello(identity, id).dump()); };
	LAPILLI_CHECK_EQ(world.send(good("ok")).body.at("status").get<int>(), 200);
	LAPILLI_CHECK_EQ(world.send(good("a"), kCallPath, {{"origin", world.base}}).status, 403);
	LAPILLI_CHECK_EQ(world.send(good("b"), kCallPath, {{"host", "localhost:" + std::to_string(world.port)}}).status, 403);
	for (const char* path : {"/", "/v1/health", "/v1/admin/session-runs", "/worker", "/worker/call/", "/worker/call?x=1"}) LAPILLI_CHECK_EQ(world.send(good("c"), path).status, 404);
	const auto refused = [&](const std::string& frame) {
		const auto told = world.send(frame);
		return told.status == 401 && told.body.is_null();
	};
	LAPILLI_CHECK(refused("x"));
	LAPILLI_CHECK(refused(seal(PrivateKey::generate(), Direction::Ask, identity.node, world.hello(identity, "d").dump())));
	LAPILLI_CHECK(refused(seal(identity.key, Direction::Ask, "concordia_worker_unknown", world.hello(identity, "e").dump())));
	LAPILLI_CHECK(refused(seal(identity.key, Direction::Answer, identity.node, world.hello(identity, "f").dump())));
	//大きすぎる物は、読み終える前に断って切る (送る側には、断りか、切れたことだけが見える)
	const auto big = post(world.base + kCallPath, std::string(2 * kMaxFrame, 'a'));
	LAPILLI_CHECK(!big || !parse_frame(*big));
}

LAPILLI_TEST("使い回し・違う時計・前の起動の印・形の違う要求は、何もせずに理由を返す") {
	World world;
	const auto identity = world.enrolled();
	const auto told = [&](const Json& body) { return world.send(seal(identity.key, Direction::Ask, identity.node, body.dump())).body; };
	const auto why = [&](const Json& body) { return told(body).value("refused", std::string()); };
	const auto once = world.hello(identity, "once");
	LAPILLI_CHECK_EQ(why(once), std::string());
	LAPILLI_CHECK_EQ(why(once), std::string("replayed"));
	LAPILLI_CHECK_EQ(why(world.hello(identity, "old", Json{{"at", world.now - 61'000}})), std::string("clock"));
	LAPILLI_CHECK_EQ(why(world.hello(identity, "new", Json{{"at", world.now + 61'000}})), std::string("clock"));
	LAPILLI_CHECK_EQ(why(world.hello(identity, "x", Json{{"call", "connect"}})), std::string("bad_request"));
	LAPILLI_CHECK_EQ(why(Json::array()), std::string("bad_request"));
	LAPILLI_CHECK_EQ(told(world.hello(identity, "y", Json{{"call", "other"}})).at("status").get<int>(), 400);
	LAPILLI_CHECK_EQ(told(world.hello(identity, "z", Json{{"call", "launcher"}, {"params", Json{{"call", "launch"}}}})).at("status").get<int>(), 400);
	//管制が起動し直すと、前の印の要求は使えない
	const auto before = world.hello(identity, "before");
	world.gate.reset();
	world.open();
	LAPILLI_CHECK_EQ(why(before), std::string("stale_epoch"));
	//子は、新しい印を受け取って続ける。時計が違っていても、管制の時計に合わせる
	GateControl control(identity, {.now_ms = [&] { return world.now.load() + 3'600'000; }, .log = {}, .use_socket = false});
	LAPILLI_CHECK_EQ(world.reserved(control).status, 200);
}

LAPILLI_TEST("Cernere で失効させると、その鍵と接続がその場で使えなくなる。入れ替えの間は 2 つの鍵が使える") {
	World world;
	const auto old = world.enrolled();
	const auto fresh = world.enrolled();
	const auto before = world.connect(old, false);
	const auto control = world.connect(fresh, true);
	LAPILLI_CHECK_EQ(world.reserved(*before).status, 200);
	wait_until([&] { return control->route() == "wss"; });
	world.admit(old, false);
	LAPILLI_CHECK_EQ(before->launcher(LauncherCall::Launch, "site-a", world.runs.net.tokens.at("site-a"), "{}").status, 504);
	LAPILLI_CHECK_EQ(world.reserved(*control).status, 200);
	LAPILLI_CHECK_EQ(control->route(), std::string("wss"));
	world.admit(fresh, false);
	wait_until([&] { return control->route() != "wss"; });
	LAPILLI_CHECK_EQ(control->launcher(LauncherCall::Launch, "site-a", world.runs.net.tokens.at("site-a"), "{}").status, 504);
	LAPILLI_CHECK(!world.gate->workers().at(0).at("connected").get<bool>());
	//別の名前の、登録された鍵でも、この名前では通らない
	auto stranger = old;
	stranger.node = "concordia_worker_other";
	world.admit(stranger);
	LAPILLI_CHECK_EQ(world.send(seal(old.key, Direction::Ask, kName, world.hello(stranger, "x").dump())).status, 401);
}

LAPILLI_TEST("管制が一覧をまだ受け取っていない間は、だれも認めず、待つように答える") {
	World world;
	const auto identity = world.enrolled();
	world.listed = false;
	const auto told = world.send(seal(identity.key, Direction::Ask, identity.node, "{}"));
	LAPILLI_CHECK(told.status == 503 && told.body.is_null());
	const auto control = world.connect(identity, false);
	LAPILLI_CHECK_EQ(control->recover("{}").status, 504);
	LAPILLI_CHECK_EQ(control->recover("{}").status, 503);	//Retry-After の間は送らない
	world.listed = true;
	world.now += 5'001;
	LAPILLI_CHECK_EQ(control->recover("{}").status, 400);
}

LAPILLI_TEST("Cernere が切れている間は新しい起動を許さず、台帳を動かさない。結果は受ける") {
	World world;
	const auto control = world.connect(world.enrolled(), false);
	const auto launch = [&](const Json& row) { return control->launcher(LauncherCall::Launch, "site-a", world.runs.net.tokens.at("site-a"), test::FakeLauncher::ask_of(row).dump()); };
	const auto run = world.runs.submit(world.runs.order("one")).body.at("run").at("requestId").get<std::string>();
	const auto row = world.runs.reserved().at(0);
	world.authority = false;
	LAPILLI_CHECK_EQ(World::json(launch(row), 503).at("error").get<std::string>(), std::string("waiting_for_authority"));
	LAPILLI_CHECK_EQ(world.runs.state(run), std::string("reserved"));
	world.authority = true;
	LAPILLI_CHECK(World::json(launch(row)).at("granted").get<bool>());
	world.authority = false;
	test::FakeRunner runner{world.runs, row.at("attemptId").get<std::string>()};
	const auto claim = [&] { return control->attempt(AttemptCall::Claim, world.runs.credentials.at("claude-a"), runner.claim_body().dump()); };
	LAPILLI_CHECK_EQ(claim().status, 503);
	world.authority = true;
	const auto key = World::json(claim()).at("key").get<std::string>();
	world.authority = false;
	LAPILLI_CHECK_EQ(World::json(control->attempt(AttemptCall::Finish, key, runner.finish_body().dump())).at("status").get<std::string>(), std::string("accepted"));
	//任せていない拠点と、その起動先
	LAPILLI_CHECK_EQ(control->launcher(LauncherCall::Reserved, "site-b", world.runs.net.tokens.at("site-b"), "").status, 403);
	LAPILLI_CHECK_EQ(control->attempt(AttemptCall::Claim, world.runs.credentials.at("claude-b"), runner.claim_body().dump()).status, 403);
}

LAPILLI_TEST("続けて送りすぎると、待つ時間を付けて断り、子はその間は送らない") {
	World world;
	const auto identity = world.enrolled();
	const auto control = world.connect(identity, false);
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
	const auto control = world.connect(world.enrolled(), false);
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
	const Identity identity{.control = *parse_gate_url("http://127.0.0.1:" + std::to_string(port)), .node = kName, .key = PrivateKey::generate(), .control_key = PrivateKey::generate().public_key()};
	GateControl control(identity, {.now_ms = [&] { return now.load(); }, .log = {}, .use_socket = false});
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
	GateControl control(world.enrolled(), {.now_ms = [&] { return world.now.load(); }, .log = {}, .use_socket = true});
	wait_until([&] { return control.route() == "wss"; });
	world.gate.reset();
	wait_until([&] { return control.route() == "https"; });
	world.open();
	wait_until([&] { return control.recover("{}").status == 400; });	//どちらの道でも、台帳の答えが返る
	wait_until([&] { return control.route() == "wss"; });
	(void)world.runs.submit(world.runs.order("one"));
	LAPILLI_CHECK_EQ(World::json(world.reserved(control)).at("reserved").size(), std::size_t{1});
	//同じ機械の 2 本目は、前の 1 本と替わる
	LAPILLI_CHECK(world.gate->workers().at(0).at("connected").get<bool>());
}

LAPILLI_TEST("身元のファイルは、この利用者だけが読め、壊れていれば使わない") {
	World world;
	test::TempDb folder;
	const auto path = (test::rooted(folder.dir) / "identity.json").string();
	LAPILLI_CHECK(!worker::read_identity_file(path));
	const auto identity = world.enrolled();
	worker::write_identity_file(path, identity);
	worker::write_identity_file(path, identity);	//置き換えられる
	const auto back = worker::read_identity_file(path);
	LAPILLI_CHECK(back.has_value());
	LAPILLI_CHECK_EQ(back->key.public_key(), identity.key.public_key());
	LAPILLI_CHECK_EQ(back->control.base, world.base);
#ifndef _WIN32
	LAPILLI_CHECK((std::filesystem::status(path).permissions() & std::filesystem::perms::all) == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
#endif
	const auto none = [](std::string_view) -> std::optional<std::string> { return std::string(43, 's'); };
#ifdef _WIN32
	const std::string endpoint = R"(\\.\pipe\worker)";
#else
	const std::string endpoint = "/run/worker.sock";
#endif
	std::map<std::string, std::string, std::less<>> env{{"CONCORDIA_WORKER_IDENTITY_PATH", path}, {"CONCORDIA_WORKER_ENDPOINT", endpoint}, {"CONCORDIA_WORKER_STATE_PATH", path + ".db"}};
	const auto config = worker::read_config(config::MapEnv(env), none);
	LAPILLI_CHECK(config && config->name == kName);
	env["CONCORDIA_WORKER_NAME"] = "concordia_worker_other";
	LAPILLI_CHECK(!worker::read_config(config::MapEnv(env), none));
	env.erase("CONCORDIA_WORKER_NAME");
	env["CONCORDIA_WORKER_CONTROL_URL"] = "wss://100.70.1.2:1";	//道は 1 つだけ
	LAPILLI_CHECK(!worker::read_config(config::MapEnv(env), none));
}

LAPILLI_TEST("管制の設定は、3 つそろった時だけ開き、鍵の形まで確かめる") {
	const auto read = [](const char* url, const char* port, std::optional<std::string> key) {
		std::map<std::string, std::string, std::less<>> env;
		if (url != nullptr) env["CONCORDIA_WORKER_GATE_URL"] = url;
		if (port != nullptr) env["CONCORDIA_WORKER_GATE_PORT"] = port;
		return read_gate_config(config::MapEnv(env), [&](std::string_view) { return key; });
	};
	LAPILLI_CHECK(!*read(nullptr, nullptr, std::nullopt));
	LAPILLI_CHECK(read("https://cc.example.com", nullptr, std::nullopt).error().starts_with("CONCORDIA_WORKER_GATE_PORT"));
	LAPILLI_CHECK(read("http://cc.example.com", "11114", "x").error().starts_with("CONCORDIA_WORKER_GATE_URL"));
	const auto refused = read("https://cc.example.com", "11114", "not-a-key").error();
	LAPILLI_CHECK(refused.starts_with("CONCORDIA_WORKER_GATE_KEY") && refused.find("not-a-key") == std::string::npos);
}

LAPILLI_TEST("状態と判定の記録は、それぞれの権限を持つワーカーだけが渡せ、起動の権限では渡せない") {
	World world;
	const auto me = world.enrolled();
	for (const bool socket : {false, true}) {
		const auto control = world.connect(me, socket);
		if (socket) wait_until([&] { return control->route() == "wss"; });
		{
			const std::lock_guard lock(world.cernere_mutex);
			world.scopes = {chain::kRunRelayScope};
		}
		LAPILLI_CHECK_EQ(world.json(control->put(chain::RelayCall::State, "x"), 403).at("error").get<std::string>(), std::string("scope_missing"));
		LAPILLI_CHECK_EQ(world.reserved(*control).status, 200);
		{
			const std::lock_guard lock(world.cernere_mutex);
			world.scopes = {chain::kStatePutScope, chain::kHarnessPutScope};
		}
		const auto taken = world.json(control->put(chain::RelayCall::State, "封筒"));
		LAPILLI_CHECK_EQ(taken.at("from").get<std::string>(), kName);	//送り手の名前は、接続の鍵で決まる
		LAPILLI_CHECK_EQ(taken.at("body").get<std::string>(), std::string("封筒"));
		LAPILLI_CHECK_EQ(world.json(control->put(chain::RelayCall::Harness, "{}"), 503).at("error").get<std::string>(), std::string("harness_not_kept"));
		LAPILLI_CHECK_EQ(control->attempt(AttemptCall::Finish, "k", "{}").status, 403);
	}
}
