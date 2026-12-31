// Domain: service-chain
// ワーカー用 Cc の取り次ぎ。管制とワーカーは本物の接続 (127.0.0.1 の wss) でつなぎ、台帳も本物。Cernere・起動役・ランナーは偽物。
#include "chain/runtime.hpp"
#include "chain/worker_listen.hpp"
#include "fake_cernere.hpp"
#include "harness_ledger/ledger.hpp"
#include "session_runs_support.hpp"
#include "state_mirror_support.hpp"
#include "worker/config.hpp"
#include "worker/relay_control.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

using namespace concordia;
using namespace concordia::chain;
using lapilli::Json;
using session_runs::AttemptCall;
using session_runs::LauncherCall;

namespace {

const std::string kHash(64, 'a');
const std::string kSecret(43, 's');
#ifdef _WIN32
const std::string kEndpoint = R"(\\.\pipe\worker)";
const std::string kState = "C:/data/worker.db";
#else
const std::string kEndpoint = "/run/worker.sock";
const std::string kState = "/data/worker.db";
#endif

//管制 1 つと、ワーカー 1 つ
struct World {
	test::RunWorld runs;
	test::FakeCernere cernere;
	std::string control_key = test::new_key();
	std::string worker_key = test::new_key();
	std::string service = "concordia_worker_a";
	std::unique_ptr<Runtime> control;
	std::shared_ptr<ServiceLink> link;
	std::unique_ptr<worker::RelayControl> client;

	World() {
		runs.ready();
		cernere.enroll(kSelfService, control_key);
		cernere.enroll(service, worker_key);
		cernere.allow(service, kSelfService);
		cernere.grant(service, {kRunRelayScope});
		cernere.open();
		open_control();
		link = std::shared_ptr<ServiceLink>(std::move(*ServiceLink::start(config(service, worker_key), {})));
		connect();
	}
	~World() {
		if (link) link->stop();
		if (control) control->stop();
	}
	LinkConfig config(const std::string& own_service, const std::string& key) const {
		LinkConfig out;
		out.own_service = own_service;
		out.private_key_pem = key;
		out.client_id = "id";
		out.client_secret = "secret";
		out.tenant = "test-tenant";
		out.cernere_keys = {test::fingerprint(cernere.own_key)};
		out.cernere.local_name = cernere.local_name;
		return out;
	}
	void open_control(std::uint16_t port = 0, bool attach = true) {
		auto options = config(kSelfService, control_key);
		options.remote = RemotePlace{.address = "127.0.0.1", .port = port};
		options.workers = {{service, {"site-a"}}, {"concordia_worker_b", {"site-b"}}};
		control = std::move(*Runtime::start(options, lapilli::sqlite::Database::open(":memory:", {.create = true}), {}, {}));
		if (attach) control->run_relay()->attach({.ledger = runs.ledger.get(), .sites = &runs.net.sites, .state = [](const std::string& from, const std::string& body) { return session_runs::CallAnswer{200, Json{{"from", from}, {"body", body}}}; }});
	}
	void connect() {
		client = std::make_unique<worker::RelayControl>(link, PeerPlace{.url = "wss://127.0.0.1:" + std::to_string(control->worker_port()), .local_name = {}, .remote_only = true});
	}
	Json launcher(LauncherCall call, const std::string& body = "", int status = 200, const std::string& site = "site-a", const std::string& token = "") {
		const auto answer = client->launcher(call, site, token.empty() ? runs.net.tokens.at(site) : token, body);
		LAPILLI_CHECK_EQ(answer.status, status);
		return lapilli::json::parse(answer.body);
	}
	Json attempt(AttemptCall call, const std::string& proof, const Json& body, int status = 200) {
		const auto answer = client->attempt(call, proof, body.dump());
		LAPILLI_CHECK_EQ(answer.status, status);
		return lapilli::json::parse(answer.body);
	}
	//Cernere とのセッションと一覧が届くまで待つ
	void settle() {
		for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20); std::chrono::steady_clock::now() < until;) {
			if (client->launcher(LauncherCall::Reserved, "site-a", runs.net.tokens.at("site-a"), "").status == 200) return;
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		throw lapilli::test::Failure("the worker never reached the control");
	}
};

} // namespace

LAPILLI_TEST("ワーカーを通して、予約から結果まで進み、台帳に残る") {
	World world;
	world.settle();
	const auto run = world.runs.submit(world.runs.order("one")).body.at("run");
	const auto rows = world.launcher(LauncherCall::Reserved).at("reserved");
	LAPILLI_CHECK_EQ(rows.size(), std::size_t{1});
	const auto ask = test::FakeLauncher::ask_of(rows[0]);
	LAPILLI_CHECK(world.launcher(LauncherCall::Launch, ask.dump()).at("granted").get<bool>());
	LAPILLI_CHECK_EQ(world.launcher(LauncherCall::Launch, ask.dump()).at("reason").get<std::string>(), std::string("already_launched"));
	test::FakeRunner runner{world.runs, ask.at("attemptId").get<std::string>()};
	const auto& credential = world.runs.credentials.at("claude-a");
	const auto claimed = world.attempt(AttemptCall::Claim, credential, runner.claim_body());
	LAPILLI_CHECK(claimed.at("granted").get<bool>());
	const auto key = claimed.at("key").get<std::string>();
	//返事を失った送り直しには、同じ鍵
	LAPILLI_CHECK_EQ(world.attempt(AttemptCall::Claim, credential, runner.claim_body()).at("key").get<std::string>(), key);
	LAPILLI_CHECK_EQ(world.attempt(AttemptCall::Report, "wrong", runner.finish_body(), 400).at("error").get<std::string>(), std::string("invalid_body"));
	LAPILLI_CHECK_EQ(world.attempt(AttemptCall::Finish, "wrong", runner.finish_body(), 401).at("error").get<std::string>(), std::string("unauthorized"));
	LAPILLI_CHECK_EQ(world.attempt(AttemptCall::Finish, key, runner.finish_body()).at("status").get<std::string>(), std::string("accepted"));
	LAPILLI_CHECK_EQ(world.attempt(AttemptCall::Finish, key, runner.finish_body()).at("status").get<std::string>(), std::string("duplicate"));
	LAPILLI_CHECK_EQ(world.runs.state(run.at("requestId").get<std::string>()), std::string("succeeded"));
	LAPILLI_CHECK(world.client->connected());
	const auto workers = world.control->run_relay()->workers();
	LAPILLI_CHECK(workers[0].at("lastSeenAt").is_string() && workers[1].at("lastSeenAt").is_null());
}

LAPILLI_TEST("任せていない拠点と起動先、違うトークンは断る") {
	World world;
	world.settle();
	LAPILLI_CHECK_EQ(world.launcher(LauncherCall::Reserved, "", 403, "site-b").at("error").get<std::string>(), std::string("site_not_allowed"));
	LAPILLI_CHECK_EQ(world.launcher(LauncherCall::Reserved, "", 401, "site-a", "wrong").at("error").get<std::string>(), std::string("unauthorized"));
	test::FakeRunner runner{world.runs, "e1-00.x"};
	//site-b に任せた起動先の資格は、このワーカーからは使えない
	LAPILLI_CHECK_EQ(world.attempt(AttemptCall::Claim, world.runs.credentials.at("claude-b"), runner.claim_body(), 403).at("error").get<std::string>(), std::string("site_not_allowed"));
	LAPILLI_CHECK_EQ(world.attempt(AttemptCall::Claim, "unknown-credential", runner.claim_body(Json{{"attemptId", world.runs.epoch() + ".x"}}), 401).at("error").get<std::string>(), std::string("unauthorized"));
}

LAPILLI_TEST("預かった結果は、起動先がそのワーカーの環境で、実行権を渡し終えた試行だけ、鍵なしで受ける") {
	World world;
	world.settle();
	const auto target = [&](const std::string& environment) {
		const auto made = world.runs.human("targets", Json{{"schemaVersion", 1}, {"id", "claude-a"}, {"provider", "worker"}, {"environmentId", environment}, {"launcherSite", "site-a"}});
		world.runs.credentials["claude-a"] = made.body.at("exchangeCredential").get<std::string>();
		LAPILLI_CHECK_EQ(world.runs.human("targets/claude-a/state", Json{{"verified", true}}).status, 200);
	};
	const auto recover = [&](const Json& body) { return world.client->recover(body.dump()); };
	const auto claimed = [&](const std::string& name) {
		const auto run = world.runs.submit(world.runs.order(name)).body.at("run");
		const auto ask = test::FakeLauncher::ask_of(world.launcher(LauncherCall::Reserved).at("reserved")[0]);
		LAPILLI_CHECK(world.launcher(LauncherCall::Launch, ask.dump()).at("granted").get<bool>());
		test::FakeRunner runner{world.runs, ask.at("attemptId").get<std::string>()};
		LAPILLI_CHECK_EQ(recover(runner.finish_body()).status, 401);	//まだだれも実行権を持っていない
		LAPILLI_CHECK(world.attempt(AttemptCall::Claim, world.runs.credentials.at("claude-a"), runner.claim_body()).at("granted").get<bool>());
		return std::pair{run.at("requestId").get<std::string>(), runner.finish_body()};
	};
	target(world.service);
	const auto [mine, result] = claimed("one");
	LAPILLI_CHECK_EQ(lapilli::json::parse(recover(result).body).at("status").get<std::string>(), std::string("accepted"));
	LAPILLI_CHECK_EQ(lapilli::json::parse(recover(result).body).at("status").get<std::string>(), std::string("duplicate"));
	LAPILLI_CHECK_EQ(world.runs.state(mine), std::string("succeeded"));
	target("concordia_worker_b");
	const auto [theirs, other] = claimed("two");
	LAPILLI_CHECK_EQ(recover(other).status, 401);
	LAPILLI_CHECK_EQ(world.runs.state(theirs), std::string("claimed"));
}

LAPILLI_TEST("権限を外したワーカーは断られ、台帳が開く前は後で試せると答える") {
	World world;
	world.settle();
	world.cernere.grant(world.service, {});
	std::string error;
	for (int i = 0; i < 200 && error != "control_refused"; ++i) {
		const auto answer = world.client->launcher(LauncherCall::Reserved, "site-a", world.runs.net.tokens.at("site-a"), "");
		error = lapilli::json::parse(answer.body).value("error", "");
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	LAPILLI_CHECK_EQ(error, std::string("control_refused"));
	world.cernere.grant(world.service, {kRunRelayScope});
	world.settle();
	const auto port = world.control->worker_port();
	world.control->stop();
	world.control.reset();
	LAPILLI_CHECK_EQ(world.client->launcher(LauncherCall::Reserved, "site-a", "t", "").status / 100, 5);
	world.open_control(port, false);
	for (int i = 0; i < 400 && error != "control_unavailable"; ++i) {
		const auto answer = world.client->launcher(LauncherCall::Reserved, "site-a", world.runs.net.tokens.at("site-a"), "");
		error = lapilli::json::parse(answer.body).value("error", "");
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	LAPILLI_CHECK_EQ(error, std::string("control_unavailable"));
	//管制が戻れば、同じ接続先のまま続く
	world.control->run_relay()->attach({.ledger = world.runs.ledger.get(), .sites = &world.runs.net.sites});
	world.settle();
}

LAPILLI_TEST("Cernere が切れている間は、新しい起動を許さず、台帳を動かさない") {
	World world;
	world.settle();
	(void)world.runs.submit(world.runs.order("one"));
	const auto row = world.runs.reserved().at(0);
	world.cernere.close();
	for (int i = 0; i < 3000 && world.control->authority_open(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
	const auto answer = world.control->run_relay()->launcher(world.service, Json{{"call", "launch"}, {"site", "site-a"}, {"token", world.runs.net.tokens.at("site-a")}, {"body", test::FakeLauncher::ask_of(row).dump()}});
	LAPILLI_CHECK_EQ(answer.status, 503);
	LAPILLI_CHECK_EQ(answer.body.at("error").get<std::string>(), std::string("waiting_for_authority"));
	LAPILLI_CHECK_EQ(world.runs.reserved().size(), std::size_t{1});
}

LAPILLI_TEST("管制の待ち受けは loopback と Tailscale の番地だけで、片方だけの設定は断る") {
	const std::string workers = R"([{"service":"concordia_worker_a","sites":["site-a","site-b"]}])";
	const auto read = [&](const std::string& listen, const std::string& list) {
		return read_worker_listen(config::MapEnv({{"CONCORDIA_WORKER_LISTEN", listen}, {"CONCORDIA_WORKERS", list}}));
	};
	const auto good = read("100.70.1.2:11113", workers);
	LAPILLI_CHECK(good && *good);
	LAPILLI_CHECK_EQ((*good)->place.address, std::string("100.70.1.2"));
	LAPILLI_CHECK_EQ((*good)->place.port, std::uint16_t{11113});
	LAPILLI_CHECK((*good)->workers.at("concordia_worker_a").contains("site-b"));
	LAPILLI_CHECK_EQ((*read("[fd7a:115c:a1e0::1]:443", workers))->place.address, std::string("fd7a:115c:a1e0::1"));
	for (const char* listen : {"0.0.0.0:1", "192.168.0.2:1", "localhost:1", "100.70.1.2", "100.70.1.2:0", "100.70.1.2:x", "", "[::]:1"}) LAPILLI_CHECK(!read(listen, workers));
	for (const char* list : {"", "[]", "{}", R"([{"service":"concordia","sites":["site-a"]}])", R"([{"service":"concordia_worker_a","sites":[]}])", R"([{"service":"concordia_worker_a","sites":["A"]}])",
			 R"([{"service":"concordia_worker_a","sites":["site-a"]},{"service":"concordia_worker_b","sites":["site-a"]}])"}) {
		LAPILLI_CHECK(!read("127.0.0.1:1", list));
	}
	LAPILLI_CHECK(!*read_worker_listen(config::MapEnv()));
	LAPILLI_CHECK(!read_worker_listen(config::MapEnv({{"CONCORDIA_WORKERS", workers}})));
}

LAPILLI_TEST("ワーカーの設定は、足りなければ名前だけの理由で断り、秘密は環境から取り出す") {
	std::map<std::string, std::string, std::less<>> good{{"CONCORDIA_WORKER_NAME", "concordia_worker_a"}, {"CONCORDIA_WORKER_CONTROL_URL", "wss://100.70.1.2:11113"}, {"CONCORDIA_WORKER_ENDPOINT", kEndpoint}, {"CONCORDIA_WORKER_STATE_PATH", kState}, {"CONCORDIA_CERNERE_CLIENT_ID", "id"},
		{"CONCORDIA_CERNERE_CLIENT_SECRET", "secret"}, {"CONCORDIA_SERVICE_LINK_CERNERE_KEYS", kHash}};
	std::vector<std::string> taken;
	std::string credential = kSecret;
	std::optional<std::string> targets = "cloud-a=" + kSecret;
	const auto read = [&](std::map<std::string, std::string, std::less<>> values) {
		return worker::read_config(config::MapEnv(std::move(values)), [&](std::string_view name) -> std::optional<std::string> {
			taken.emplace_back(name);
			if (name == "CONCORDIA_SERVICE_LINK_KEY") return "key";
			if (name == "CONCORDIA_WORKER_TARGET_CREDENTIALS") return targets;
			if (name.starts_with("CC_NOTION_TOKEN_") || name == "CONCORDIA_WORKER_REVISOR_TOKEN") return std::nullopt;
			return credential.empty() ? std::nullopt : std::optional(credential);
		});
	};
	const auto config = read(good);
	LAPILLI_CHECK(config.has_value());
	LAPILLI_CHECK_EQ(config->name, std::string("concordia_worker_a"));
	LAPILLI_CHECK(std::get<worker::Config::Tailnet>(config->route).control.remote_only);
	LAPILLI_CHECK(taken == (std::vector<std::string>{"CONCORDIA_SERVICE_LINK_KEY", "CONCORDIA_WORKER_EXCHANGE_CREDENTIAL", "CONCORDIA_WORKER_TARGET_CREDENTIALS", "CONCORDIA_WORKER_TOKEN", "CONCORDIA_WORKER_REVISOR_TOKEN", "CC_NOTION_TOKEN_TEAM_DISCUSSION", "CC_NOTION_TOKEN_KNOWLEDGE_FLOW"}));
	LAPILLI_CHECK(config->target_credentials == (std::map<std::string, std::string>{{"cloud-a", kSecret}}));
	for (const std::string& bad : {std::string("cloud-a"), "=" + kSecret, std::string("cloud-a=short"), "a=" + kSecret + ",a=" + kSecret, "a=" + kSecret + ","}) {
		targets = bad;
		const auto refused = read(good);
		LAPILLI_CHECK(!refused);
		LAPILLI_CHECK(refused.error().starts_with("CONCORDIA_WORKER_TARGET_CREDENTIALS"));
		LAPILLI_CHECK(refused.error().find(kSecret) == std::string::npos);
	}
	targets.reset();
	for (const auto& [name, value] : {std::pair{"CONCORDIA_WORKER_NAME", "concordia"}, std::pair{"CONCORDIA_WORKER_NAME", "concordia_worker_"}, std::pair{"CONCORDIA_WORKER_CONTROL_URL", "http://x"},
			 std::pair{"CONCORDIA_WORKER_CONTROL_URL", ""}, std::pair{"CONCORDIA_WORKER_ENDPOINT", "worker"}, std::pair{"CONCORDIA_WORKER_STATE_PATH", "worker.db"}, std::pair{"CONCORDIA_SERVICE_LINK_CERNERE_KEYS", ""}}) {
		auto values = good;
		values[name] = value;
		const auto refused = read(values);
		LAPILLI_CHECK(!refused);
		LAPILLI_CHECK(refused.error().starts_with(name));
	}
	auto neither = good;
	neither.erase("CONCORDIA_WORKER_CONTROL_URL");
	LAPILLI_CHECK(!read(neither));	//管制への道が無い
	credential = "short";
	LAPILLI_CHECK(read(good).error().starts_with("CONCORDIA_WORKER_EXCHANGE_CREDENTIAL"));
}

LAPILLI_TEST("Tailscale の道でも、状態と判定の記録は、それぞれの権限で渡す") {
	World world;
	world.settle();
	const auto refused = world.client->put(RelayCall::State, "x");
	LAPILLI_CHECK_EQ(refused.status, 503);
	LAPILLI_CHECK_EQ(lapilli::json::parse(refused.body).at("error").get<std::string>(), std::string("control_refused"));
	world.cernere.grant(world.service, {kRunRelayScope, kStatePutScope, kHarnessPutScope});
	for (int i = 0; i < 400 && world.client->put(RelayCall::State, "x").status != 200; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
	const auto taken = world.client->put(RelayCall::State, "封筒");
	LAPILLI_CHECK_EQ(taken.status, 200);
	LAPILLI_CHECK_EQ(lapilli::json::parse(taken.body).at("from").get<std::string>(), world.service);
	LAPILLI_CHECK_EQ(lapilli::json::parse(world.client->put(RelayCall::Harness, "{}").body).at("error").get<std::string>(), std::string("harness_not_kept"));
}

LAPILLI_TEST("判定の記録は、子と管制の接続を通って台帳に残り、つながり直した送り直しでも 1 件のまま") {
	World world;
	test::TempDb files;
	harness_ledger::Ledger ledger(files.open(),
		{.assigned = [&](const harness_ledger::AttemptKey& key) { return key == harness_ledger::AttemptKey{"ars", world.service, world.service, "run-1", "build", 1}; }, .now_ms = [] { return test::kMirrorStart; }});
	world.control->run_relay()->attach({.ledger = world.runs.ledger.get(), .sites = &world.runs.net.sites,
		.harness = [&](const std::string& worker, const std::string& body) { return ledger.take(worker, body); }});
	world.cernere.grant(world.service, {kRunRelayScope, kHarnessPutScope});
	world.settle();
	Json batch{{"schemaVersion", 1}, {"kind", "events"}, {"orgId", "ars"}, {"environmentId", world.service}, {"workerId", world.service}, {"workflowRunId", "run-1"}, {"nodeId", "build"}, {"attempt", 1},
		{"events", Json::array({Json{{"eventId", "e1"}, {"evaluationId", "v1"}, {"ruleId", "no-main-push"}, {"sequence", 1}, {"observedAt", shared::format_iso_ms(test::kMirrorStart)}, {"severity", "error"},
			{"decision", "deny"}, {"summary", "main への直接の push を止めた"}, {"evidenceRef", nullptr}}})}};
	for (int i = 0; i < 2; ++i) {
		const auto answer = world.client->put(RelayCall::Harness, batch.dump());
		LAPILLI_CHECK_EQ(answer.status, 200);
		LAPILLI_CHECK_EQ(lapilli::json::parse(answer.body), (Json{{"acked", 1}, {"conflicts", 0}}));
		world.connect();
	}
	LAPILLI_CHECK_EQ(ledger.events({.workflow_run_id = "run-1"}).size(), std::size_t{1});
	batch["attempt"] = 2;
	LAPILLI_CHECK_EQ(lapilli::json::parse(world.client->put(RelayCall::Harness, batch.dump()).body).at("error").get<std::string>(), std::string("not_assigned"));
}

//同じ (偽の) Cernere に、2 つの組織のワーカーを登録する。登録と許しは Cernere が持ち、だれを自分のワーカーとするかは管制の一覧が持つ
LAPILLI_TEST("組織の分離: 同じ Cernere に登録した別の組織のワーカーは、許しを間違えて付けても、状態を報告できない") {
	World world;
	world.settle();
	const std::string other = "concordia_worker_org_b";
	const auto key = test::new_key();
	world.cernere.enroll(other, key);
	for (const auto& name : {world.service, other}) world.cernere.grant(name, {kRunRelayScope, kStatePutScope, kHarnessPutScope});
	for (int i = 0; i < 400 && world.client->put(RelayCall::State, "x").status != 200; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
	LAPILLI_CHECK_EQ(world.client->put(RelayCall::State, "封筒").status, 200);	//正しい組織は通る
	const auto theirs = std::shared_ptr<ServiceLink>(std::move(*ServiceLink::start(world.config(other, key), {})));
	worker::RelayControl client(theirs, PeerPlace{.url = "wss://127.0.0.1:" + std::to_string(world.control->worker_port()), .local_name = {}, .remote_only = true});
	const auto told = [&] {
		const auto answer = client.put(RelayCall::State, "別の組織の封筒");
		LAPILLI_CHECK(answer.status != 200);
		return lapilli::json::parse(answer.body).at("error").get<std::string>();
	};
	for (int i = 0; i < 10; ++i) LAPILLI_CHECK(told() != "control_refused");	//許しが無ければ、つなぐ所まで行けない
	world.cernere.allow(other, kSelfService);	//人の間違い
	std::string error;
	for (int i = 0; i < 400 && error != "control_refused"; ++i) {
		error = told();
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	LAPILLI_CHECK_EQ(error, std::string("control_refused"));	//つながったが、一覧に無いので断られた
	LAPILLI_CHECK_EQ(client.launcher(LauncherCall::Reserved, "site-a", world.runs.net.tokens.at("site-a"), "").status, 503);
	LAPILLI_CHECK_EQ(client.put(RelayCall::Review, "{}").status, 503);	//この道には、審査の頼みの操作が無い
	LAPILLI_CHECK_EQ(world.client->put(RelayCall::State, "封筒").status, 200);
	theirs->stop();
}
