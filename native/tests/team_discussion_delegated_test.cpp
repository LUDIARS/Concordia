// Domain: team-discussion-conversation
// チームの議論: まとめと返事を環境へ委託したときの進み方 (team_discussion の続き。C++ 版だけ)
#include "discussion/notion_reads.hpp"
#include "team_discussion_kit.hpp"
#include "thinking_support.hpp"

using namespace concordia::test::discussion_kit;
using namespace concordia;
using namespace concordia::discussion;
using concordia::test::TempDb;

namespace {

//委託の口。受ける環境が無い間は、まだ来ていないことにする (app/discussion_runtime の run と同じ)
std::optional<RunResult> ask_nexus(test::FakeNexus& nexus, const std::string& key, const std::string& prompt, const std::optional<Json>& schema) {
	thinking::Work work;
	work.feature = "discussion";
	work.key = key;
	work.prompt = prompt;
	work.schema = schema;
	const auto reply = nexus.ledger->ask(work);
	if (!reply || reply->closed()) return std::nullopt;
	return RunResult{reply->ok(), reply->text};
}

} // namespace

LAPILLI_TEST("委託したまとめは、チャンネルごとに並べて頼み、環境がつながるまで待つ。上げ直しても同じ範囲で続ける") {
	World world;
	world.discord.now = 1'800'000'000'000;
	test::FakeNexus nexus;
	nexus.now = world.discord.now;
	nexus.open = false;
	nexus.restart();
	const auto say = [&](const std::string& channel, const std::string& content) {
		const auto post = parse_post(Json{{"id", FakeDiscord::flake(world.discord.now, 1)}, {"channel_id", channel}, {"content", content}, {"author", Json{{"id", "300000000000000001"}}}, {"attachments", Json::array()}, {"mentions", Json::array()}, {"type", 0}});
		LAPILLI_CHECK(post && world.collector->collect(*post));
		world.discord.now += 1000;
	};
	std::unique_ptr<Facilitator> worker;
	const auto start = [&] {
		FacilitatorPorts ports;
		ports.owns_team = [](const std::string&) { return true; };
		ports.history_ready = [](const std::string&) { return true; };
		ports.run = [&](const std::string& key, const std::string& prompt, const std::vector<thinking::Image>&) { return ask_nexus(nexus, key, prompt, decision_schema()); };
		ports.deliver = [](const Delivery&) -> std::optional<Receipt> { return std::nullopt; };
		ports.warn = [&](const std::string& message) { world.warnings.push_back(message); };
		ports.now = [&] { return world.discord.now; };
		ports.delegated = true;
		worker = std::make_unique<Facilitator>(*world.store, std::move(ports));
	};
	const auto states = [&] {
		std::string out;
		for (const auto& row : world.store->raw().read([](org::Tx& tx) { return tx.query("SELECT state FROM team_discussion_facilitation ORDER BY channel_id"); })) out += (out.empty() ? "" : ",") + text(row, "state");
		return out;
	};
	start();
	say("200000000000000002", "先のチャンネル");
	say("200000000000000005", "後のチャンネル");
	world.discord.now += 60 * 60'000;
	for (int i = 0; i < 4; ++i) worker->tick();
	LAPILLI_CHECK_EQ(states(), "running,running");
	nexus.open = true;
	worker->tick();
	const auto first = nexus.take().value();
	LAPILLI_CHECK(text(first, "prompt").find("先のチャンネル") != std::string::npos);
	LAPILLI_CHECK_EQ(nexus.answer_text(R"({"has_diff":false,"summary":"","current_summary":""})"), 200);
	worker->tick();
	LAPILLI_CHECK_EQ(states(), "done,running");

	//上げ直す間に次の投稿が来ても、頼んだ範囲の答えを受け取る
	LAPILLI_CHECK(text(nexus.take().value(), "prompt").find("後のチャンネル") != std::string::npos);
	say("200000000000000005", "続きの投稿");
	nexus.restart();
	start();
	worker->tick();
	LAPILLI_CHECK_EQ(states(), "done,running");
	LAPILLI_CHECK_EQ(nexus.answer_text(R"({"has_diff":true,"summary":"差分","current_summary":"全体"})"), 200);
	worker->tick();
	LAPILLI_CHECK(states() == "done,ready" && !nexus.take() && world.warnings.empty());
}

LAPILLI_TEST("委託した返事は、分類・資料・下書きを順に待つ。上げ直した後は済んだ段の次から続け、30 分を過ぎたらやめる") {
	World world;
	world.discord.now = 1'800'000'000'000;
	test::FakeNexus nexus;
	const auto tick = [&](std::int64_t ms) { nexus.now = world.discord.now += ms; };
	tick(0);
	nexus.restart();
	std::vector<std::string> sent;
	std::optional<std::vector<Material>> material;
	std::vector<std::int64_t> waited;
	std::unique_ptr<Answerer> answerer;
	constexpr std::int64_t kGiveUp = 30 * 60'000;
	const auto start = [&] {
		if (answerer) answerer->stop();
		nexus.restart();
		AnswererPorts ports;
		ports.sources_for_team = [](const std::string&) { return std::optional(Sources{"p", {}, {}, false}); };
		ports.read_notion = [&](const MaterialRequest& request) { return waited.push_back(request.waited_ms), material; };
		ports.run = [&](const std::string& key, const std::string& prompt, const std::optional<Json>& schema) { return ask_nexus(nexus, key, prompt, schema); };
		ports.owns_team = [](const std::string&) { return true; };
		ports.warn = [&](const std::string& message) { world.warnings.push_back(message); };
		ports.now = [&] { return world.discord.now; };
		ports.post = [](const std::function<void()>& job) { return job(), true; };
		ports.wake = [] {};
		ports.give_up_ms = kGiveUp;
		ports.cancel = [&](const std::string& key) { nexus.ledger->cancel("discussion", key); };
		world.store->resume_answers(world.discord.now - kGiveUp);
		answerer = std::make_unique<Answerer>(*world.store, std::move(ports));
	};
	const auto receive = [&](const std::string& id, const std::string& content = "質問") {
		answerer->receive({id, "c", "team_a", content, false}, {[](const std::string&) {}, [] { return true; }, [&sent, id](const std::string&) { return sent.push_back(id), "r" + id; }});
	};
	const auto waiting = [&] { return world.store->raw().read([](org::Tx& tx) { return tx.query("SELECT message_id FROM team_discussion_answer_waiting"); }).size(); };
	start();
	receive("1");
	LAPILLI_CHECK(!nexus.take().value().at("schema").is_object());
	nexus.answer_text("human");
	answerer->pump();
	tick(5000);
	answerer->pump();
	LAPILLI_CHECK(waited == std::vector<std::int64_t>({0, 5000}) && waiting() == 1);

	//上げ直した後: 分類はやり直さず、資料から
	start();
	receive("1");
	LAPILLI_CHECK(!nexus.take() && waited.size() == 3);
	material = std::vector<Material>{{"p", "題", "根拠", std::nullopt}};
	answerer->pump();
	LAPILLI_CHECK(nexus.take().value().at("schema").is_object());
	nexus.answer_text(R"({"answer":"答え","excerpts":[{"pageId":"p","text":"根拠"}],"opinion":null,"references":[]})");
	answerer->pump();
	answerer->pump();
	LAPILLI_CHECK(sent == std::vector<std::string>{"1"} && waiting() == 0);
	//返事をした投稿は、上げ直しても受け直さない
	start();
	receive("1");
	LAPILLI_CHECK(!nexus.take() && !answerer->pump());

	//待つ間に書き換えられた投稿には返事をしない
	receive("2");
	start();
	receive("2", "書き換えた質問");
	LAPILLI_CHECK(!answerer->pump() && waiting() == 0 && !nexus.take());

	//30 分は初めに受けた時刻から数える。過ぎたら頼んだ仕事もやめる
	receive("3");
	tick(20 * 60'000);
	start();
	receive("3");
	tick(11 * 60'000);
	answerer->pump();
	LAPILLI_CHECK(!nexus.take() && !answerer->pump() && sent.size() == 1);
	LAPILLI_CHECK_EQ(lapilli::json::stringify(world.warnings), R"(["team discussion Notion reply waiting failed for message 3"])");
	start();
	receive("3");
	LAPILLI_CHECK(!nexus.take() && waiting() == 0);
}

LAPILLI_TEST("環境が読んだ Notion のページは、形を確かめ、Notion の外の URL を貼らない") {
	const auto id = std::string(32, 'a');
	const auto page = [&](const Json& url) { return Json{{"pages", Json::array({Json{{"pageId", id}, {"title", "題"}, {"text", "本文"}, {"url", url}}})}}; };
	const auto url_of = [&](const Json& url) { return parse_pages(page(url)).value().front().url.value(); };
	LAPILLI_CHECK_EQ(url_of("https://www.notion.so/x-" + id), "https://www.notion.so/x-" + id);
	for (const Json& bad : {Json("https://notion.so.example/x"), Json("http://www.notion.so/x"), Json("https://u:p@www.notion.so/x"), Json(nullptr)}) LAPILLI_CHECK_EQ(url_of(bad), "https://www.notion.so/" + id);
	LAPILLI_CHECK(parse_pages(pages_json({}))->empty());
	for (const Json& bad : {Json(nullptr), Json::object(), Json{{"pages", Json::array({1})}}, Json{{"pages", Json::array({Json{{"pageId", "p"}, {"title", ""}, {"text", ""}}})}}}) LAPILLI_CHECK(!parse_pages(bad));
}
