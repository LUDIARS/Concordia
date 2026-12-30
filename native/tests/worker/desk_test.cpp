// Domain: execution-worker
// ワーカーの判断と控え: 意図を先に残すこと、動いたか分からない物を二度と起動しないこと、結果を預かって届けること。管制は偽物。
#include "worker/desk.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace concordia;
using namespace concordia::worker;
using lapilli::Json;

namespace {

const std::string kCredential = "exchange-secret";

struct FakeControl final : Control {
	std::vector<std::string> asked;
	std::function<ControlAnswer(const std::string& call)> say = [](const std::string&) { return ControlAnswer{200, R"({"ok":true})"}; };
	ControlAnswer take(const std::string& call, const std::string& rest) {
		asked.push_back(call + "|" + rest);
		return say(call);
	}
	ControlAnswer launcher(session_runs::LauncherCall call, const std::string& site, const std::string& token, const std::string& body) override {
		return take(std::string(name_of(call)), site + "|" + token + "|" + body);
	}
	ControlAnswer attempt(session_runs::AttemptCall call, const std::string& proof, const std::string& body) override { return take(std::string(name_of(call)), proof + "|" + body); }
	[[nodiscard]] std::string route() const override { return "fake"; }
	ControlAnswer recover(const std::string& body) override { return take("recover", body); }
	ControlAnswer put(chain::RelayCall call, const std::string& body) override { return take(call == chain::RelayCall::Harness ? "harness" : call == chain::RelayCall::Think ? "think" : call == chain::RelayCall::Loop ? "loop" : "state", body); }
	[[nodiscard]] bool connected() const override { return true; }
	int count(const std::string& call) const {
		int out = 0;
		for (const auto& each : asked) out += each.starts_with(call + "|") ? 1 : 0;
		return out;
	}
};

struct World {
	std::int64_t now = 1'800'000'000'000;
	FakeControl control;
	std::unique_ptr<Store> store;
	std::unique_ptr<Desk> desk;
	Capabilities capabilities{[this] { return now; }};
	std::string path;

	explicit World(const std::string& at = ":memory:") : path(at) { open(); }
	void open() {
		desk.reset();
		store.reset();
		store = Store::open(path, [this] { return now; });
		desk = std::make_unique<Desk>(Desk::Options{.control = &control, .store = store.get(), .capabilities = &capabilities, .exchange_credential = kCredential, .target_credentials = {{"cloud", "cloud-secret"}}, .worker = "concordia_worker_a", .version = "v", .log = {}});
	}
	ControlAnswer ask(const std::string& call, const Json& body, const std::string& proof = "") const {
		return desk->answer(Json{{"contract", kDoorContract}, {"call", call}, {"site", "site-a"}, {"token", "site-token"}, {"proof", proof}, {"body", body.dump()}});
	}
	static Json launch_body(const std::string& attempt) {
		return Json{{"attemptId", attempt}, {"ledgerEpoch", "e1"}, {"service", "s"}, {"operation", "o"}, {"profile", "p"}, {"target", "t"}, {"requestHash", "h"}};
	}
	static Json claim_body(const std::string& attempt, const std::string& nonce = "n1") { return Json{{"attemptId", attempt}, {"nonce", nonce}}; }
	static Json finish_body(const std::string& attempt, const std::string& outcome = "succeeded") { return Json{{"attemptId", attempt}, {"outcome", outcome}}; }
	void granting() {
		control.say = [](const std::string& call) {
			if (call == "launch") return ControlAnswer{200, R"({"ok":true,"granted":true})"};
			if (call == "claim") return ControlAnswer{200, R"({"ok":true,"granted":true,"key":"key-1"})"};
			if (call == "finish" || call == "recover") return ControlAnswer{200, R"({"ok":true,"status":"accepted"})"};
			return ControlAnswer{200, R"({"ok":true})"};
		};
	}
	void running(const std::string& attempt) {
		granting();
		LAPILLI_CHECK(granted(ask("launch", launch_body(attempt))));
		LAPILLI_CHECK(granted(ask("claim", claim_body(attempt))));
	}
	static bool granted(const ControlAnswer& answer) { return answer.status == 200 && lapilli::json::parse(answer.body).at("granted").get<bool>(); }
	static std::string field(const ControlAnswer& answer, const char* name) { return lapilli::json::parse(answer.body).value(name, ""); }
};

} // namespace

LAPILLI_TEST("許しの出た割当だけに実行権を聞き、資格はここで付けて、だれにも返さない") {
	World world;
	world.granting();
	LAPILLI_CHECK_EQ(World::field(world.ask("claim", World::claim_body("a")), "reason"), std::string("not_assigned_here"));
	LAPILLI_CHECK(world.control.asked.empty());
	LAPILLI_CHECK(World::granted(world.ask("launch", World::launch_body("a"))));
	LAPILLI_CHECK_EQ(world.control.asked.back(), "launch|site-a|site-token|" + World::launch_body("a").dump());
	LAPILLI_CHECK_EQ(world.ask("receipt", Json{{"attemptId", "a"}, {"result", "accepted"}, {"remoteId", "session-9"}}).status, 200);
	LAPILLI_CHECK_EQ(world.store->remote_id("a").value_or(""), std::string("session-9"));
	const auto claimed = world.ask("claim", World::claim_body("a"));
	LAPILLI_CHECK(World::granted(claimed));
	LAPILLI_CHECK(claimed.body.find(kCredential) == std::string::npos);
	LAPILLI_CHECK(world.control.asked.back().starts_with("claim|" + kCredential + "|"));
	//返事を失った同じランナーは聞き直せて、別のランナーは管制に聞く前に断る
	LAPILLI_CHECK(World::granted(world.ask("claim", World::claim_body("a"))));
	LAPILLI_CHECK_EQ(World::field(world.ask("claim", World::claim_body("a", "n2")), "reason"), std::string("not_assigned_here"));
	LAPILLI_CHECK_EQ(world.control.count("claim"), 2);
	//鍵の違う報告と結果は渡さない
	LAPILLI_CHECK_EQ(world.ask("report", World::finish_body("a"), "other").status, 401);
	LAPILLI_CHECK_EQ(world.ask("finish", World::finish_body("a"), "other").status, 401);
	LAPILLI_CHECK_EQ(world.ask("report", World::finish_body("a"), "key-1").status, 200);
	LAPILLI_CHECK_EQ(World::field(world.ask("finish", World::finish_body("a"), "key-1"), "status"), std::string("accepted"));
	LAPILLI_CHECK_EQ(world.store->counts().undelivered, 0);
}

LAPILLI_TEST("クラウドの起動先には、その起動先の資格を付ける。鍵を失った取り次ぎ役の結果は、聞いた時の乱数で確かめて、ワーカーの名前で届ける") {
	World world;
	world.granting();
	auto launch = World::launch_body("c");
	launch["target"] = "cloud";
	LAPILLI_CHECK(World::granted(world.ask("launch", launch)));
	//実行権が出る前の乱数では、何も届けない
	LAPILLI_CHECK_EQ(world.ask("finish", World::finish_body("c"), "n1").status, 401);
	const auto claimed = world.ask("claim", World::claim_body("c"));
	LAPILLI_CHECK(World::granted(claimed));
	LAPILLI_CHECK(claimed.body.find("cloud-secret") == std::string::npos);
	LAPILLI_CHECK(world.control.asked.back().starts_with("claim|cloud-secret|"));
	LAPILLI_CHECK_EQ(world.ask("report", World::finish_body("c"), "n1").status, 401);
	LAPILLI_CHECK_EQ(world.ask("finish", World::finish_body("c"), "n2").status, 401);
	LAPILLI_CHECK_EQ(World::field(world.ask("finish", World::finish_body("c"), "n1"), "status"), std::string("accepted"));
	LAPILLI_CHECK_EQ(world.control.asked.back(), "recover|" + World::finish_body("c").dump());
	LAPILLI_CHECK_EQ(world.control.count("finish"), 0);
}

LAPILLI_TEST("起動の許しが出たか分からない試行は、二度と管制に聞かない。届かなかったと分かれば、また聞ける") {
	World world;
	world.control.say = [](const std::string&) { return ControlAnswer{503, R"({"error":"control_unreachable"})"}; };
	LAPILLI_CHECK_EQ(world.ask("launch", World::launch_body("a")).status, 503);
	LAPILLI_CHECK(!world.store->step_of("a"));
	world.control.say = [](const std::string&) { return ControlAnswer{504, R"({"error":"control_no_answer"})"}; };
	LAPILLI_CHECK_EQ(world.ask("launch", World::launch_body("a")).status, 504);
	LAPILLI_CHECK(world.store->step_of("a") == Step::Unsure);
	world.granting();
	LAPILLI_CHECK_EQ(World::field(world.ask("launch", World::launch_body("a")), "reason"), std::string("already_launched"));
	LAPILLI_CHECK_EQ(world.control.count("launch"), 2);
	LAPILLI_CHECK(!World::granted(world.ask("claim", World::claim_body("a"))));
	//許しが出た後の聞き直しも、管制へ渡さない
	LAPILLI_CHECK(World::granted(world.ask("launch", World::launch_body("b"))));
	LAPILLI_CHECK(!World::granted(world.ask("launch", World::launch_body("b"))));
	LAPILLI_CHECK_EQ(world.control.count("launch"), 3);
}

LAPILLI_TEST("控えに書けなければ、管制に聞かず、許しも渡さない") {
	World world;
	world.granting();
	LAPILLI_CHECK(World::granted(world.ask("launch", World::launch_body("a"))));
	//管制が答える間に控えが使えなくなる: 許しが出ていても渡さない
	world.control.say = [&](const std::string&) {
		world.store->forget("b");
		return ControlAnswer{200, R"({"ok":true,"granted":true})"};
	};
	const auto answer = world.ask("launch", World::launch_body("b"));
	LAPILLI_CHECK_EQ(answer.status, 503);
	LAPILLI_CHECK_EQ(World::field(answer, "error"), std::string("worker_record_unavailable"));
}

LAPILLI_TEST("管制に届かない結果は預かり、作り直した後でも、鍵なしで同じ本文を 1 度だけ届ける") {
	const auto dir = std::filesystem::temp_directory_path() / ("concordia_worker_desk-" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(dir);
	{
		World world((dir / "worker.db").string());
		world.running("a");
		world.control.say = [](const std::string&) { return ControlAnswer{504, R"({"error":"control_no_answer"})"}; };
		const auto kept = world.ask("finish", World::finish_body("a"), "key-1");
		LAPILLI_CHECK_EQ(kept.status, 202);
		LAPILLI_CHECK_EQ(World::field(kept, "status"), std::string("kept"));
		//同じ試行の違う結果には替えない
		LAPILLI_CHECK_EQ(World::field(world.ask("finish", World::finish_body("a", "failed"), "key-1"), "status"), std::string("rejected"));
		LAPILLI_CHECK(!world.desk->deliver());
		world.open();	//ワーカーの作り直し
		LAPILLI_CHECK_EQ(world.store->counts().undelivered, 1);
		world.granting();
		LAPILLI_CHECK(world.desk->deliver());
		LAPILLI_CHECK_EQ(world.control.asked.back(), "recover|" + World::finish_body("a").dump());
		LAPILLI_CHECK_EQ(world.store->counts().undelivered, 0);
		const auto before = world.control.asked.size();
		LAPILLI_CHECK(world.desk->deliver());
		LAPILLI_CHECK_EQ(world.control.asked.size(), before);
		LAPILLI_CHECK(world.store->step_of("a") == Step::Ended);
		//管制が受け取らない結果は、送るのをやめて残す
		world.running("b");
		world.control.say = [](const std::string& call) { return ControlAnswer{call == "recover" ? 401 : 503, "{}"}; };
		LAPILLI_CHECK_EQ(world.ask("finish", World::finish_body("b"), "key-1").status, 202);
		LAPILLI_CHECK(world.desk->deliver());
		LAPILLI_CHECK_EQ(world.store->counts().rejected, 1);
		LAPILLI_CHECK_EQ(world.store->counts().undelivered, 0);
	}
	//控えに、鍵も資格もトークンも無い
	std::ifstream in(dir / "worker.db", std::ios::binary);
	std::stringstream bytes;
	bytes << in.rdbuf();
	for (const std::string& secret : {std::string("key-1"), kCredential, std::string("site-token"), std::string("\"n1\"")}) LAPILLI_CHECK(bytes.str().find(secret) == std::string::npos);
	std::filesystem::remove_all(dir);
}

LAPILLI_TEST("控えは 1 つのワーカーの物。途中で落ちた起動は、分からない物として残る") {
	World world;
	LAPILLI_CHECK(world.store->adopt("concordia_worker_a", "s1"));
	LAPILLI_CHECK(world.store->adopt("concordia_worker_a", "s2"));
	LAPILLI_CHECK(!world.store->adopt("concordia_worker_b", "s1"));
	const Assignment left{.attempt_id = "x", .ledger_epoch = "e", .site = "s", .service = "s", .operation = "o", .profile = "p", .target = "t", .request_hash = "h"};
	const auto dir = std::filesystem::temp_directory_path() / ("concordia_worker_store-" + std::to_string(std::random_device{}()));
	std::filesystem::create_directories(dir);
	const auto path = (dir / "worker.db").string();
	const auto now = [&world] { return world.now; };
	{
		auto store = Store::open(path, now);
		LAPILLI_CHECK(store->begin_launch(left));
		LAPILLI_CHECK(!store->begin_launch(left));
		//動いている間は、別のワーカーが同じ控えを使えない
		bool refused = false;
		try {
			(void)Store::open(path, now);
		} catch (const lapilli::sqlite::Error&) {
			refused = true;
		}
		LAPILLI_CHECK(refused);
	}
	{
		auto store = Store::open(path, now);
		LAPILLI_CHECK(store->step_of("x") == Step::Unsure);
		LAPILLI_CHECK_EQ(store->counts().unsure, 1);
	}
	world.now += std::int64_t{61} * 24 * 60 * 60 * 1000;
	LAPILLI_CHECK(!Store::open(path, now)->step_of("x"));
	std::filesystem::remove_all(dir);
}

LAPILLI_TEST("知らない契約・頼み・形は断り、様子には数だけを出す") {
	World world;
	LAPILLI_CHECK_EQ(world.desk->answer(Json()).status, 400);
	LAPILLI_CHECK_EQ(world.desk->answer(Json{{"contract", "cc-worker-door/2"}, {"call", "status"}}).status, 400);
	LAPILLI_CHECK_EQ(world.ask("edit", Json::object()).status, 404);
	LAPILLI_CHECK_EQ(world.ask("recover", Json::object()).status, 404);
	LAPILLI_CHECK_EQ(world.ask("launch", Json::object()).status, 400);
	LAPILLI_CHECK_EQ(world.ask("claim", Json{{"attemptId", "a"}}).status, 400);
	LAPILLI_CHECK_EQ(world.ask("finish", World::finish_body("a")).status, 401);
	LAPILLI_CHECK_EQ(world.desk->answer(Json{{"contract", kDoorContract}, {"call", "reserved"}, {"site", "s"}}).status, 401);
	LAPILLI_CHECK(world.control.asked.empty());
	world.running("a");
	const auto status = lapilli::json::parse(world.ask("status", Json::object()).body);
	LAPILLI_CHECK_EQ(status.at("runs").at("open").get<int>(), 1);
	LAPILLI_CHECK(status.at("control").at("connected").get<bool>());
}

LAPILLI_TEST("開発ツールの判定の記録は、形を確かめてそのまま取り次ぎ、管制の答えをそのまま返す") {
	World world;
	const auto event = [](std::int64_t sequence) {
		return Json{{"eventId", "e-" + std::to_string(sequence)}, {"evaluationId", "v-1"}, {"ruleId", "git.push"}, {"sequence", sequence}, {"observedAt", "2027-01-15T08:00:00.000Z"}, {"severity", "error"}, {"decision", "deny"},
			{"summary", "push は承認が要る"}, {"evidenceRef", nullptr}};
	};
	const auto batch = [&](Json events) {
		return Json{{"schemaVersion", 1}, {"kind", "events"}, {"orgId", "org"}, {"environmentId", "env"}, {"workerId", "concordia_worker_a"}, {"workflowRunId", "run-1"}, {"nodeId", "n1"}, {"attempt", 1}, {"events", std::move(events)}};
	};
	world.control.say = [](const std::string&) { return ControlAnswer{200, R"({"accepted":true,"upTo":4})"}; };
	const auto good = batch(Json::array({event(3), event(4)}));
	const auto answer = world.ask("harness", good);
	LAPILLI_CHECK_EQ(answer.status, 200);
	LAPILLI_CHECK_EQ(answer.body, std::string(R"({"accepted":true,"upTo":4})"));
	LAPILLI_CHECK_EQ(lapilli::json::parse(world.control.asked.at(0).substr(std::string("harness|").size())), good);
	//管制が受けられない間も、ワーカーは預からない。送り直すのは Nexus
	world.control.say = [](const std::string&) { return ControlAnswer{503, R"({"error":"harness_not_kept"})"}; };
	LAPILLI_CHECK_EQ(world.ask("harness", good).status, 503);
	const auto sent = world.control.asked.size();
	const auto refuse = [&](Json body, int status = 400) {
		LAPILLI_CHECK_EQ(world.ask("harness", body).status, status);
		LAPILLI_CHECK_EQ(world.control.asked.size(), sent);
	};
	auto changed = [&](const char* key, Json value) {
		auto one = event(3);
		one[key] = std::move(value);
		return batch(Json::array({std::move(one)}));
	};
	refuse(batch(Json::array()));
	refuse(batch(Json::array({event(3), event(5)})));	//番号が続いていない
	refuse(changed("command", "git push"));	//生のコマンドの欄は無い
	refuse(changed("summary", "token ghp_1" + std::string(35, 'a')));
	refuse(changed("summary", "a\nb"));
	refuse(changed("decision", "maybe"));
	refuse(changed("ruleId", nullptr));	//規則が無いのは、許した時だけ
	auto other = good;
	other["workerId"] = "concordia_worker_b";
	refuse(other, 403);
	//抜けた分と、試行の終わり
	auto gap = batch(Json::array());
	gap.erase("events");
	gap["kind"] = "gap";
	gap["from"] = 5;
	gap["to"] = 9;
	gap["reason"] = "expired";
	LAPILLI_CHECK_EQ(world.ask("harness", gap).status, 503);
	gap["to"] = 4;
	LAPILLI_CHECK_EQ(world.ask("harness", gap).status, 400);
	auto close = gap;
	for (const char* key : {"from", "to", "reason"}) close.erase(key);
	close["kind"] = "close";
	close["lastSequence"] = 9;
	LAPILLI_CHECK_EQ(world.ask("harness", close).status, 503);
}

LAPILLI_TEST("考える仕事は、読まず・控えず・送り直さずに取り次ぎ、中身を記録に出さない") {
	World world;
	world.control.say = [](const std::string&) { return ControlAnswer{404, R"({"error":"work_not_found"})"}; };
	const Json ask{{"op", "part"}, {"claim", std::string(300 * 1024, 'c')}};	//口の本文の上限 (256 KiB) より長くてよい
	const auto answer = world.ask("think", ask);
	LAPILLI_CHECK_EQ(answer.status, 404);
	LAPILLI_CHECK_EQ(world.control.asked.back(), "think|" + ask.dump());
	world.control.say = [](const std::string&) { return ControlAnswer{504, R"({"error":"control_no_answer"})"}; };
	LAPILLI_CHECK_EQ(world.ask("think", ask).status, 504);
	LAPILLI_CHECK_EQ(world.control.count("think"), 2);
	LAPILLI_CHECK(world.desk->deliver());
	LAPILLI_CHECK_EQ(world.control.count("think"), 2);
	LAPILLI_CHECK_EQ(world.desk->answer(Json{{"contract", kDoorContract}, {"call", "think"}}).status, 400);
	//オートループの頼みも同じ
	const Json loop{{"contract", "cc-loop/1"}, {"op", "answers"}, {"params", nullptr}};
	LAPILLI_CHECK_EQ(world.ask("loop", loop).status, 504);
	LAPILLI_CHECK_EQ(world.control.asked.back(), "loop|" + loop.dump());
	LAPILLI_CHECK(world.desk->deliver());
	LAPILLI_CHECK_EQ(world.control.count("loop"), 1);
}

LAPILLI_TEST("Nexus の申告は手元に置くだけで、管制には聞かない") {
	World world;
	const Json body{{"schemaVersion", 1}, {"observedAt", shared::format_iso_ms(world.now)}, {"expiresAt", shared::format_iso_ms(world.now + 60'000)}, {"settingsVersion", nullptr}, {"capabilities", Json::array()}};
	LAPILLI_CHECK_EQ(world.ask("declare", body).status, 200);
	LAPILLI_CHECK_EQ(world.ask("declare", Json::object()).status, 400);
	LAPILLI_CHECK(world.capabilities.until().has_value());
	LAPILLI_CHECK(world.control.asked.empty());
}
