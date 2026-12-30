// Domain: team-discussion-conversation
// チームの議論: 投稿の記録・まとめの判定・質問への返事 (team_discussion の続き)
#include "team_discussion_kit.hpp"
#include "thinking_support.hpp"

using namespace concordia::test::discussion_kit;
using namespace concordia;
using namespace concordia::discussion;
using concordia::knowledge_search::knowledge_terms;
using concordia::knowledge_search::normalize_tag;
using concordia::test::load_fixture;
using concordia::test::same;
using concordia::test::TempDb;

namespace {

//TS 版の手順をなぞる。late なら、頼んだまとめの答えが 1 回遅れて来る
void walk_facilitation(bool late) {
	World world;
	std::string waited;
	Json runs = Json::array();
	Json links = Json::array();
	Json images = Json::array();
	std::vector<Json> script;
	bool ready = true;
	std::unique_ptr<Facilitator> worker;
	const auto owns = [&](const std::string& team_id) { return world.store->owns_team(team_id); };
	const auto clock = [&] { return world.discord.now; };
	NoticeDelivery notices(*world.store, world.guild, owns, clock, &world.stopping);
	const auto start = [&] {
		FacilitatorPorts ports;
		ports.owns_team = owns;
		ports.history_ready = [&](const std::string&) { return ready; };
		ports.run = [&](const std::string& key, const std::string& prompt, const std::vector<thinking::Image>& given) -> std::optional<RunResult> {
			if (late && waited != key) {
				waited = key;
				return std::nullopt;
			}
			LAPILLI_CHECK(!late || waited == key);
			waited.clear();
			runs.push_back(Json{{"prompt", prompt}, {"images", given.size()}});
			if (script.empty()) return RunResult{};
			const auto next = script.front();
			script.erase(script.begin());
			if (next.is_string()) throw std::runtime_error("provider");
			return RunResult{next.at("ok"), next.at("stdout")};
		};
		ports.evidence.read_link = [&](const std::string& target) {
			links.push_back(target);
			return target.find("bad") != std::string::npos ? LinkRead{false, "認証が必要です"} : LinkRead{true, "本文 " + target};
		};
		ports.evidence.read_images = [&](const Scope&, const std::string& post_id, const std::vector<std::string>& ids) {
			images.push_back(Json::array({post_id, ids}));
			std::map<std::string, ImageRead> out;
			for (const auto& id : ids) {
				if (id == "broken") out.emplace(id, std::string("読めない"));
				else if (id != "missing") out.emplace(id, thinking::Image{"image/png", id});
			}
			return out;
		};
		ports.evidence.cached_link = [&](const auto& team, const auto& post, const auto& target) { return world.store->cached_link(team, post, target); };
		ports.evidence.save_link = [&](const auto& team, const auto& post, const auto& target, const auto& value) { return world.store->save_link(team, post, target, value); };
		ports.deliver = [&](const Delivery& job) { return notices.deliver(job); };
		ports.warn = [&](const std::string& message) { world.warnings.push_back(message); };
		ports.now = clock;
		worker = std::make_unique<Facilitator>(*world.store, std::move(ports));
	};
	start();
	Json last = Json::object();
	int index = 0;
	for (const auto& step : fixture().at("facilitation").at("steps")) {
		const auto what = "step " + std::to_string(index++);
		if (step.at("do") == "sql") {
			world.exec(step.at("sql"));
		} else if (step.at("do") == "restart") {
			worker->stop();
			start();
		} else if (step.at("do") == "collect") {
			const auto post = parse_post(step.at("message"));
			LAPILLI_CHECK(same(Json(post && world.collector->collect(*post).has_value()), step.at("collected"), what));
		} else {
			world.discord.now = step.at("now");
			world.discord.fail = step.at("fail");
			world.discord.hidden = step.at("hidden");
			script = step.at("answers").get<std::vector<Json>>();
			ready = step.at("ready");
			worker->tick();
			if (!waited.empty()) worker->tick();	//新しい判定は始めず、同じ仕事の答えを受け取る
			LAPILLI_CHECK(same(world.take(runs), step.at("runs"), what + " runs"));
			LAPILLI_CHECK(same(world.take(world.discord.writes), step.at("writes"), what + " writes"));
			LAPILLI_CHECK(same(world.take(world.warnings), step.at("warnings"), what + " warnings"));
			LAPILLI_CHECK(same(world.take(links), step.at("links"), what + " links"));
			LAPILLI_CHECK(same(world.take(images), step.at("images"), what + " images"));
			for (const auto& [table, rows] : step.at("state").items()) last[table] = rows;
			for (const auto& [table, rows] : last.items()) LAPILLI_CHECK(same(world.rows(table), rows, what + " " + table));
		}
	}
	LAPILLI_CHECK(same(world.rows("team_discussion_messages"), fixture().at("facilitation").at("messages"), "messages"));
	LAPILLI_CHECK(same(world.rows("team_discussion_link_cache"), fixture().at("facilitation").at("links"), "links"));
}

} // namespace

LAPILLI_TEST("投稿の記録・まとめの判定・AI通知 への配達は TS 版と同じ順で同じ物を書く") { walk_facilitation(false); }
LAPILLI_TEST("まとめの答えが遅れて来ても、書く物と順は変わらない") { walk_facilitation(true); }

LAPILLI_TEST("表の形は TS 版の移行を全部当てた後と同じ") {
	World world;
	auto db = world.files.open();
	for (const auto& [table, columns] : fixture().at("tables").items()) {
		Json actual = Json::array();
		auto stmt = db.prepare("PRAGMA table_info(" + table + ")");
		stmt.for_each([&](const lapilli::sqlite::Statement& row) {
			actual.push_back(Json{{"name", row.column_text(1)}, {"type", row.column_text(2)}, {"notnull", row.column_int64(3)}, {"dflt_value", row.column_is_null(4) ? Json(nullptr) : Json(row.column_text(4))}, {"pk", row.column_int64(5)}});
		});
		LAPILLI_CHECK(same(actual, columns, table));
	}
}

namespace {

//手元の検索が読む表 (ほかの機能の物)。要る列だけ
constexpr const char* kKnowledgeTables =
	"CREATE TABLE notion_map_pages(page_id TEXT PRIMARY KEY,root_id TEXT,title TEXT,url TEXT,path TEXT,depth INTEGER,summary TEXT,keywords TEXT,fetched_at INTEGER);"
	"CREATE TABLE chat_knowledge_chunks(source_kind TEXT,doc_key TEXT,doc_type TEXT,seq INTEGER,title TEXT,scope TEXT,body TEXT,fetched_at INTEGER);"
	"CREATE TABLE knowledge_flow_articles(id INTEGER PRIMARY KEY,url TEXT);CREATE TABLE knowledge_flow_documents(article_id INTEGER,kind TEXT,markdown TEXT);"
	"CREATE TABLE knowledge_flow_jobs(article_id INTEGER PRIMARY KEY,request_id TEXT,report TEXT)";

void seed_knowledge(World& world) {
	world.exec(kKnowledgeTables);
	for (const auto& sql : fixture().at("local").at("seed")) world.exec(sql);
}

} // namespace

LAPILLI_TEST("手元の資料は指定したルートとナレッジフローだけから選ぶ") {
	World world;
	const auto& first = fixture().at("local").at("cases").at(0);
	LAPILLI_CHECK(read_local_material(world.store->raw(), first.at("question"), {"", {}, first.at("roots"), true}).empty());	//表がまだ無い
	seed_knowledge(world);
	for (const auto& c : fixture().at("local").at("cases")) {
		const auto pages = read_local_material(world.store->raw(), c.at("question"), {"", {}, c.at("roots"), c.at("flow")});
		LAPILLI_CHECK(same(material_json(pages), c.at("material"), "local " + text(c, "question")));
	}
}

LAPILLI_TEST("質問への返事は、判定・資料・下書き・間隔・読み直し・受領が TS 版と同じ") {
	World world;
	seed_knowledge(world);
	const auto owns = [&](const std::string& team_id) { return world.store->owns_team(team_id); };
	std::optional<std::string> config;
	std::optional<std::string> page;
	std::vector<Json> script;
	Json runs = Json::array();
	AnswererPorts ports;
	ports.sources_for_team = [&](const std::string& team_id) { return sources_for_team(config, team_id); };
	ports.read_notion = [&](const MaterialRequest& request) {
		if (!page) throw NotionError("unavailable");
		const auto& id = request.sources.summary_page_id;
		return std::vector<Material>{{id, "AIまとめ（企画案・提案・仕様）", *page, "https://www.notion.so/" + id}};
	};
	ports.read_local = [&](const Sources& sources, const std::string& question) { return read_local_material(world.store->raw(), question, sources); };
	ports.run = [&](const std::string&, const std::string& prompt, const std::optional<Json>&) {
		runs.push_back(Json{{"prompt", prompt}, {"timeoutMs", 45'000}});
		if (script.empty()) return RunResult{};
		const auto next = script.front();
		script.erase(script.begin());
		if (next.contains("config")) config = next.at("config").get<std::string>();
		return RunResult{next.at("ok"), next.at("stdout")};
	};
	ports.owns_team = owns;
	ports.warn = [&](const std::string& message) { world.warnings.push_back(message); };
	ports.now = [&] { return world.discord.now; };
	ports.post = [](const std::function<void()>& job) {
		job();
		return true;
	};
	ports.wake = [] {};
	Answerer answerer(*world.store, std::move(ports));
	int index = 0;
	for (const auto& step : fixture().at("answers")) {
		const auto what = "answer " + std::to_string(++index);
		world.discord.now = step.at("now");
		world.discord.fail = step.at("fail");
		script = step.at("answers").get<std::vector<Json>>();
		page = maybe(step, "notion");
		config = maybe(step, "config");
		world.discord.current[text(step.at("message"), "id")] = step.at("current");
		const auto post = parse_post(step.at("message")).value();
		const bool recovered = step.at("recovered");
		const auto team = world.collector->owner(post);
		Json error(nullptr);
		if (team && (recovered ? is_recent_post(post.created_at, world.discord.now) : !post.edited_at)) {
			try {
				answerer.receive({post.id, post.channel_id, *team, post.content, post.mentions_bot}, answer_delivery(*world.guild, *world.collector, post, *team, world.stopping));
			} catch (const std::exception&) {
				error = "admission";
			}
		}
		Json delays = Json::array();
		while (const auto wait = answerer.pump()) {
			delays.push_back(wait->count());
			world.discord.now += wait->count();
		}
		LAPILLI_CHECK(same(error, step.at("error"), what + " error"));
		LAPILLI_CHECK(same(delays, step.at("delays"), what + " delays"));
		LAPILLI_CHECK(same(world.take(runs), step.at("runs"), what + " runs"));
		LAPILLI_CHECK(same(world.take(world.discord.writes), step.at("writes"), what + " writes"));
		LAPILLI_CHECK(same(world.take(world.warnings), step.at("warnings"), what + " warnings"));
		LAPILLI_CHECK(same(world.rows("team_discussion_answer_receipts"), step.at("receipts"), what + " receipts"));
	}
}

LAPILLI_TEST("質問の答えを待つ間は送る糸を止めず、同じ仕事を見に行く") {
	World world;
	world.discord.now = 1'800'000'000'000;
	std::vector<std::string> keys;
	std::vector<std::string> sent;
	std::optional<std::string> reply;
	int reads = 0;
	int wakes = 0;
	AnswererPorts ports;
	ports.sources_for_team = [](const std::string&) { return std::optional(Sources{"p", {}, {}, false}); };
	ports.read_notion = [&](const auto&) { return ++reads, std::vector<Material>{{"p", "題", "根拠", std::nullopt}}; };
	ports.run = [&](const std::string& key, const std::string&, const std::optional<Json>&) { return keys.push_back(key), reply ? std::optional(RunResult{true, *reply}) : std::nullopt; };
	ports.owns_team = [](const std::string&) { return true; };
	ports.warn = [&](const std::string& message) { world.warnings.push_back(message); };
	ports.now = [&] { return world.discord.now; };
	ports.post = [](const std::function<void()>& job) { return job(), true; };
	ports.wake = [&] { ++wakes; };
	Answerer answerer(*world.store, std::move(ports));
	answerer.receive({"1", "c", "team_a", "質問", false}, {[](const std::string&) {}, [] { return true; }, [&](const std::string&) { return sent.push_back("1"), "r1"; }});
	LAPILLI_CHECK_EQ(wakes, 1);
	LAPILLI_CHECK_EQ(answerer.pump().value().count(), 1000);
	LAPILLI_CHECK(answerer.pump() && keys == std::vector<std::string>(3, "question:1") && reads == 0);
	LAPILLI_CHECK_EQ(wakes, 1);	//まだの間は起こさない
	reply = "human";
	answerer.pump();	//分類は済み、下書きの答えは形が違うので返事をしない
	LAPILLI_CHECK(keys.back() == "answer:1" && reads == 1 && world.warnings.size() == 1);
	LAPILLI_CHECK(!answerer.pump() && sent.empty());
}

LAPILLI_TEST("先に受けた質問の下書きを待ち、別のチャンネルは待たずに送る") {
	World world;
	world.discord.now = 1'800'000'000'000;
	std::vector<std::function<void()>> jobs;
	std::vector<std::string> sent;
	AnswererPorts ports;
	ports.sources_for_team = [](const std::string&) { return std::optional(Sources{"p", {}, {}, false}); };
	ports.read_notion = [](const auto&) { return std::vector<Material>{{"p", "題", "根拠", std::nullopt}}; };
	ports.run = [](const std::string&, const std::string& prompt, const std::optional<Json>& schema) {
		return RunResult{true, !schema ? prompt.find("雑談") != std::string::npos ? "none" : "human" : R"({"answer":"答え","excerpts":[{"pageId":"p","text":"根拠"}],"opinion":null,"references":[]})"};
	};
	ports.owns_team = [](const std::string&) { return true; };
	ports.warn = [&](const std::string& message) { world.warnings.push_back(message); };
	ports.now = [&] { return world.discord.now; };
	ports.post = [&](std::function<void()> job) {
		if (jobs.size() >= 4) return false;
		jobs.push_back(std::move(job));
		return true;
	};
	ports.wake = [] {};
	Answerer answerer(*world.store, std::move(ports));
	const auto ask = [&](const std::string& id, const std::string& channel, const std::string& content) {
		answerer.receive({id, channel, "team_a", content, false}, {[](const std::string&) {}, [] { return true; }, [&sent, id](const std::string&) {
			sent.push_back(id);
			return "r" + id;
		}});
	};
	ask("1", "c", "先の質問");
	ask("2", "c", "雑談");
	ask("3", "c", "後の質問");
	ask("4", "d", "別の質問");
	ask("5", "c", "積めない質問");
	LAPILLI_CHECK_EQ(lapilli::json::stringify(world.warnings), R"(["team discussion Notion reply admission failed for message 5"])");
	jobs[1]();
	jobs[2]();
	jobs[3]();
	LAPILLI_CHECK(!answerer.pump() && sent == std::vector<std::string>{"4"});
	jobs[0]();
	const auto wait = answerer.pump();
	LAPILLI_CHECK(wait && wait->count() == 60'000 && sent == std::vector<std::string>({"4", "1"}));
	world.discord.now += 60'000;
	LAPILLI_CHECK(!answerer.pump() && sent.back() == "3");
	//止めた後は受け付けず、待っている物も送らない
	jobs.clear();
	ask("6", "c", "質問");
	jobs[0]();
	answerer.stop();
	LAPILLI_CHECK(!answerer.pump() && sent.size() == 3);
	ask("7", "c", "質問");
	LAPILLI_CHECK_EQ(jobs.size(), std::size_t{1});
}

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
