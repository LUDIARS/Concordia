// Domain: team-discussion-conversation
// P9 のチームの議論 (計画の決定 71、P9-11): 決まり・文面・答えの検査・資料の読み取り・手元の検索・判定の進行・返事の進行・口が
// TS 版 (native/parity/tools/team-discussion.mjs) と同じかを見る。AI・Notion・Web・Discord は偽物。
// Notion の REST の守り (親ページの外を読まない)・旗・全体の流れ・環境への委託は C++ 版だけのテストで見る。
#include "ai/desk.hpp"
#include "app/discussion_runtime.hpp"
#include "discussion/notion_reads.hpp"
#include "discussion/link_reader.hpp"
#include "discussion/local_search.hpp"
#include "org/registry.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"
#include "shared/text.hpp"
#include "shared/unicode.hpp"
#include "thinking_support.hpp"

#include <filesystem>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/process.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

using namespace concordia;
using namespace concordia::discussion;
using concordia::knowledge_search::knowledge_terms;
using concordia::knowledge_search::normalize_tag;
using concordia::test::load_fixture;
using concordia::test::same;
using concordia::test::TempDb;

namespace {

const Json& fixture() {
	static const Json kData = load_fixture("team-discussion.json");
	return kData;
}

std::string text(const Json& row, const char* key) { return row.at(key).is_null() ? std::string() : row.at(key).get<std::string>(); }
std::optional<std::string> maybe(const Json& row, const char* key) { return row.at(key).is_null() ? std::nullopt : std::optional(row.at(key).get<std::string>()); }
Json day_json(const Day& day) { return Json{{"date", day.date}, {"start", day.start}, {"end", day.end}}; }

std::vector<Material> materials(const Json& rows) {
	std::vector<Material> out;
	for (const auto& row : rows) out.push_back({text(row, "pageId"), text(row, "title"), text(row, "text"), maybe(row, "url")});
	return out;
}
Json material_json(const std::vector<Material>& pages) {
	Json out = Json::array();
	for (const auto& page : pages) out.push_back(Json{{"pageId", page.page_id}, {"title", page.title}, {"text", page.text}, {"url", page.url ? Json(*page.url) : Json(nullptr)}});
	return out;
}
Json answer_json(const Answer& answer) {
	if (answer.kind == Answer::Kind::reply) return Json{{"kind", "reply"}, {"content", answer.content}};
	return Json{{"kind", answer.kind == Answer::Kind::none ? "none" : "invalid"}};
}
Audience audience_of(const Json& row) { return row.at("audience") == "ai" ? Audience::ai : Audience::human; }

} // namespace

LAPILLI_TEST("日の区切り・まとめの答え・質問の分け方は TS 版と同じ") {
	for (const auto& c : fixture().at("days")) LAPILLI_CHECK(same(day_json(discussion_day(c.at("at"))), c.at("day"), "day"));
	for (const auto& c : fixture().at("recent")) LAPILLI_CHECK_EQ(is_recent_post(c.at("posted"), c.at("now")), c.at("recent").get<bool>());
	for (const auto& c : fixture().at("decisions")) {
		const auto decision = parse_decision(c.at("output"), c.at("completed"));
		Json actual(nullptr);
		if (decision) {
			actual = Json{{"has_diff", decision->has_diff}, {"summary", decision->summary}};
			if (decision->has_diff) actual["current_summary"] = decision->current_summary;
		}
		LAPILLI_CHECK(same(actual, c.at("decision"), "decision " + text(c, "output").substr(0, 80)));
	}
	for (const auto& c : fixture().at("questions")) {
		const auto question = parse_question(c.at("output"), c.at("ok"));
		const Json actual = question.kind == Question::Kind::invalid ? Json(nullptr) : question.kind == Question::Kind::none ? Json("none") : Json(question.audience == Audience::ai ? "ai" : "human");
		LAPILLI_CHECK(same(actual, c.at("question"), "question " + text(c, "output")));
	}
}

LAPILLI_TEST("AI に渡す文は TS 版と 1 字も違わない") {
	const auto material = materials(fixture().at("material"));
	for (const auto& c : fixture().at("prompts")) {
		const auto actual = c.at("kind") == "question" ? question_prompt(c.at("text"), c.at("mentionsBot")) : answer_prompt(c.at("text"), material, audience_of(c));
		LAPILLI_CHECK_EQ(actual, text(c, "prompt"));
	}
	const auto& evaluation = fixture().at("evaluation");
	LAPILLI_CHECK_EQ(evaluation_prompt(evaluation.at("currentSummary"), evaluation.at("posts")), text(evaluation, "prompt"));
}

LAPILLI_TEST("返事の組み立てと引用の検査は TS 版と同じ") {
	const auto material = materials(fixture().at("material"));
	for (const auto& c : fixture().at("replies")) {
		LAPILLI_CHECK(same(answer_json(compose_answer(c.at("output"), material, audience_of(c))), c.at("answer"), "reply " + text(c, "output").substr(0, 200)));
	}
}

LAPILLI_TEST("資料の設定・記事の絞り込み・まとめの節は TS 版と同じ") {
	for (const auto& c : fixture().at("settings")) {
		Json actual = Json::object();
		try {
			const auto sources = sources_for_team(maybe(c, "setting"), c.at("team"));
			actual["value"] = nullptr;
			if (sources) {
				actual["value"] = Json{{"summaryPageId", sources->summary_page_id}, {"rootPageIds", sources->root_page_ids}, {"localNotionRootPageIds", sources->local_notion_root_page_ids},
					{"includeKnowledgeFlow", sources->include_knowledge_flow}};
			}
		} catch (const lapilli::json::JsonError&) {
			actual["error"] = "json";
		} catch (const std::exception& error) {
			actual["error"] = error.what();
		}
		Json expected = c;
		expected.erase("setting");
		expected.erase("team");
		LAPILLI_CHECK(same(actual, expected, "setting " + text(c, "setting")));
	}
	const auto& articles = fixture().at("articles");
	std::vector<FoundArticle> found;
	for (const auto& row : articles.at("articles")) found.push_back({row.at("id"), row.at("title"), row.at("text"), row.at("ancestorIds")});
	LAPILLI_CHECK(same(material_json(accept_articles(found, articles.at("roots"))), articles.at("accepted"), "articles"));
	for (const auto& c : fixture().at("sections")) {
		const auto section = summary_section(c.at("text"));
		LAPILLI_CHECK(same(section && !section->empty() ? Json(*section) : Json(nullptr), c.at("section"), "section " + text(c, "text")));
	}
}

LAPILLI_TEST("投稿の中のリンクと添付の記録は TS 版と同じ") {
	for (const auto& c : fixture().at("links")) {
		Json actual = Json::array();
		for (const auto& link : links_in(c.at("content"))) actual.push_back(Json{{"url", link.url}, {"target", link.target ? Json(*link.target) : Json(nullptr)}});
		LAPILLI_CHECK(same(actual, c.at("links"), "links " + text(c, "content").substr(0, 100)));
	}
	for (const auto& c : fixture().at("recorded")) {
		const auto attachments = recorded_attachments(c.at("json"));
		LAPILLI_CHECK_EQ(attachments.has_value(), !c.at("attachments").is_null());
		if (attachments) LAPILLI_CHECK_EQ(attachments->size(), c.at("attachments").size());
	}
	LAPILLI_CHECK(same(describe_attachments(&fixture().at("described").at("input")), fixture().at("described").at("output"), "described"));
	for (const auto& c : fixture().at("fileNames")) LAPILLI_CHECK_EQ(safe_file_name(text(c, "name")), text(c, "safe"));
	for (const auto& c : fixture().at("cdnUrls")) LAPILLI_CHECK_EQ(is_discord_cdn(c.at("url")), c.at("allowed").get<bool>());
}

LAPILLI_TEST("日本語のホスト名のリンクは、取りに行けない URL として見せる") {
	const auto links = links_in("https://例え.jp/a?b=1 を見て");
	LAPILLI_CHECK(links.size() == 1 && links[0].url == "https://例え.jp/a" && !links[0].target);
}

LAPILLI_TEST("文書の種類と HTML の本文は TS 版と同じ") {
	const std::map<std::string, DocumentType> names = {{"html", DocumentType::html}, {"text", DocumentType::text}, {"pdf", DocumentType::pdf}, {"docx", DocumentType::docx}, {"xlsx", DocumentType::xlsx}, {"pptx", DocumentType::pptx}};
	for (const auto& c : fixture().at("types")) {
		const auto type = document_type(maybe(c, "header"));
		LAPILLI_CHECK(c.at("type").is_null() ? !type : type == names.at(c.at("type")));
	}
	for (const auto& c : fixture().at("html")) {
		Json actual = Json::object();
		try {
			actual["value"] = extract_html(c.at("html"), lapilli::url::parse(c.at("url").get<std::string>()).value());
		} catch (const LinkUnavailable& error) {
			actual["error"] = error.what();
		}
		Json expected = c;
		expected.erase("html");
		expected.erase("url");
		LAPILLI_CHECK(same(actual, expected, "html " + text(c, "html")));
	}
	//閉じていない長い文書も、入力の長さに比例する時間で終わる
	for (const std::string part : {"<p>議事録</p><section data-label=\"", "<nav ", "<br ", "class=\"", "&#1", "<input "}) {
		std::string html;
		while (html.size() < (512u << 10)) html += part;
		const auto started = std::chrono::steady_clock::now();
		try {
			extract_html(html, lapilli::url::parse("https://example.org/").value());
		} catch (const LinkUnavailable&) {
		}
		LAPILLI_CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
	}
}

LAPILLI_TEST("リンクの読み取りは、公開の番地・転送・大きさ・資格の扱いが TS 版と同じ") {
	for (const auto& c : fixture().at("addresses")) LAPILLI_CHECK(same(Json(is_public_address(c.at("address"))), c.at("public"), text(c, "address")));
	for (const auto& c : fixture().at("linkReads")) {
		Json requests = Json::array();
		std::size_t next = 0;
		LinkPorts ports;
		ports.resolve = [&](const std::string& host, std::chrono::milliseconds) -> std::optional<std::vector<std::string>> {
			return c.contains("dns") ? c.at("dns").at(host).get<std::vector<std::string>>() : std::vector<std::string>{"8.8.8.8"};
		};
		ports.request = [&](const lapilli::url::Url& url, const std::string& address, std::chrono::milliseconds, const BodyLimit& limit) {
			requests.push_back(Json::array({url.href(), address}));
			const auto answers = c.value("answers", Json::array());
			if (next >= answers.size() || answers[next].is_string()) throw std::runtime_error("network");
			const auto& answer = answers[next++];
			LinkResponse out;
			out.status = answer.at("status");
			for (const auto& [name, value] : answer.at("headers").items()) out.headers.emplace_back(name, value.get<std::string>());
			const auto allowed = limit(out);
			for (int i = 0; i < answer.value("repeat", 1); ++i) out.body += answer.value("body", std::string());
			out.oversized = allowed > 0 && out.body.size() > allowed;
			return out;
		};
		if (c.contains("maxBytes")) ports.max_bytes = c.at("maxBytes");
		const auto result = read_link(c.at("target"), ports);
		const Json actual = result.read ? Json{{"status", "read"}, {"text", result.text}} : Json{{"status", "unverified"}, {"reason", result.text}};
		LAPILLI_CHECK(same(actual, c.at("result"), "link " + text(c, "target")));
		LAPILLI_CHECK(same(requests, c.at("requests"), "requests " + text(c, "target")));
	}
}

LAPILLI_TEST("名前が時間内に引けなければ、つながずに時間切れとする") {
	LinkPorts ports;
	ports.resolve = [](const std::string&, std::chrono::milliseconds) { return std::optional<std::vector<std::string>>(); };
	ports.request = [](const auto&, const auto&, auto, const auto&) -> LinkResponse { throw std::logic_error("must not connect"); };
	LAPILLI_CHECK_EQ(read_link("https://example.org/", ports).text, "取得時間の上限を超えました");
	//本物の口でも、この機械の中へはつながない
	LAPILLI_CHECK_EQ(read_link("http://127.0.0.1:1/", network_link_ports(nullptr)).text, "取得に対応していない URL です");
	LAPILLI_CHECK_EQ(read_link("http://127.0.0.1/", network_link_ports(nullptr)).text, "公開アドレスへの接続に限定されています");
}

LAPILLI_TEST("手元の検索の語・タグ・順位・文書は TS 版と同じ") {
	for (const auto& c : fixture().at("terms")) LAPILLI_CHECK(same(Json(knowledge_terms(c.at("text"))), c.at("terms"), "terms " + text(c, "text")));
	for (const auto& c : fixture().at("tags")) {
		const auto tag = normalize_tag(c.at("text"));
		LAPILLI_CHECK(same(tag ? Json(*tag) : Json(nullptr), c.at("tag"), "tag " + text(c, "text")));
	}
	std::vector<SearchDoc> docs;
	for (const auto& row : fixture().at("ranking").at("docs")) docs.push_back({row.at("key"), row.at("title"), std::nullopt, row.at("body"), row.at("tags")});
	for (const auto& c : fixture().at("ranking").at("cases")) {
		Json actual = Json::array();
		for (const auto i : rank_documents(c.at("query"), docs, c.at("limit"), c.at("maxBytes"))) actual.push_back(docs[i].key);
		LAPILLI_CHECK(same(actual, c.at("ranked"), "rank " + text(c, "query")));
	}
}

LAPILLI_TEST("Discord に出す文の分け方・見出し・記号の逃がしは TS 版と同じ") {
	for (const auto& c : fixture().at("chunks")) LAPILLI_CHECK(same(Json(chunk_for_discord(c.at("text"), c.at("max"))), c.at("chunks"), "chunk " + text(c, "text")));
	for (const auto& c : fixture().at("embeds")) LAPILLI_CHECK(same(notice_embed("8", "7", c.at("name"), c.at("content"), maybe(c, "day")), c.at("embed"), "embed " + text(c, "name")));
}

namespace {

//期待値の道具の world と同じ Discord。書き込みは順に writes へ残す
struct FakeDiscord {
	std::int64_t now = 0;
	int next_id = 0;
	bool hidden = false;
	Json fail = Json::object();
	Json writes = Json::array();
	std::vector<Json> history;	//新しい順
	std::map<std::string, Json> current;	//読み直したときの投稿

	static std::string flake(std::int64_t at, int n) { return std::to_string(((at - 1420070400000LL) << 22) + n); }
	static lapilli::http::ClientResponse answer(int status, const Json& body) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.body = body.is_null() ? std::string() : lapilli::json::stringify(body);
		return out;
	}
	std::optional<lapilli::http::ClientResponse> failing(const std::string& name) {
		if (!fail.contains(name)) return std::nullopt;
		const auto what = fail.at(name);
		fail.erase(name);
		if (what.is_string()) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "network");
		return answer(what.at("status"), Json{{"message", "x"}, {"code", what.at("code")}});
	}

	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const auto guild = fixture().at("guild").get<std::string>();
		const auto bot = fixture().at("bot").get<std::string>();
		const std::string base = "https://discord.com/api/v10";
		const auto path = request.url.substr(base.size(), request.url.find('?') - base.size());
		const auto parts = lapilli::text::split(path, '/');	//先頭は空
		const auto body = lapilli::json::try_parse(request.body).value_or(Json(nullptr));
		if (path == "/users/@me") return answer(200, Json{{"id", bot}});
		if (path == "/guilds/" + guild) return answer(200, Json{{"id", guild}, {"owner_id", "1"}, {"roles", Json::array({Json{{"id", guild}, {"name", "@everyone"}, {"permissions", hidden ? "1024" : "66560"}}})}});
		if (path == "/guilds/" + guild + "/members/" + bot) return answer(200, Json{{"user", Json{{"id", bot}}}, {"roles", Json::array()}});
		if (parts.size() < 3 || parts[1] != "channels") return answer(404, Json{{"code", 0}});
		const auto channel = parts[2];
		if (parts.size() == 3) {
			if (auto failed = failing("channel:" + channel)) return *failed;
			for (auto row : fixture().at("channels")) {
				if (row.at("id") != channel) continue;
				row["guild_id"] = guild;
				return answer(200, row);
			}
			return answer(404, Json{{"code", 10003}});
		}
		if (parts.size() > 5 && parts[5] == "reactions") {
			if (auto failed = failing("react")) return *failed;
			LAPILLI_CHECK_EQ(parts[6] + "/" + parts[7], "%F0%9F%A4%96/@me");
			writes.push_back(Json{{"op", "react"}, {"channel", channel}, {"message", parts[4]}, {"body", Json{{"emoji", "🤖"}}}});
			return answer(204, nullptr);
		}
		if (request.method == "GET" && parts.size() == 5) {
			if (auto failed = failing("message")) return *failed;
			return current.contains(parts[4]) ? answer(200, current.at(parts[4])) : answer(404, Json{{"code", 10008}});
		}
		if (request.method == "GET") {
			if (auto failed = failing("history")) return *failed;
			Json rows = Json::array();
			for (const auto& message : history) {
				if (message.at("channel") == channel) rows.push_back(message);
			}
			return answer(200, rows);
		}
		if (request.method == "PATCH") {
			if (auto failed = failing("edit")) return *failed;
			writes.push_back(Json{{"op", "edit"}, {"channel", channel}, {"message", parts[4]}, {"body", body}});
			return answer(200, Json{{"id", parts[4]}});
		}
		if (body.contains("message_reference")) {
			if (auto failed = failing("reply")) return *failed;
			writes.push_back(Json{{"op", "reply"}, {"channel", channel}, {"body", body}});
			return answer(200, Json{{"id", flake(now, 900 + ++next_id)}});
		}
		if (auto failed = failing("send")) return *failed;
		writes.push_back(Json{{"op", "send"}, {"channel", channel}, {"body", body}});
		const Json made{{"id", flake(now, 500 + ++next_id)}, {"channel", channel}, {"author", Json{{"id", bot}}}, {"embeds", body.at("embeds")}};
		history.insert(history.begin(), made);
		if (fail.contains("lost")) {
			fail.erase("lost");
			throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::timeout, "lost");
		}
		return answer(200, made);
	}
	std::shared_ptr<const teams::Guild> guild() {
		notify::DiscordRestConfig config;
		config.token = "t";
		return std::make_shared<const teams::Guild>(std::make_shared<const notify::DiscordRest>(config, [this](const auto& request) { return handle(request); }, [](auto) {}), fixture().at("guild").get<std::string>());
	}
};

struct World {
	TempDb files;
	FakeDiscord discord;
	std::unique_ptr<DiscussionStore> store;
	std::shared_ptr<const teams::Guild> guild;
	std::unique_ptr<PostCollector> collector;
	std::atomic<bool> stopping{false};
	Json warnings = Json::array();

	World() {
		auto org_db = files.open();
		org::ensure_schema(org_db);
		for (const auto& sql : fixture().at("seed")) org_db.exec(sql.get<std::string>());
		auto db = files.open();
		ensure_discussion_schema(db);
		guild = discord.guild();
		store = std::make_unique<DiscussionStore>(std::move(db), guild->id());
		collector = std::make_unique<PostCollector>(*store, guild);
	}
	void exec(const std::string& sql) {
		files.open().exec(sql);
	}
	Json rows(const std::string& table) {
		const auto integers = integer_columns();
		return Json(store->raw().read([&](org::Tx& tx) { return tx.query("SELECT * FROM " + table + " ORDER BY 1,2,3,4,5"); }));
	}
	Json take(Json& list) {
		Json out = std::move(list);
		list = Json::array();
		return out;
	}
};

} // namespace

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

std::string hex_id(int n) {
	char out[33];
	std::snprintf(out, sizeof out, "%032x", n);
	return out;
}
std::string dashed(const std::string& id) { return id.substr(0, 8) + "-" + id.substr(8, 4) + "-" + id.substr(12, 4) + "-" + id.substr(16, 4) + "-" + id.substr(20); }
Json rich(const std::string& content) { return Json::array({Json{{"type", "text"}, {"plain_text", content}}}); }
Json block(int id, const std::string& type, const std::string& content, bool children = false) {
	return Json{{"object", "block"}, {"id", dashed(hex_id(id))}, {"type", type}, {type, Json{{"rich_text", rich(content)}}}, {"has_children", children}};
}

//Notion の小さな作業場所。呼ばれた道を順に覚える
struct FakeNotion {
	std::map<std::string, Json> objects;	//"pages/<id>" など
	std::map<std::string, std::vector<Json>> children;	//block の ID → 子
	std::map<std::string, std::vector<Json>> rows;	//data source の ID → 行
	std::vector<Json> hits;	//検索の結果
	std::vector<std::string> calls;
	std::int64_t now = 0;
	int refuse = 0;	//次の何回を 429 にするか
	std::int64_t cost_ms = 0;	//1 回に掛かる時間
	std::vector<std::int64_t> sleeps;

	void page(int id, const std::string& title, const Json& parent) {
		const auto name = hex_id(id);
		objects["pages/" + name] = Json{{"object", "page"}, {"id", dashed(name)}, {"url", "https://www.notion.so/x-" + name}, {"parent", parent},
			{"properties", Json{{"Name", Json{{"type", "title"}, {"title", rich(title)}}}}}};
	}
	NotionReader reader() {
		NotionDeps deps;
		deps.token = "secret-token";
		deps.now_ms = [this] { return now; };
		deps.sleep = [this](std::chrono::milliseconds time) {
			sleeps.push_back(time.count());
			now += time.count();
		};
		deps.fetch = [this](const lapilli::http::ClientRequest& request) { return handle(request); };
		return NotionReader(std::move(deps));
	}
	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const std::string base = "https://api.notion.com/v1/";
		LAPILLI_CHECK(request.url.starts_with(base) && request.redirect == lapilli::http::RedirectMode::error);
		LAPILLI_CHECK_EQ(request.headers.at(0).second, "Bearer secret-token");
		const auto path = request.url.substr(base.size(), request.url.find('?') - base.size());
		calls.push_back(path);
		now += cost_ms;
		if (refuse > 0) {
			--refuse;
			auto out = FakeDiscord::answer(429, Json::object());
			out.headers.emplace_back("retry-after", "2");
			return out;
		}
		const auto list = [](const std::vector<Json>& items) { return FakeDiscord::answer(200, Json{{"object", "list"}, {"results", items}, {"has_more", false}, {"next_cursor", nullptr}}); };
		if (path == "search") return list(hits);
		if (path.starts_with("blocks/") && path.ends_with("/children")) {
			const auto id = path.substr(7, 32);
			//2 件ずつに分けて返す
			const auto& items = children[id];
			const auto at = request.url.find("start_cursor=");
			const std::size_t from = at == std::string::npos ? 0 : static_cast<std::size_t>(shared::require_integer<int>(request.url.substr(at + 13, request.url.find('&', at) - at - 13)));
			const auto to = std::min(from + 2, items.size());
			return FakeDiscord::answer(200, Json{{"results", std::vector<Json>(items.begin() + static_cast<std::ptrdiff_t>(from), items.begin() + static_cast<std::ptrdiff_t>(to))}, {"has_more", to < items.size()},
				{"next_cursor", to < items.size() ? Json(std::to_string(to)) : Json(nullptr)}});
		}
		if (path.starts_with("data_sources/") && path.ends_with("/query")) return list(rows[path.substr(13, 32)]);
		const auto found = objects.find(path);
		return found == objects.end() ? FakeDiscord::answer(404, Json{{"code", "object_not_found"}}) : FakeDiscord::answer(200, found->second);
	}
	bool called(const std::string& path) const { return std::find(calls.begin(), calls.end(), path) != calls.end(); }
};

Json under(const char* key, int id) { return Json{{"type", key}, {key, dashed(hex_id(id))}}; }

//1: まとめのページ、10: 授業のルート (下に子データベース 11、行 13)、90: 指定していない親、91: その子
void fill(FakeNotion& notion) {
	notion.page(1, "チーム", Json{{"type", "workspace"}, {"workspace", true}});
	notion.children[hex_id(1)] = {block(100, "heading_1", "チーム資料"), block(101, "heading_2", "AIまとめ（企画案・提案・仕様）"), block(102, "paragraph", "クリックでコインが増える。"),
		Json{{"id", dashed(hex_id(103))}, {"type", "paragraph"}, {"has_children", false},
			{"paragraph", Json{{"rich_text", Json::array({Json{{"type", "mention"}, {"plain_text", "@山田"}, {"mention", Json{{"type", "user"}}}}, Json{{"type", "text"}, {"plain_text", "が担当"}}})}}}},
		block(104, "heading_2", "別"), block(105, "paragraph", "対象外")};
	notion.page(10, "授業", Json{{"type", "workspace"}, {"workspace", true}});
	notion.children[hex_id(10)] = {Json{{"id", dashed(hex_id(11))}, {"type", "child_database"}, {"has_children", false}, {"child_database", Json{{"title", "授業内容"}}}},
		Json{{"id", dashed(hex_id(14))}, {"type", "child_page"}, {"has_children", true}, {"child_page", Json{{"title", "連絡先"}}}}};
	notion.objects["databases/" + hex_id(11)] = Json{{"object", "database"}, {"title", rich("授業内容")}, {"parent", under("page_id", 10)}, {"data_sources", Json::array({Json{{"id", dashed(hex_id(12))}, {"name", "x"}}})}};
	auto row_parent = under("data_source_id", 12);
	row_parent["database_id"] = dashed(hex_id(11));
	notion.page(13, "メカニクスのはなし", row_parent);
	notion.children[hex_id(13)] = {block(110, "toggle", "拡大再生産とは", true), Json{{"id", dashed(hex_id(111))}, {"type", "synced_block"}, {"has_children", true}, {"synced_block", Json{{"synced_from", Json{{"block_id", dashed(hex_id(92))}}}}}}};
	notion.children[hex_id(110)] = {block(112, "paragraph", "手に入れた資源を使って次の生産を増やす。")};
	notion.children[hex_id(111)] = {block(113, "paragraph", "別の場所の写し")};
	notion.page(14, "連絡先", under("page_id", 10));
	notion.children[hex_id(14)] = {block(120, "paragraph", "電話")};
	notion.rows[hex_id(12)] = {notion.objects["pages/" + hex_id(13)]};
	notion.page(90, "人事", Json{{"type", "workspace"}, {"workspace", true}});
	notion.page(91, "拡大再生産の人事評価", under("page_id", 90));
	notion.children[hex_id(91)] = {block(130, "paragraph", "拡大再生産の秘密")};
	notion.hits = {notion.objects["pages/" + hex_id(91)], notion.objects["pages/" + hex_id(13)]};
}

} // namespace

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

LAPILLI_TEST("Notion はまとめの節と、設定したルートの子孫の記事だけを読む") {
	FakeNotion notion;
	fill(notion);
	auto reader = notion.reader();
	const auto yes = [] { return true; };
	const auto pages = reader.read({hex_id(1), {hex_id(10)}, {}, false}, "拡大再生産について Claude はどう思う？", yes);
	LAPILLI_CHECK_EQ(pages.size(), std::size_t{2});
	//見出しの下だけ。人のメンションは名前を入れない
	LAPILLI_CHECK_EQ(pages[0].text, "クリックでコインが増える。\nが担当");
	LAPILLI_CHECK_EQ(pages[0].title, "チーム");
	LAPILLI_CHECK_EQ(pages[1].page_id, hex_id(13));
	LAPILLI_CHECK_EQ(pages[1].text, "- 拡大再生産とは\n手に入れた資源を使って次の生産を増やす。");
	//指定していない親の下のページは、検索に出ても本文を読まない。別の場所の写しも読まない
	LAPILLI_CHECK(!notion.called("blocks/" + hex_id(91) + "/children") && !notion.called("blocks/" + hex_id(111) + "/children"));
	//要求の間をあける
	LAPILLI_CHECK(!notion.sleeps.empty() && *std::max_element(notion.sleeps.begin(), notion.sleeps.end()) == 334);

	//ルートを指定しなければ、まとめだけ
	notion.calls.clear();
	LAPILLI_CHECK_EQ(reader.read({hex_id(1), {}, {}, false}, "拡大再生産", yes).size(), std::size_t{1});
	LAPILLI_CHECK(!notion.called("search"));
}

LAPILLI_TEST("まとめが子ページにあればそれを読み、無い・2 つある・設定が変わったときは失敗にする") {
	FakeNotion notion;
	notion.page(1, "チーム", Json{{"workspace", true}});
	const auto child = [](int id) { return Json{{"id", dashed(hex_id(id))}, {"type", "child_page"}, {"has_children", true}, {"child_page", Json{{"title", "AI まとめ（企画案・提案・仕様）"}}}}; };
	notion.children[hex_id(1)] = {child(2)};
	notion.page(2, "AI まとめ（企画案・提案・仕様）", under("page_id", 1));
	notion.children[hex_id(2)] = {block(100, "paragraph", "本文")};
	auto reader = notion.reader();
	const auto failure = [&](const Sources& sources, bool eligible = true) {
		try {
			reader.read(sources, "質問", [eligible] { return eligible; });
		} catch (const NotionError& error) {
			LAPILLI_CHECK(std::string(error.what()).find("secret-token") == std::string::npos);
			return std::string(error.what());
		}
		return std::string();
	};
	const auto pages = reader.read({hex_id(1), {}, {}, false}, "質問", [] { return true; });
	LAPILLI_CHECK(pages.size() == 1 && pages[0].page_id == hex_id(2) && pages[0].text == "本文");
	LAPILLI_CHECK_EQ(failure({hex_id(1), {hex_id(10)}, {}, false}, false), "the Notion sources changed");
	notion.children[hex_id(1)] = {child(2), child(3)};
	LAPILLI_CHECK_EQ(failure({hex_id(1), {}, {}, false}), "the Notion summary is unavailable or ambiguous");
	LAPILLI_CHECK_EQ(failure({hex_id(9), {}, {}, false}), "Notion returned HTTP 404");
	//429 は言われた時間だけ待って 1 回だけやり直す
	notion.children[hex_id(1)] = {child(2)};
	notion.refuse = 1;
	notion.sleeps.clear();
	LAPILLI_CHECK_EQ(failure({hex_id(1), {}, {}, false}), "");
	LAPILLI_CHECK(std::find(notion.sleeps.begin(), notion.sleeps.end(), 2000) != notion.sleeps.end());
	notion.refuse = 2;
	LAPILLI_CHECK_EQ(failure({hex_id(1), {}, {}, false}), "Notion returned HTTP 429");
	//45 秒で打ち切る
	notion.cost_ms = 20'000;
	LAPILLI_CHECK_EQ(failure({hex_id(1), {}, {}, false}), "the Notion summary was not read in time");
}

LAPILLI_TEST("問いから検索の語を長い順に選ぶ") {
	LAPILLI_CHECK_EQ(lapilli::json::stringify(Json(search_words("拡大再生産について Claude はＧＤＣのカードゲームとどう違う？", 3))), R"(["Claude","カードゲーム","拡大再生産"])");
	LAPILLI_CHECK(search_words("これはどう？", 3).empty());
}

LAPILLI_TEST("PDF と Office は道具があるときだけ読み、形の違う物は断る") {
	const auto url = lapilli::url::parse("https://example.org/a").value();
	const auto refused = [&](DocumentType type, const std::string& bytes) {
		try {
			extract_text(type, bytes, url, std::chrono::seconds(5), nullptr);
		} catch (const std::exception& error) {
			return std::string(error.what());
		}
		return std::string();
	};
	LAPILLI_CHECK_EQ(refused(DocumentType::docx, "x"), "文書形式を確認できませんでした");
	if (!lapilli::process::find_executable("tika")) LAPILLI_CHECK_EQ(refused(DocumentType::docx, "PK\x03\x04"), "この実行環境に文書の文字抽出ツールがありません");
	const std::string content = "BT /F1 12 Tf 20 20 Td (Plan body) Tj ET";
	const std::string pdf = "%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n"
							"3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>endobj\n4 0 obj<</Length " +
							std::to_string(content.size()) + ">>stream\n" + content + "\nendstream endobj\n5 0 obj<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>endobj\ntrailer<</Root 1 0 R>>\n%%EOF";
	if (lapilli::process::find_executable("pdftotext")) LAPILLI_CHECK_EQ(lapilli::text::js_trim(extract_text(DocumentType::pdf, pdf, url, std::chrono::seconds(10), nullptr)), "Plan body");
	else LAPILLI_CHECK_EQ(refused(DocumentType::pdf, pdf), "この実行環境に文書の文字抽出ツールがありません");
}

namespace {

const std::string kPng = std::string("\x89PNG\r\n\x1a\n", 8) + "data";

struct Attachments {
	World world;
	std::map<std::string, lapilli::http::ClientResponse> files;
	AttachmentDeps deps;
	std::string message_id = FakeDiscord::flake(1'800'000'000'000, 1);
	static constexpr const char* kChannel = "200000000000000002";

	Attachments() {
		deps.guild = world.guild;
		deps.inbox_root = world.files.dir;
		deps.new_uuid = shared::random_uuid;
		deps.fetch = [this](const lapilli::http::ClientRequest& request) {
			LAPILLI_CHECK(request.headers.empty() && request.redirect == lapilli::http::RedirectMode::error && request.address_policy == lapilli::http::AddressPolicy::public_only);
			if (!files.contains(request.url)) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "x");
			if (files.at(request.url).body.size() > request.max_body) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::too_large, "x");
			return files.at(request.url);
		};
	}
	void file(const std::string& name, const std::string& type, const std::string& bytes, int status = 200) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.headers = {{"content-type", type}};
		out.body = bytes;
		files["https://cdn.discordapp.com/" + name] = out;
	}
	void message(const Json& attachments) {
		Json rows = Json::array();
		int n = 0;
		for (const auto& [name, type] : attachments.items()) {
			rows.push_back(Json{{"id", "a" + std::to_string(++n)}, {"filename", name}, {"content_type", type}, {"size", 9}, {"url", "https://cdn.discordapp.com/" + name}});
		}
		world.discord.current[message_id] = Json{{"id", message_id}, {"channel_id", kChannel}, {"attachments", rows}};
	}
	std::map<std::string, ImageRead> read(const std::vector<std::string>& ids, std::chrono::milliseconds timeout = std::chrono::seconds(25)) {
		return read_images(deps, {"team_a", kChannel, kChannel}, message_id, ids, timeout);
	}
};
std::string reason(const std::map<std::string, ImageRead>& images, const std::string& id) { return std::get<std::string>(images.at(id)); }

} // namespace

LAPILLI_TEST("まとめに渡す画像は、中身の形で種類を決め、CDN の外や大きすぎる物を断る") {
	Attachments a;
	a.message(Json{{"plan.jpg", "image/jpeg"}, {"memo.txt", "text/plain"}});
	a.file("plan.jpg", "application/octet-stream", kPng);
	const auto images = a.read({"a1"});
	LAPILLI_CHECK_EQ(std::get<thinking::Image>(images.at("a1")).media_type, "image/png");
	LAPILLI_CHECK_EQ(std::get<thinking::Image>(images.at("a1")).base64, lapilli::crypto::base64_encode(kPng));
	LAPILLI_CHECK(a.read({"a2"}).empty());	//画像でない添付は選ばない
	a.file("plan.jpg", "image/jpeg", "GIF?");
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}), "a1"), "対応していない画像形式です（PNG/JPEG/GIF/WebPのみ）");
	a.file("plan.jpg", "image/jpeg", "", 404);
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}), "a1"), "画像の取得に失敗しました（HTTP 404）");
	a.file("plan.jpg", "image/png", kPng + std::string(3u << 20, 'x'));
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}), "a1"), "画像入力のサイズ上限を超えました");
	a.file("plan.jpg", "image/png", kPng + std::string(20u << 20, 'x'));
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}), "a1"), "画像が大きすぎます（上限20 MiB）");
	a.files.clear();
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}), "a1"), "Discordから画像を取得できませんでした");
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}, std::chrono::milliseconds(0)), "a1"), "画像の取得時間の上限を超えました");
	a.world.discord.current[a.message_id]["attachments"][0]["url"] = "https://evil.example/plan.jpg";
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}), "a1"), "Discord CDN以外の画像URLは受け付けられません");
	a.world.discord.current.clear();
	LAPILLI_CHECK_EQ(reason(a.read({"a1"}), "a1"), "Discord の画像を取得できませんでした");
}

LAPILLI_TEST("添付の口は TS 版と同じ答えを返し、管理者か手元の機械だけに見せる") {
	Attachments a;
	const auto& route = fixture().at("route");
	for (const auto& message : route.at("messages")) {
		const auto post = parse_post(message).value();
		LAPILLI_CHECK(a.world.collector->collect(post).has_value());
		auto fresh = message;
		if (!fresh.at("attachments").empty()) fresh["attachments"][0]["url"] = "https://cdn.discordapp.com/a.png";
		a.world.discord.current[post.id] = fresh;
	}
	a.file("a.png", "image/png", kPng);
	const auto call = [&](const std::string& target, bool with_discord, const std::string& remote = "127.0.0.1", const std::string& method = "GET") {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.target = request.path = "/v1/teams" + target;
		request.remote_address = remote;
		return http::handle_discussion({a.world.store.get(), with_discord ? &a.deps : nullptr}, request, http::RequestContext{});
	};
	std::string first;
	for (const auto& c : route.at("calls")) {
		const auto& result = c.at("result");
		if (!result.is_null() && !result.at("ok").get<bool>()) {
			if (result.at("error") == "discord_api_error") a.world.discord.fail = Json{{"message", Json{{"status", 500}, {"code", 0}}}};
			else a.file("a.png", "image/png", "");
		}
		const auto response = call(c.at("target"), !result.is_null()).value();
		auto body = lapilli::json::parse(response.body);
		if (body.contains("attachments") && !body.at("attachments").empty()) {
			auto& saved = body["attachments"][0];
			LAPILLI_CHECK_EQ(lapilli::fs::read_file_or_throw(saved.at("path").get<std::string>(), 100), kPng);
			LAPILLI_CHECK(std::filesystem::path(saved.at("path").get<std::string>()).generic_string().ends_with("/concordia-team-discussion-attachments/team_a/team_a-" + body.at("message_id").get<std::string>() + "-1.png"));
			first = c.at("target");
			saved["path"] = "<path>";
			saved["url"] = "u";
		}
		LAPILLI_CHECK_EQ(response.status, c.at("status").get<int>());
		LAPILLI_CHECK(same(body, c.at("body"), "route " + text(c, "target")));
	}
	LAPILLI_CHECK_EQ(call(first, true, "203.0.113.5").value().status, 403);
	LAPILLI_CHECK(!call(first, true, "127.0.0.1", "POST") && !call("/team_a", true));
	LAPILLI_CHECK_EQ(http::handle_discussion({}, [&] {
		lapilli::http::ServerRequest request;
		request.method = "GET";
		request.path = "/v1/teams" + first;
		request.remote_address = "127.0.0.1";
		return request;
	}(), http::RequestContext{}).value().status, 503);
	//画像以外の添付も保存し、同じ投稿の保存は上書きしない。途中で失敗したら今回の分を消す
	a.message(Json{{"../x?.txt", "text/plain"}, {"b.bin", ""}});
	a.file("../x?.txt", "text/plain", "one");
	a.file("b.bin", "", "two");
	const auto stored = store_attachments(a.deps, "team_a", Attachments::kChannel, a.message_id);
	LAPILLI_CHECK(stored.error.empty() && stored.attachments.size() == 2 && stored.attachments[0].at("path").get<std::string>().ends_with("-1-x_.txt"));
	a.file("../x?.txt", "text/plain", "changed");
	LAPILLI_CHECK_EQ(lapilli::fs::read_file_or_throw(store_attachments(a.deps, "team_a", Attachments::kChannel, a.message_id).attachments[0].at("path").get<std::string>(), 100), "one");
	std::filesystem::remove_all(std::filesystem::path(stored.attachments[0].at("path").get<std::string>()).parent_path());
	a.files.erase("https://cdn.discordapp.com/b.bin");
	LAPILLI_CHECK_EQ(store_attachments(a.deps, "team_a", Attachments::kChannel, a.message_id).detail, "Discordからファイルを取得できませんでした");
	LAPILLI_CHECK(!std::filesystem::exists(stored.attachments[0].at("path").get<std::string>()));
}

namespace {

//全体の組み立て。Discord・Notion・AI は 1 つの偽物の口で受ける
struct Whole {
	World world;
	FakeNotion notion;
	std::mutex mutex;
	std::vector<std::string> logs;
	std::vector<Json> asked;	//AI への要求
	std::unique_ptr<org::Store> budget_store;
	std::unique_ptr<ai::BudgetStore> budget;
	std::unique_ptr<ai::Caller> caller;
	std::unique_ptr<ai::CallerDesk> desk;
	std::unique_ptr<app::DiscussionRuntime> runtime;

	static Json ai_answer(const std::string& prompt) {
		if (prompt.starts_with("チーム相談の投稿が")) return "human";
		if (prompt.starts_with("チーム相談の問いかけ")) {
			return lapilli::json::stringify(Json{{"answer", "コインが増えます。"}, {"excerpts", Json::array({Json{{"pageId", hex_id(1)}, {"text", "クリックでコインが増える。"}}})}, {"opinion", nullptr}, {"references", Json::array()}});
		}
		return R"({"has_diff":true,"summary":"差分","current_summary":"全体"})";
	}
	explicit Whole(bool facilitate, bool reply, bool with_key = true, bool with_token = true, thinking::Desk* delegate = nullptr) {
		auto db = world.files.open();
		ai::ensure_budget_schema(db);
		budget_store = std::make_unique<org::Store>(std::move(db), ai::budget_integer_columns());
		budget = std::make_unique<ai::BudgetStore>(*budget_store, org::Clock{shared::now_ms, shared::random_uuid});
		for (const char* tier : {"org:anthropic", "self"}) {
			world.exec(std::string("INSERT INTO org_budget_limits(tier_key,day_set,month_set,month_micro_usd,reserve_micro_usd,updated_at) VALUES ('") + tier + "',1,1,1000000000,0,1)");
		}
		ai::Caller::Deps ai_deps;
		if (with_key) ai_deps.api_key = "key";
		ai_deps.now_ms = shared::now_ms;
		ai_deps.fetch = [this](const lapilli::http::ClientRequest& request) {
			const auto body = lapilli::json::parse(request.body);
			const auto prompt = body.at("messages").at(0).at("content").back().at("text").get<std::string>();
			{
				const std::lock_guard lock(mutex);
				asked.push_back(body);
			}
			return FakeDiscord::answer(200, Json{{"model", "claude-sonnet-5-5"}, {"stop_reason", "end_turn"}, {"content", Json::array({Json{{"type", "text"}, {"text", ai_answer(prompt)}}})}, {"usage", Json{{"input_tokens", 1}, {"output_tokens", 1}}}});
		};
		caller = std::make_unique<ai::Caller>(budget.get(), std::move(ai_deps));
		desk = std::make_unique<ai::CallerDesk>(*caller, shared::now_ms);
		fill(notion);
		app::DiscussionRuntimeDeps deps;
		deps.open_db = [this] { return world.files.open(); };
		deps.guild = world.guild;
		deps.facilitate = facilitate;
		deps.reply = reply;
		if (with_token) deps.notion_token = "secret-token";
		deps.desk = delegate ? delegate : desk.get();
		deps.config = [](const std::string&) { return std::optional<std::string>(R"({"team_a":")" + hex_id(1) + R"("})"); };
		deps.fetch = [this](const lapilli::http::ClientRequest& request) { return notion.handle(request); };
		deps.log = [this](const std::string& line) {
			const std::lock_guard lock(mutex);
			logs.push_back(line);
		};
		runtime = std::make_unique<app::DiscussionRuntime>(std::move(deps));
	}
	static Json post(std::int64_t at, int n, const std::string& content) {
		return Json{{"id", FakeDiscord::flake(at, n)}, {"guild_id", fixture().at("guild")}, {"channel_id", Attachments::kChannel}, {"content", content}, {"author", Json{{"id", "300000000000000001"}}}, {"attachments", Json::array()},
			{"mentions", Json::array()}, {"type", 0}};
	}
	bool wait(const std::function<bool()>& done) {
		for (int i = 0; i < 400; ++i) {
			if (done()) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(25));
		}
		return false;
	}
	bool logged(const std::string& part) {
		const std::lock_guard lock(mutex);
		return std::any_of(logs.begin(), logs.end(), [&](const std::string& line) { return line.find(part) != std::string::npos; });
	}
	std::int64_t count(const std::string& sql) {
		auto db = world.files.open();
		auto stmt = db.prepare(sql);
		return stmt.first([](const lapilli::sqlite::Statement& row) { return row.column_int64(0); }).value();
	}
};

} // namespace

LAPILLI_TEST("届いた質問を記録し、Notion の資料から返事を 1 回だけ送る") {
	Whole whole(false, true);
	LAPILLI_CHECK_EQ(whole.runtime->describe(), "team discussion: summary off, reply on");
	const auto message = Whole::post(shared::now_ms(), 1, "クリックの効果を確認してもらえますか");
	whole.world.discord.current[message.at("id").get<std::string>()] = message;
	whole.runtime->start();
	whole.runtime->observe("MESSAGE_CREATE", message);
	whole.runtime->observe("MESSAGE_CREATE", message);
	LAPILLI_CHECK(whole.wait([&] { return whole.count("SELECT count(*) FROM team_discussion_answer_receipts WHERE reply_id IS NOT NULL") == 1; }));
	whole.runtime->stop();
	const auto& writes = whole.world.discord.writes;
	LAPILLI_CHECK_EQ(writes.size(), std::size_t{2});
	LAPILLI_CHECK(writes[0].at("op") == "react" && writes[1].at("op") == "reply" && writes[1].at("body").at("content").get<std::string>().starts_with("コインが増えます。\n\nNotion の該当箇所\nチーム\nクリックでコインが増える。"));
	LAPILLI_CHECK_EQ(whole.asked.size(), std::size_t{2});
	LAPILLI_CHECK(!whole.asked[0].at("output_config").contains("format") && whole.asked[1].at("output_config").contains("format") && whole.asked[0].at("model") == "claude-sonnet-5-5");
	LAPILLI_CHECK_EQ(whole.count("SELECT count(*) FROM team_discussion_messages"), std::int64_t{1});
	//ほかのサーバー・書き換え・Bot の投稿・ナレッジフローへの指示では返事をしない (止めた後なので何も増えない)
	whole.runtime->observe("MESSAGE_CREATE", message);
	LAPILLI_CHECK_EQ(whole.world.discord.writes.size(), std::size_t{2});
}

LAPILLI_TEST("Notion のトークンか API キーが無ければ、理由を記録して Discord へ何も書かない") {
	Whole without_token(false, true, true, false);
	LAPILLI_CHECK(without_token.runtime->describe().find("without Notion: CC_NOTION_TOKEN_TEAM_DISCUSSION is not set") != std::string::npos);
	without_token.runtime->start();
	without_token.runtime->observe("MESSAGE_CREATE", Whole::post(shared::now_ms(), 1, "質問です？"));
	LAPILLI_CHECK(without_token.wait([&] { return without_token.logged("Notion read failed"); }));
	without_token.runtime->stop();
	LAPILLI_CHECK(without_token.logged("Notion を使えません") && without_token.world.discord.writes.empty() && without_token.notion.calls.empty());

	Whole without_key(false, true, false);
	LAPILLI_CHECK(without_key.runtime->describe().find("AI is unavailable (no_key)") != std::string::npos);
	without_key.runtime->start();
	without_key.runtime->observe("MESSAGE_CREATE", Whole::post(shared::now_ms(), 1, "質問です？"));
	LAPILLI_CHECK(without_key.wait([&] { return without_key.logged("classification failed"); }));
	without_key.runtime->stop();
	LAPILLI_CHECK(without_key.logged("API キーが設定されていない") && without_key.world.discord.writes.empty() && without_key.asked.empty());
}

LAPILLI_TEST("委託なら、AI も Notion も管制から呼ばず、環境に考えさせ、読ませて返事をする") {
	test::FakeNexus nexus;
	nexus.open = false;
	Whole whole(false, true, true, true, nexus.ledger.get());
	LAPILLI_CHECK_EQ(whole.runtime->describe(), "team discussion: summary off, reply on; reading, summaries and replies are delegated to Nexus and the workers");
	const auto message = Whole::post(shared::now_ms(), 1, "クリックの効果を確認してもらえますか");
	whole.world.discord.current[message.at("id").get<std::string>()] = message;
	whole.runtime->start();
	whole.runtime->observe("MESSAGE_CREATE", message);
	LAPILLI_CHECK(whole.wait([&] { return whole.logged("つながるのを待っています"); }));
	nexus.open = true;
	std::optional<Json> work;
	LAPILLI_CHECK(whole.wait([&] { return (work = nexus.take()).has_value(); }));
	LAPILLI_CHECK(text(*work, "prompt").starts_with("チーム相談の投稿が"));
	nexus.answer_text("human");
	LAPILLI_CHECK(whole.wait([&] { return (work = nexus.take_read(kReadMaterial)).has_value(); }));
	LAPILLI_CHECK(same(work->at("params"), Json{{"summaryPageId", hex_id(1)}, {"rootPageIds", Json::array()}, {"question", "クリックの効果を確認してもらえますか"}}, "params"));
	nexus.answer_text(lapilli::json::stringify(pages_json({{hex_id(1), "まとめ", "クリックでコインが増える。", std::nullopt}})));
	LAPILLI_CHECK(whole.wait([&] { return (work = nexus.take()).has_value(); }));
	LAPILLI_CHECK(text(*work, "prompt").find("クリックでコインが増える。") != std::string::npos);
	nexus.answer_text(Whole::ai_answer("チーム相談の問いかけ"));
	LAPILLI_CHECK(whole.wait([&] { return whole.count("SELECT count(*) FROM team_discussion_answer_receipts WHERE reply_id IS NOT NULL") == 1; }));
	whole.runtime->stop();
	LAPILLI_CHECK_EQ(whole.world.discord.writes.size(), std::size_t{2});
	LAPILLI_CHECK(whole.world.discord.writes[1].at("body").at("content").get<std::string>().starts_with("コインが増えます。\n\nNotion の該当箇所\nまとめ\nクリックでコインが増える。"));
	LAPILLI_CHECK(whole.asked.empty() && whole.notion.calls.empty());
}

LAPILLI_TEST("環境が Notion を読めなければ、手元の資料が無い限り返事をせず、理由を記録する") {
	test::FakeNexus nexus;
	Whole whole(false, true, true, true, nexus.ledger.get());
	whole.runtime->start();
	whole.runtime->observe("MESSAGE_CREATE", Whole::post(shared::now_ms(), 1, "質問です？"));
	LAPILLI_CHECK(whole.wait([&] { return nexus.take().has_value(); }));
	nexus.answer_text("human");
	LAPILLI_CHECK(whole.wait([&] { return nexus.take_read(kReadMaterial).has_value(); }));
	nexus.answer(Json{{"outcome", "unavailable"}, {"model", ""}, {"usage", nullptr}, {"reason", "no_token"}});
	LAPILLI_CHECK(whole.wait([&] { return whole.logged("Notion read failed"); }));
	whole.runtime->stop();
	LAPILLI_CHECK(whole.logged("Notion を使えません (読める環境がありません)") && whole.world.discord.writes.empty());
}

LAPILLI_TEST("旗が両方とも切なら、投稿を集めず何も動かさない") {
	Whole whole(false, false);
	LAPILLI_CHECK(!whole.runtime->active());
	whole.runtime->start();
	whole.runtime->connected();
	whole.runtime->observe("MESSAGE_CREATE", Whole::post(shared::now_ms(), 1, "質問です？"));
	whole.runtime->stop();
	LAPILLI_CHECK(whole.world.discord.writes.empty() && whole.asked.empty() && whole.count("SELECT count(*) FROM team_discussion_messages") == 0);
	//添付の口は読める
	LAPILLI_CHECK(whole.runtime->routes().store != nullptr && whole.runtime->routes().attachments != nullptr);
}
