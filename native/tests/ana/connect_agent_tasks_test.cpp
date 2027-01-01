// Domain: ana-engine
// 外のエージェントに頼む段: 本物の指令の表と専用の口につなぎ、取りに来る dots だけを偽物にする。
#include "ana/agent_inbox.hpp"
#include "ana/surface/routes.hpp"
#include "ana/surface/views.hpp"

#include <lapilli/http/client.hpp>

#include <filesystem>

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;

namespace {

constexpr std::int64_t kHour = 3'600'000;

//配る見本。試験の中だけの定義ではなく、画面から取り込む物そのもの
Json article_sheet() {
	std::ifstream file(std::filesystem::path(CONCORDIA_ANA_FIXTURE_DIR) / "../../../examples/workflows/officina-article.json", std::ios::binary);
	std::ostringstream text;
	text << file.rdbuf();
	return lapilli::json::parse(text.str());
}

struct TaskBench {
	std::int64_t now = 1'800'000'000'000;
	AgentInbox dots{[this] { return now; }};
	SurfaceBench bench;
	std::string uid;
	std::string digest;

	explicit TaskBench(const std::function<void(surface::Config&, surface::RuntimeDeps&)>& adjust = {})
		: bench([&](surface::Config& config, surface::RuntimeDeps& deps) {
			  config.workflow_projects = {"p1"};
			  config.task_projects = {"p1"};
			  config.task_rules = {{"dots"}, 10};
			  config.unattended_tasks = true;
			  deps.inbox = &dots.inbox;
			  deps.owner = "owner-1";
			  deps.now = [this] { return now; };
			  if (adjust) adjust(config, deps);
		  }) {}

	workflows::Booked<workflows::Entry> publish(const std::function<void(Json&)>& shape = {}) {
		const auto sheet = article_sheet();
		auto definition = sheet.at("definition");
		if (shape) shape(definition);
		auto& book = *bench.runtime->workflows();
		auto saved = book.save({"p1", {}, 0, sheet.at("group"), sheet.at("title"), std::move(definition)}, "owner-1").value();
		uid = saved.uid;
		digest = saved.digest;
		return book.activate(uid, 1, digest, "owner-1");
	}
	std::string start(const std::string& key = "s1") {
		StartRequest request;
		request.project = "p1";
		request.flow = uid;
		request.flow_digest = digest;
		request.start_key = key;
		request.person = {"owner-1", true};
		request.title = "Officina更新の記事";
		request.inputs = {{"since", std::string(40, 'a')}};
		const auto id = bench.runtime->engine().start(request).value().run.id;
		later();
		return id;
	}
	void later(std::int64_t ms = 6000) {
		now += ms;
		bench.runtime->tick();
	}
	std::string state(const std::string& run) { return bench.run(run).state; }
	Json last_kick(const std::string& run) { return surface::run_view(*bench.runtime, run).value().at("kicks").back(); }
	std::string waiting() {
		const auto found = dots.poll();
		LAPILLI_CHECK_EQ(found.size(), std::size_t{1});
		return found.at(0).at("id");
	}
	void answer(DecisionChoice choice) {
		const auto outcome = bench.answer(choice);
		LAPILLI_CHECK(outcome == AnswerOutcome::allowed || outcome == AnswerOutcome::denied);
		later();
	}
	int read_reply(const std::string& run, const std::string& execution, bool person = true) {
		lapilli::http::ServerRequest request;
		request.method = "GET";
		request.path = "/v1/ana/runs/" + run + "/replies/" + execution;
		http::RequestContext context;
		if (person) context.admin_actor = web_sso::AdminActor::Allowed;
		const auto out = surface::handle(*bench.runtime, {config::Mode::solo, "owner-1"}, request, context);
		if (out.status == 200) reply = lapilli::json::parse(out.body);
		return out.status;
	}
	Json reply;
};

} // namespace

LAPILLI_TEST("the article goes to dots, comes back, and a person decides") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	LAPILLI_CHECK_EQ(b.start(), run);	//同じ鍵の二度目は、前の 1 件が返るだけ
	for (int i = 0; i < 3; ++i) b.later();
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{1});

	const auto collect = b.dots.poll().at(0);
	LAPILLI_CHECK_EQ(collect.at("type").get<std::string>(), std::string("run_task"));
	LAPILLI_CHECK_EQ(collect.at("title").get<std::string>(), std::string("Officina更新の記事の材料を集める"));
	LAPILLI_CHECK_EQ(collect.at("params").at("item").get<std::string>(), std::string(40, 'a'));
	LAPILLI_CHECK(!collect.at("params").contains("previous"));
	LAPILLI_CHECK_EQ(b.dots.ack(collect.at("id")), 202);
	b.later();
	LAPILLI_CHECK_EQ(b.last_kick(run).at("agentSummary").get<std::string>(), std::string("dots が受け取り、進めている"));
	LAPILLI_CHECK_EQ(b.state(run), std::string("collect"));
	const Json found = {{"changes", Json::array({{{"title", "効果音のスキル"}}})}};
	LAPILLI_CHECK_EQ(b.dots.result(collect.at("id"), found, "done", "1 件増えた"), 202);
	b.later();
	b.later();

	const auto write = b.dots.poll().at(0);
	LAPILLI_CHECK_EQ(write.at("title").get<std::string>(), std::string("Officina更新の記事を書く"));
	LAPILLI_CHECK_EQ(write.at("params").at("previous"), (Json{{"title", "Officina更新の記事の材料を集める"}, {"summary", "1 件増えた"}, {"detail", found}}));
	LAPILLI_CHECK_EQ(b.dots.ack(write.at("id")), 202);
	LAPILLI_CHECK_EQ(b.dots.result(write.at("id"), {{"title", "音は式で鳴らす"}, {"article", "# 何が増えた？\n本文"}}), 202);
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("read"));

	//決める人に、どの返事かを示す。文は台帳にも判断にも写さず、役割のある人が別の口で読む
	const auto asked = surface::decisions_view(*b.bench.runtime, {"owner-1", true}).at("decisions").at(0);
	const auto& shown = asked.at("request").back();
	LAPILLI_CHECK(shown.at("readable").get<bool>());
	LAPILLI_CHECK(!surface::run_view(*b.bench.runtime, run).value().dump().contains("本文"));
	LAPILLI_CHECK_EQ(b.read_reply(run, shown.at("replyOf")), 200);
	LAPILLI_CHECK_EQ(b.reply.at("detail").at("title").get<std::string>(), std::string("音は式で鳴らす"));
	LAPILLI_CHECK_EQ(b.read_reply(run, shown.at("replyOf"), false), 404);
	LAPILLI_CHECK_EQ(b.read_reply("run-other", shown.at("replyOf")), 404);

	b.answer(DecisionChoice::allow);
	LAPILLI_CHECK_EQ(b.state(run), std::string("place"));	//公開は人がする。許可だけでは終わらない
	b.answer(DecisionChoice::allow);
	LAPILLI_CHECK(b.bench.run(run).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{2});
}

LAPILLI_TEST("sending it back starts from the beginning, once per answer") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	for (int i = 0; i < 2; ++i) {
		LAPILLI_CHECK_EQ(b.dots.result(b.waiting(), {{"changes", Json::array()}}), 202);
		b.later();
		b.later();
	}
	b.answer(DecisionChoice::deny);
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{2});	//人が決めるまで、頼み直さない
	b.answer(DecisionChoice::allow);
	LAPILLI_CHECK_EQ(b.state(run), std::string("collect"));
	LAPILLI_CHECK_EQ(b.dots.poll().at(0).at("params").at("attempt").get<int>(), 2);
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{3});
}

LAPILLI_TEST("closed unless the setting opens it, and nothing leaves outside its range") {
	TaskBench closed([](surface::Config& config, surface::RuntimeDeps&) { config.unattended_tasks = false; });
	LAPILLI_CHECK_EQ(closed.publish().error().code, std::string("unready"));
	TaskBench elsewhere([](surface::Config& config, surface::RuntimeDeps&) { config.task_projects = {"p2"}; });
	LAPILLI_CHECK_EQ(elsewhere.publish().error().code, std::string("unready"));

	const auto refused = [](TaskBench& b, const std::string& why) {
		LAPILLI_CHECK(b.publish().has_value());
		const auto run = b.start();
		b.later();
		LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
		const auto kick = b.last_kick(run);
		LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("not-allowed"));
		LAPILLI_CHECK_EQ(kick.at("effect").get<std::string>(), std::string("none"));
		LAPILLI_CHECK(kick.at("agentSummary").get<std::string>().contains(why));
		LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{0});
	};
	TaskBench other([](surface::Config& config, surface::RuntimeDeps&) { config.task_rules.agents = {"muse"}; });
	refused(other, "設定で開いていない");
	TaskBench stranger([](surface::Config&, surface::RuntimeDeps& deps) { deps.owner = "someone-else"; });
	refused(stranger, "持ち主");

	TaskBench busy([](surface::Config& config, surface::RuntimeDeps&) { config.task_rules.max_per_day = 1; });
	LAPILLI_CHECK(busy.publish().has_value());
	const auto first = busy.start();
	LAPILLI_CHECK_EQ(busy.dots.result(busy.waiting(), {{"changes", Json::array()}}), 202);
	busy.later();
	busy.later();
	LAPILLI_CHECK_EQ(busy.state(first), std::string("again"));	//2 つ目は、同じ日には頼めない
	LAPILLI_CHECK_EQ(busy.dots.made(), std::size_t{1});
	busy.now += 25 * kHour;
	busy.answer(DecisionChoice::allow);
	LAPILLI_CHECK_EQ(busy.dots.made(), std::size_t{2});
}

LAPILLI_TEST("nobody came for it") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	const auto id = b.waiting();
	b.later(13 * kHour);
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	const auto kick = b.last_kick(run);
	LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("not-received"));
	LAPILLI_CHECK_EQ(kick.at("effect").get<std::string>(), std::string("none"));
	LAPILLI_CHECK(b.dots.poll().empty());
	LAPILLI_CHECK_EQ(b.dots.ack(id), 409);	//閉じた後に来ても、始めさせない
	LAPILLI_CHECK_EQ(b.dots.result(id, {{"x", 1}}), 409);
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{1});
}

LAPILLI_TEST("received without a reply is not asked again by itself") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	const auto id = b.waiting();
	LAPILLI_CHECK_EQ(b.dots.ack(id), 202);
	b.later();
	b.later(kHour);
	LAPILLI_CHECK_EQ(b.waiting(), id);	//30 分で受け取り待ちへ戻る。同じ指令のまま
	b.later(12 * kHour);
	LAPILLI_CHECK_EQ(b.state(run), std::string("collect"));	//一度受け取られた物は、受け取りの期限では閉じない
	b.later(11 * kHour);
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	const auto kick = b.last_kick(run);
	LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("no-reply"));
	LAPILLI_CHECK_EQ(kick.at("effect").get<std::string>(), std::string("committed"));
	LAPILLI_CHECK_EQ(b.dots.result(id, {{"x", 1}}), 409);
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{1});
}

LAPILLI_TEST("dots says it could not") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	LAPILLI_CHECK_EQ(b.dots.result(b.waiting(), {{"why", "読めない"}}, "failed", "リポジトリを読めない"), 202);
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	const auto kick = b.last_kick(run);
	LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("task-failed"));
	LAPILLI_CHECK_EQ(b.read_reply(run, kick.at("replyOf")), 200);	//できなかった訳も読める
	LAPILLI_CHECK_EQ(b.reply.at("summary").get<std::string>(), std::string("リポジトリを読めない"));
}

LAPILLI_TEST("a reply too long to hand on is not cut") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	LAPILLI_CHECK_EQ(b.dots.result(b.waiting(), {{"changes", std::string(9000, 'x')}}), 202);
	b.later();
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	LAPILLI_CHECK_EQ(b.last_kick(run).at("error").get<std::string>(), std::string("previous-too-long"));
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{1});
}

LAPILLI_TEST("cancelling before and after it was received") {
	TaskBench early;
	LAPILLI_CHECK(early.publish().has_value());
	const auto waiting = early.start();
	const auto id = early.waiting();
	LAPILLI_CHECK(early.bench.runtime->engine().cancel(waiting, {"owner-1", true}, "requested").has_value());
	early.later();
	early.later();
	LAPILLI_CHECK(early.bench.run(waiting).status == RunStatus::cancelled);
	LAPILLI_CHECK(early.dots.poll().empty());
	LAPILLI_CHECK_EQ(early.dots.ack(id), 409);

	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	const auto taken = b.waiting();
	LAPILLI_CHECK_EQ(b.dots.ack(taken), 202);
	b.later();
	LAPILLI_CHECK(b.bench.runtime->engine().cancel(run, {"owner-1", true}, "requested").has_value());
	b.later();
	LAPILLI_CHECK(b.bench.run(run).status == RunStatus::cancelling);	//もう動いている物は、終わりを待つ
	LAPILLI_CHECK_EQ(b.dots.result(taken, {{"x", 1}}), 202);
	b.later(60000);
	b.later(60000);
	LAPILLI_CHECK(is_terminal(b.bench.run(run).status));
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{1});
}

LAPILLI_TEST("falling between the two tables does not ask twice") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	const auto id = b.waiting();
	//指令を作った後、その ID を控える前に落ちた形に戻す
	auto db = lapilli::sqlite::Database::open(b.bench.dir.file("ana.db"), {});
	db.exec("UPDATE ana_agent_tasks SET instruction = NULL, mark = '', status = 'accepted'");
	b.later(60000);
	b.later(60000);
	LAPILLI_CHECK_EQ(b.waiting(), id);
	LAPILLI_CHECK_EQ(b.dots.made(), std::size_t{1});
	db.exec("UPDATE ana_agent_tasks SET instruction = NULL, mark = '', status = 'accepted'");
	LAPILLI_CHECK(b.bench.runtime->engine().cancel(run, {"owner-1", true}, "requested").has_value());	//作ってあった物を見つけて閉じる
	b.later(60000);
	b.later(60000);
	LAPILLI_CHECK(b.dots.poll().empty());
}

LAPILLI_TEST("what the screen says of a step that cannot be asked") {
	TaskBench b([](surface::Config& config, surface::RuntimeDeps&) { config.task_rules.agents = {"muse"}; });
	LAPILLI_CHECK(b.publish().has_value());
	const auto& steps = [&] {
		lapilli::http::ServerRequest request;
		request.method = "GET";
		request.path = "/v1/ana/workflows";
		return lapilli::json::parse(surface::handle(*b.bench.runtime, {config::Mode::solo, "owner-1"}, request, {}).body).at("workflows").at(0);
	}();
	LAPILLI_CHECK_EQ(steps.at("notices").size(), std::size_t{2});
	LAPILLI_CHECK_EQ(steps.at("steps").at(0).at("agent").get<std::string>(), std::string("dots"));
	LAPILLI_CHECK_EQ(steps.at("steps").at(2).at("role").get<std::string>(), std::string("reviewer"));
	LAPILLI_CHECK_EQ(agent_task_problem("題\n" + std::string(4000, 'x')), std::string());
	LAPILLI_CHECK(agent_task_problem("題\n" + std::string(4001, 'x')).contains("4001"));
	LAPILLI_CHECK(!agent_task_problem(std::string(201, 'x')).empty());
	LAPILLI_CHECK(!agent_task_problem(" \n ").empty());
}

LAPILLI_TEST("the entrance serves the three paths and nothing else") {
	AgentInbox dots([] { return std::int64_t{1'800'000'000'000}; });
	const auto port = dots.entrance.start();
	const auto send = [&](const std::string& method, const std::string& target, std::vector<std::pair<std::string, std::string>> headers, const std::string& body = {}) {
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = "http://127.0.0.1:" + std::to_string(port) + target;
		for (auto& header : headers) request.headers.push_back(std::move(header));
		request.body = body;
		return lapilli::http::fetch(request).status;
	};
	const std::pair<std::string, std::string> host{"host", "dots.example.test"}, key{"x-excubitor-token", kAgentKey}, json{"content-type", "application/json"};
	const auto made = dots.inbox.register_once({"dots", "題", "本文", {{"dedupe_key", "k1"}}, {}}).id;
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions?agent=dots", {host, key}), 200);
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions?agent=dots", {host}), 401);	//同じ機械から来ても、鍵が要る
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions?agent=dots", {host, {"x-excubitor-token", "wrong"}}), 401);
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions?agent=dots", {host, key, {"authorization", kAgentKey}}), 401);
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions?agent=dots", {{"host", "elsewhere.test"}, key}), 403);
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions?agent=dots", {host, key, {"origin", "https://dots.example.test"}}), 403);
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions?agent=muse", {host, key}), 403);	//開けた相手だけ
	LAPILLI_CHECK_EQ(send("POST", "/v1/instructions/" + made + "/ack", {host, key, json}, R"({"agent":"muse"})"), 403);
	for (const char* target : {"/", "/ana", "/ana/workflows", "/v1/ana/runs", "/v1/health", "/v1/admin/settings", "/v1/instructions/history", "/v1/control/cards", "/v1/session-runs/ledger", "/v1/instructions/../admin/settings"}) {
		LAPILLI_CHECK_EQ(std::string(target) + std::to_string(send("GET", target, {host, key})), std::string(target) + "404");
	}
	LAPILLI_CHECK_EQ(send("GET", "/v1/instructions/" + made, {host, key}), 404);
	for (const char* target : {"/v1/instructions", "/v1/instructions/desk-requests", "/v1/ana/runs", "/v1/ana/decisions/x", "/v1/admin/worker-tokens"}) {
		LAPILLI_CHECK_EQ(std::string(target) + std::to_string(send("POST", target, {host, key, json}, "{}")), std::string(target) + "404");
	}
	LAPILLI_CHECK_EQ(send("DELETE", "/v1/instructions?agent=dots", {host, key}), 404);
	LAPILLI_CHECK_EQ(send("POST", "/v1/instructions/" + made + "/ack", {host, key, json}, R"({"agent":"dots"})"), 202);
	LAPILLI_CHECK_EQ(send("POST", "/v1/instructions/" + made + "/result", {host, key, json}, R"({"agent":"dots","status":"done","summary":"済み"})"), 202);
	dots.entrance.stop();
}

LAPILLI_TEST("the entrance opens only when its whole setting is written") {
	const auto read = [](std::map<std::string, std::string, std::less<>> values) { return concordia::http::read_entrance_config(config::MapEnv(std::move(values))); };
	LAPILLI_CHECK(!read({}).value().has_value());
	const auto opened = read({{"CONCORDIA_AGENT_ENTRANCE_URL", "https://Dots.example.test"}, {"CONCORDIA_AGENT_ENTRANCE_PORT", "11350"}}).value().value();
	LAPILLI_CHECK_EQ(opened.host, std::string("dots.example.test"));
	LAPILLI_CHECK_EQ(opened.port, std::uint16_t{11350});
	LAPILLI_CHECK(opened.agents == std::set<std::string>{"dots"});
	LAPILLI_CHECK(!read({{"CONCORDIA_AGENT_ENTRANCE_PORT", "11350"}}));
	LAPILLI_CHECK(!read({{"CONCORDIA_AGENT_ENTRANCE_URL", "https://dots.example.test"}}));
	LAPILLI_CHECK(!read({{"CONCORDIA_AGENT_ENTRANCE_URL", "http://dots.example.test"}, {"CONCORDIA_AGENT_ENTRANCE_PORT", "11350"}}));
	LAPILLI_CHECK(!read({{"CONCORDIA_AGENT_ENTRANCE_URL", "https://dots.example.test"}, {"CONCORDIA_AGENT_ENTRANCE_PORT", "0"}}));
	LAPILLI_CHECK(!read({{"CONCORDIA_AGENT_ENTRANCE_URL", "https://dots.example.test"}, {"CONCORDIA_AGENT_ENTRANCE_PORT", "11350"}, {"CONCORDIA_AGENT_ENTRANCE_AGENTS", "dots,someone"}}));
}
