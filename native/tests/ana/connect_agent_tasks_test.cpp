// Domain: ana-engine
// 外のエージェントに頼む段: 本物の連合の台帳につなぎ、受けて返す dots の Nexus だけを偽物にする。
#include "ana/fake_nexus.hpp"
#include "ana/surface/routes.hpp"
#include "ana/surface/views.hpp"

#include <lapilli/text.hpp>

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
	FakeNexus dots{[this] { return now; }};
	SurfaceBench bench;
	std::string uid;
	std::string digest;

	explicit TaskBench(const std::function<void(surface::Config&, surface::RuntimeDeps&)>& adjust = {})
		: bench([&](surface::Config& config, surface::RuntimeDeps& deps) {
			  config.workflow_projects = {"p1"};
			  config.task_projects = {"p1"};
			  config.task_rules = {{"dots"}, 10};
			  config.unattended_tasks = true;
			  deps.tasks = &dots.ledger;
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
		dots.ledger.tick();
		bench.runtime->tick();
	}
	std::string state(const std::string& run) { return bench.run(run).state; }
	Json last_kick(const std::string& run) { return surface::run_view(*bench.runtime, run).value().at("kicks").back(); }
	std::string said(const std::string& run) { return last_kick(run).at("agentSummary"); }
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

using federation::AssignmentState;
using federation::TaskOutcome;

} // namespace

LAPILLI_TEST("the article goes to dots over its connection, comes back, and a person decides") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	LAPILLI_CHECK_EQ(b.start(), run);	//同じ鍵の二度目は、前の 1 件が返るだけ
	for (int i = 0; i < 3; ++i) b.later();
	LAPILLI_CHECK_EQ(b.dots.made(), 1);
	LAPILLI_CHECK(b.said(run).contains("まだつながっていない"));

	const auto collect = b.dots.next();
	LAPILLI_CHECK_EQ(collect.provider, std::string("dots"));
	LAPILLI_CHECK_EQ(collect.project, std::string("p1"));
	LAPILLI_CHECK(collect.stage == federation::TaskStage::Work && !collect.untrusted_input && collect.data_class == federation::TaskDataClass::Internal);
	LAPILLI_CHECK(collect.brief.starts_with("Officina更新の記事の材料を集める\n\nLUDIARS/Officina"));
	LAPILLI_CHECK(collect.brief.ends_with("## 対象\n" + std::string(40, 'a')));
	b.later();
	LAPILLI_CHECK_EQ(b.said(run), std::string("dots が受け取り、進めている"));
	LAPILLI_CHECK_EQ(b.state(run), std::string("collect"));
	LAPILLI_CHECK_EQ(b.dots.result(collect, "変更: 効果音のスキル"), std::string("accepted"));
	LAPILLI_CHECK_EQ(b.dots.result(collect, "変更: 効果音のスキル"), std::string("accepted:duplicate"));	//二度届いても、次の仕事は 1 つ
	b.later();
	b.later();

	const auto write = b.dots.next();
	LAPILLI_CHECK(write.brief.starts_with("Officina更新の記事を書く\n\n"));
	LAPILLI_CHECK(write.brief.contains("## 前の返事\n") && write.brief.ends_with("\n\n変更: 効果音のスキル"));
	LAPILLI_CHECK(!write.untrusted_input);	//自分の書いた文が戻るだけ
	LAPILLI_CHECK_EQ(b.dots.result(write, "音は式で鳴らす\n\n# 何が増えた？\n本文", TaskOutcome::Done, "https://example.test/draft"), std::string("accepted"));
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("read"));

	//決める人に、どの返事かを示す。文は台帳にも判断にも写さず、役割のある人が別の口で読む
	const auto asked = surface::decisions_view(*b.bench.runtime, {"owner-1", true}).at("decisions").at(0);
	const auto& shown = asked.at("request").back();
	LAPILLI_CHECK(shown.at("readable").get<bool>());
	LAPILLI_CHECK(!surface::run_view(*b.bench.runtime, run).value().dump().contains("本文"));
	LAPILLI_CHECK_EQ(b.read_reply(run, shown.at("replyOf")), 200);
	LAPILLI_CHECK_EQ(b.reply.at("text").get<std::string>(), std::string("音は式で鳴らす\n\n# 何が増えた？\n本文"));
	LAPILLI_CHECK_EQ(b.reply.at("url").get<std::string>(), std::string("https://example.test/draft"));
	LAPILLI_CHECK_EQ(b.read_reply(run, shown.at("replyOf"), false), 404);
	LAPILLI_CHECK_EQ(b.read_reply("run-other", shown.at("replyOf")), 404);

	b.answer(DecisionChoice::allow);
	LAPILLI_CHECK_EQ(b.state(run), std::string("place"));	//公開は人がする。許可だけでは終わらない
	b.answer(DecisionChoice::allow);
	LAPILLI_CHECK(b.bench.run(run).status == RunStatus::completed);
	LAPILLI_CHECK_EQ(b.dots.made(), 2);
}

LAPILLI_TEST("sending it back starts from the beginning, once per answer") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	for (int i = 0; i < 2; ++i) {
		LAPILLI_CHECK_EQ(b.dots.result(b.dots.next(), "返事"), std::string("accepted"));
		b.later();
		b.later();
	}
	b.answer(DecisionChoice::deny);
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	LAPILLI_CHECK_EQ(b.dots.made(), 2);	//人が決めるまで、頼み直さない
	b.answer(DecisionChoice::allow);
	LAPILLI_CHECK_EQ(b.state(run), std::string("collect"));
	LAPILLI_CHECK_EQ(b.dots.made(), 3);
}

LAPILLI_TEST("closed unless the setting opens it, and nothing leaves outside its range") {
	TaskBench closed([](surface::Config& config, surface::RuntimeDeps&) { config.unattended_tasks = false; });
	LAPILLI_CHECK_EQ(closed.publish().error().code, std::string("unready"));
	TaskBench elsewhere([](surface::Config& config, surface::RuntimeDeps&) { config.task_projects = {"p2"}; });
	LAPILLI_CHECK_EQ(elsewhere.publish().error().code, std::string("unready"));
	LAPILLI_CHECK_THROWS_AS(TaskBench([](surface::Config&, surface::RuntimeDeps& deps) { deps.tasks = nullptr; }), std::runtime_error);	//つなぐ口の無い Cc では開かない

	const auto refused = [](TaskBench& b, const std::string& why) {
		LAPILLI_CHECK(b.publish().has_value());
		const auto run = b.start();
		b.later();
		LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
		const auto kick = b.last_kick(run);
		LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("not-allowed"));
		LAPILLI_CHECK_EQ(kick.at("effect").get<std::string>(), std::string("none"));
		LAPILLI_CHECK(kick.at("agentSummary").get<std::string>().contains(why));
		LAPILLI_CHECK_EQ(b.dots.made(), 0);
	};
	TaskBench other([](surface::Config& config, surface::RuntimeDeps&) { config.task_rules.agents = {"muse"}; });
	refused(other, "設定で開いていない");
	TaskBench stranger([](surface::Config&, surface::RuntimeDeps& deps) { deps.owner = "someone-else"; });
	refused(stranger, "持ち主");

	TaskBench busy([](surface::Config& config, surface::RuntimeDeps&) { config.task_rules.max_per_day = 1; });
	LAPILLI_CHECK(busy.publish().has_value());
	const auto first = busy.start();
	LAPILLI_CHECK_EQ(busy.dots.result(busy.dots.next(), "返事"), std::string("accepted"));
	busy.later();
	busy.later();
	LAPILLI_CHECK_EQ(busy.state(first), std::string("again"));	//2 つ目は、同じ日には頼めない
	LAPILLI_CHECK_EQ(busy.dots.made(), 1);
	busy.now += 25 * kHour;
	busy.answer(DecisionChoice::allow);
	LAPILLI_CHECK_EQ(busy.dots.made(), 2);
}

LAPILLI_TEST("while it waits, the screen says why") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	const auto why = [&](int capacity, const std::function<void(federation::TaskCapabilities&)>& change = {}) {
		b.dots.claim(capacity, change);
		b.later();
		return b.said(run);
	};
	LAPILLI_CHECK(why(1, [](auto& caps) { caps.providers = {"claude"}; }).contains("まだつながっていない"));	//ほかの仕事を受ける Nexus には渡さない
	LAPILLI_CHECK(why(0).contains("空きが無い"));	//受け入れを止めたままでも、つないでおける
	LAPILLI_CHECK(why(1, [](auto& caps) { caps.projects = {"p2"}; }).contains("プロジェクトを受けない"));
	LAPILLI_CHECK(why(1, [](auto& caps) { caps.data_class_max = federation::TaskDataClass::Public; }).contains("区分"));
	b.dots.drop();
	b.later();
	LAPILLI_CHECK(b.said(run).contains("切れている"));
	LAPILLI_CHECK_EQ(b.dots.made(), 1);
	const auto task = b.dots.next();	//つなぎ直して空きを申告すれば、待っていた物が渡る
	LAPILLI_CHECK_EQ(b.dots.result(task, "枠が無い", TaskOutcome::Declined), std::string("accepted"));
	b.later();
	LAPILLI_CHECK(b.said(run).contains("断った"));
	LAPILLI_CHECK(!b.dots.poll());	//断った相手には渡し直さない
	LAPILLI_CHECK_EQ(b.state(run), std::string("collect"));
}

LAPILLI_TEST("nobody took it") {
	for (const bool undelivered : {false, true}) {
		TaskBench b;
		LAPILLI_CHECK(b.publish().has_value());
		if (undelivered) {
			//空きの申告の直後に線が切れ、送れずに戻った物も、だれも始めていない
			b.dots.claim();
			b.dots.cut();
		}
		const auto run = b.start();
		b.later(13 * kHour);
		b.later();
		LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
		const auto kick = b.last_kick(run);
		LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("not-received"));
		LAPILLI_CHECK_EQ(kick.at("effect").get<std::string>(), std::string("none"));
		LAPILLI_CHECK(b.dots.ledger.list().empty());
		LAPILLI_CHECK(!b.dots.poll());	//取り下げた後につながっても、始めさせない
		LAPILLI_CHECK_EQ(b.dots.made(), 1);
	}
}

LAPILLI_TEST("the line breaks after it was handed over: wait, never ask again by itself") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	const auto task = b.dots.next();
	b.later();
	b.dots.drop();
	b.later(10 * 60'000);
	LAPILLI_CHECK(b.dots.ledger.get(task.task_id)->result_unknown);
	LAPILLI_CHECK(b.said(run).contains("途切れた"));
	LAPILLI_CHECK(!b.dots.poll());	//同じ仕事は、もう渡らない
	b.later(13 * kHour);
	LAPILLI_CHECK_EQ(b.state(run), std::string("collect"));	//渡った物は、受け取りの期限では終わらせない
	LAPILLI_CHECK_EQ(b.dots.result(task, "遅れて返した"), std::string("accepted"));	//戻って返せば、そのまま続く
	b.later();
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("write"));

	const auto lost = b.dots.next();
	b.later();
	b.dots.drop();
	b.later(23 * kHour);
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	const auto kick = b.last_kick(run);
	LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("no-reply"));
	LAPILLI_CHECK_EQ(kick.at("effect").get<std::string>(), std::string("committed"));
	LAPILLI_CHECK_EQ(b.dots.made(), 2);
	(void)b.dots.result(lost, "決着の後");	//台帳には残るが、終わった段は動かさない
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
}

LAPILLI_TEST("long work goes on while it keeps reporting") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	const auto task = b.dots.next();
	for (int i = 0; i < 30; ++i) {
		b.later(4 * 60'000);
		b.dots.beat(task);
	}
	LAPILLI_CHECK(b.dots.ledger.get(task.task_id)->state == AssignmentState::Leased);
	LAPILLI_CHECK_EQ(b.dots.result(task, "返事"), std::string("accepted"));
	b.later();
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("write"));
}

LAPILLI_TEST("dots says it could not, or says nothing") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	LAPILLI_CHECK_EQ(b.dots.result(b.dots.next(), "リポジトリを読めない", TaskOutcome::Failed), std::string("accepted"));
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("again"));
	const auto kick = b.last_kick(run);
	LAPILLI_CHECK_EQ(kick.at("error").get<std::string>(), std::string("task-failed"));
	LAPILLI_CHECK_EQ(b.read_reply(run, kick.at("replyOf")), 200);	//できなかった訳も読める
	LAPILLI_CHECK_EQ(b.reply.at("text").get<std::string>(), std::string("リポジトリを読めない"));
	LAPILLI_CHECK(!b.reply.at("done").get<bool>());

	TaskBench blank;
	LAPILLI_CHECK(blank.publish().has_value());
	const auto other = blank.start();
	LAPILLI_CHECK_EQ(blank.dots.result(blank.dots.next(), " \n"), std::string("accepted"));
	blank.later();
	LAPILLI_CHECK_EQ(blank.last_kick(other).at("error").get<std::string>(), std::string("task-failed"));	//空の返事を、次へ渡さない
}

LAPILLI_TEST("the longest task, item and reply still fit in one brief") {
	TaskBench b;
	const std::string title(200, 't'), body(3500, 'b'), item(96, 'i');
	LAPILLI_CHECK(b.publish([&](Json& definition) { definition["texts"]["write"] = title + "\n" + body; }).has_value());
	StartRequest request;
	request.project = "p1";
	request.flow = b.uid;
	request.flow_digest = b.digest;
	request.start_key = "long";
	request.person = {"owner-1", true};
	request.title = "長い";
	request.inputs = {{"since", item}};
	LAPILLI_CHECK(b.bench.runtime->engine().start(request).has_value());
	b.later();
	std::string longest;
	for (int i = 0; i < 4000; ++i) longest += "あ";
	LAPILLI_CHECK_EQ(b.dots.result(b.dots.next(), longest), std::string("accepted"));
	b.later();
	b.later();
	const auto write = b.dots.next();
	LAPILLI_CHECK(write.brief.contains(body) && write.brief.contains(item) && write.brief.ends_with(longest));	//切らない
	LAPILLI_CHECK(lapilli::text::js_length(write.brief) <= federation::kBriefMaxChars);
	LAPILLI_CHECK_THROWS_AS(b.dots.result(write, longest + "あ"), std::runtime_error);	//これより長い結果は、線の上で断られる
}

LAPILLI_TEST("words of one agent go to another only through a dedicated runner") {
	TaskBench b([](surface::Config& config, surface::RuntimeDeps&) { config.task_rules.agents = {"dots", "muse"}; });
	LAPILLI_CHECK(b.publish([](Json& definition) { definition["states"][1]["with"]["agent"]["const"] = "muse"; }).has_value());
	const auto run = b.start();
	LAPILLI_CHECK_EQ(b.dots.result(b.dots.next(), "返事"), std::string("accepted"));
	b.later();
	b.later();
	LAPILLI_CHECK_EQ(b.state(run), std::string("write"));
	b.dots.claim(1, [](auto& caps) { caps.providers = {"muse"}; });
	b.later();
	LAPILLI_CHECK(b.said(run).contains("専用ではない"));
}

LAPILLI_TEST("cancelling before and after it was handed over") {
	TaskBench early;
	LAPILLI_CHECK(early.publish().has_value());
	const auto waiting = early.start();
	LAPILLI_CHECK(early.bench.runtime->engine().cancel(waiting, {"owner-1", true}, "requested").has_value());
	early.later();
	early.later();
	LAPILLI_CHECK(early.bench.run(waiting).status == RunStatus::cancelled);
	LAPILLI_CHECK(!early.dots.poll());

	for (const bool lost : {false, true}) {
		TaskBench b;
		LAPILLI_CHECK(b.publish().has_value());
		const auto run = b.start();
		const auto taken = b.dots.next();
		b.later();
		LAPILLI_CHECK(b.bench.runtime->engine().cancel(run, {"owner-1", true}, "requested").has_value());
		b.later();
		LAPILLI_CHECK(b.bench.run(run).status == RunStatus::cancelling);	//もう動いている物は、終わりを待つ
		if (lost) b.later(6 * 60'000);	//返事が途切れていれば、待たずに終える
		else LAPILLI_CHECK_EQ(b.dots.result(taken, "返事"), std::string("accepted"));
		b.later(60000);
		b.later(60000);
		LAPILLI_CHECK(is_terminal(b.bench.run(run).status));
		LAPILLI_CHECK_EQ(b.dots.made(), 1);
	}
}

LAPILLI_TEST("falling between the two tables does not ask twice") {
	TaskBench b;
	LAPILLI_CHECK(b.publish().has_value());
	const auto run = b.start();
	//台帳に積んだ後、その ID を控える前に落ちた形に戻す
	auto db = lapilli::sqlite::Database::open(b.bench.dir.file("ana.db"), {});
	db.exec("UPDATE ana_agent_tasks SET task = NULL, mark = '', status = 'accepted'");
	b.later(60000);
	b.later(60000);
	LAPILLI_CHECK_EQ(b.dots.made(), 1);
	LAPILLI_CHECK_EQ(b.dots.ledger.list().size(), std::size_t{1});
	db.exec("UPDATE ana_agent_tasks SET task = NULL, mark = '', status = 'accepted'");
	LAPILLI_CHECK(b.bench.runtime->engine().cancel(run, {"owner-1", true}, "requested").has_value());	//積んであった物を見つけて外す
	b.later(60000);
	b.later(60000);
	LAPILLI_CHECK(b.dots.ledger.list().empty());
}

LAPILLI_TEST("what the screen says of a step that cannot be asked") {
	TaskBench b([](surface::Config& config, surface::RuntimeDeps&) { config.task_rules.agents = {"muse"}; });
	LAPILLI_CHECK(b.publish().has_value());
	const auto steps = [&] {
		lapilli::http::ServerRequest request;
		request.method = "GET";
		request.path = "/v1/ana/workflows";
		return lapilli::json::parse(surface::handle(*b.bench.runtime, {config::Mode::solo, "owner-1"}, request, {}).body).at("workflows").at(0);
	}();
	LAPILLI_CHECK_EQ(steps.at("notices").size(), std::size_t{2});
	LAPILLI_CHECK_EQ(steps.at("steps").at(0).at("agent").get<std::string>(), std::string("dots"));
	LAPILLI_CHECK_EQ(steps.at("steps").at(2).at("role").get<std::string>(), std::string("reviewer"));
	LAPILLI_CHECK_EQ(agent_task_problem("題\n" + std::string(3500, 'x')), std::string());
	LAPILLI_CHECK(agent_task_problem("題\n" + std::string(3501, 'x')).contains("3501"));
	LAPILLI_CHECK(!agent_task_problem(std::string(201, 'x')).empty());
	LAPILLI_CHECK(!agent_task_problem(" \n ").empty());
}
