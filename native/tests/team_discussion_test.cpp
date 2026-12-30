// Domain: team-discussion-conversation
// P9 のチームの議論 (計画の決定 71、P9-11): 決まり・文面・答えの検査・資料の読み取り・手元の検索・判定の進行・返事の進行・口が
// TS 版 (native/parity/tools/team-discussion.mjs) と同じかを見る。AI・Notion・Web・Discord は偽物。
// Notion の REST の守り (親ページの外を読まない)・旗・全体の流れは C++ 版だけのテストで見る。
#include "team_discussion_kit.hpp"

using namespace concordia::test::discussion_kit;
using namespace concordia;
using namespace concordia::discussion;
using concordia::knowledge_search::knowledge_terms;
using concordia::knowledge_search::normalize_tag;
using concordia::test::load_fixture;
using concordia::test::same;
using concordia::test::TempDb;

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
