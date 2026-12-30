// Domain: team-discussion-conversation
// チームの議論: Notion・添付・画像の資料と、通しの動き (team_discussion の続き)
#include "ai/desk.hpp"
#include "discussion/notion_reads.hpp"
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
