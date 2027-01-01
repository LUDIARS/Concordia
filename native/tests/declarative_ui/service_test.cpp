// Domain: declarative-ui
// Cc 自身の画面の口。元の口 (/v1/…) は偽物で、渡した要求と見え方を見る。
#include "control_cards/card.hpp"
#include "declarative_ui/site.hpp"
#include "http/card_answer_way.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace concordia;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr const char* kHost = "cc.example";

struct World {
	std::int64_t now = 1'798'761'600'000;
	std::vector<std::pair<ServerRequest, http::RequestContext>> seen;
	std::function<ServerResponse(const ServerRequest&)> source = [](const ServerRequest&) { return ServerResponse::json(200, R"({"cards":[{"id":"c1"}]})"); };
	http::SlowLane confirm{1, 4};
	std::atomic<int> through_lane = 0;
	declarative_ui::Site site{{.dispatch = [this](const ServerRequest& request, const http::RequestContext& context) {
								   seen.emplace_back(request, context);
								   return source(request);
							   },
		.lane = [this](const ServerRequest& request) -> http::SlowLane* {
			if (!request.path.starts_with("/v1/confirm/")) return nullptr;
			++through_lane;
			return &confirm;
		},
		.now_ms = [this] { return now; }, .log = {}}};

	~World() { confirm.stop(); }
	static http::RequestContext person(const std::string& user = "u1") {
		http::RequestContext out;
		out.public_side = true;
		out.viewer = {user, true};
		out.web_identity.emplace();
		out.web_identity->user_id = user;
		return out;
	}
	static ServerRequest posted(const std::string& verb, const Json& body) {
		ServerRequest request;
		request.method = "POST";
		request.target = request.path = "/ui/v1/" + verb;
		request.headers = {{"host", kHost}, {"origin", std::string("https://") + kHost}, {"sec-fetch-site", "same-origin"}, {"content-type", "application/json"}, {"cookie", "a=b"}, {"content-length", "9"}};
		request.body = lapilli::json::stringify(body);
		request.remote_address = "127.0.0.1";
		return request;
	}
	std::pair<int, Json> ask(const ServerRequest& request, const http::RequestContext& context = person()) {
		const auto response = site.handle(request, context);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json())};
	}
	std::pair<int, Json> ask(const std::string& verb, const Json& body, const http::RequestContext& context = person()) { return ask(posted(verb, body), context); }
	std::string open(const http::RequestContext& context = person()) { return ask("connect", {{"contract", "cc-front/1"}}, context).second.at("session").get<std::string>(); }
};

Json read(const char* key, const char* op, Json input = Json::object()) { return {{"key", key}, {"op", op}, {"input", std::move(input)}}; }

} // namespace

LAPILLI_TEST("つなぐと、読む・書く・人の操作の一覧が返る") {
	World w;
	const auto [status, hello] = w.ask("connect", {{"contract", "cc-front/1"}, {"page", ""}});
	LAPILLI_CHECK_EQ(status, 200);
	LAPILLI_CHECK_EQ(hello.at("user"), "u1");
	const auto has = [&](const char* list, const char* name) { return std::ranges::find(hello.at(list), Json(name)) != hello.at(list).end(); };
	LAPILLI_CHECK(has("reads", "cards.list") && has("writes", "cards.triage") && has("humans", "cards.answer") && has("humans", "fronts.approve"));
	LAPILLI_CHECK_EQ(w.ask("connect", {{"contract", "cc-front/2"}}).second.at("error"), "contract_not_supported");
}

LAPILLI_TEST("同じオリジンの画面から来た人だけを通し、道具の鍵と AI は断る") {
	World w;
	const Json hello{{"contract", "cc-front/1"}};
	const auto with = [&](const std::function<void(ServerRequest&)>& change, const http::RequestContext& context = World::person()) {
		auto request = World::posted("connect", hello);
		change(request);
		return w.ask(request, context).second.value("error", Json("ok"));
	};
	const auto set = [](ServerRequest& request, const std::string& name, const std::string& value) {
		std::erase_if(request.headers, [&](const auto& header) { return header.first == name; });
		if (!value.empty()) request.headers.emplace_back(name, value);
	};
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "origin", "https://evil.example"); }), "same_origin_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "origin", ""); }), "same_origin_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "origin", "null"); }), "same_origin_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "sec-fetch-site", "cross-site"); }), "same_origin_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "sec-fetch-site", ""); }), "same_origin_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "origin", "http://cc.example"); }), "same_origin_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "content-type", "text/plain"); }), "unsupported_media_type");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "x-concordia-client-token", "k"); }), "human_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { set(r, "x-concordia-assistant-token", "k"); }), "human_only");
	//手元の http の画面。ブラウザは、localhost でない http へは sec-fetch-site を付けない
	http::RequestContext local;
	const auto plain = [&](ServerRequest& r) { set(r, "origin", "http://cc.example"); set(r, "sec-fetch-site", ""); };
	LAPILLI_CHECK_EQ(with(plain, local), "ok");
	LAPILLI_CHECK_EQ(with([&](auto& r) { plain(r); set(r, "origin", "http://evil.example"); }, local), "same_origin_only");
	LAPILLI_CHECK_EQ(with([&](auto& r) { plain(r); set(r, "sec-fetch-site", "cross-site"); }, local), "same_origin_only");
	LAPILLI_CHECK(w.seen.empty());
}

LAPILLI_TEST("読む物は、来た人の見え方のまま元の口へ渡し、変わった物だけを返す") {
	World w;
	const auto session = w.open();
	const Json reads = Json::array({read("cards", "cards.list", {{"state", "open"}})});
	const auto first = w.ask("sync", {{"session", session}, {"reads", reads}}).second.at("results").at(0);
	LAPILLI_CHECK_EQ(first.at("state"), "changed");
	LAPILLI_CHECK_EQ(first.at("data").at("cards").at(0).at("id"), "c1");
	const auto& [request, context] = w.seen.at(0);
	LAPILLI_CHECK_EQ(request.method, "GET");
	LAPILLI_CHECK_EQ(request.target, "/v1/control/cards?state=open");
	LAPILLI_CHECK_EQ(request.query, "state=open");
	LAPILLI_CHECK_EQ(request.header("cookie").value_or(""), "a=b");
	LAPILLI_CHECK(!request.header("content-length") && !request.header("content-type"));
	LAPILLI_CHECK(context.web_identity && context.web_identity->user_id == "u1" && context.viewer.is_admin);
	const auto again = w.ask("sync", {{"session", session}, {"reads", reads}, {"known", {{"cards", first.at("mark")}}}}).second.at("results").at(0);
	LAPILLI_CHECK_EQ(again.at("state"), "same");
	LAPILLI_CHECK(!again.contains("data"));
}

LAPILLI_TEST("読めない物があっても、ほかの物は返る。文の断りは message に移す") {
	World w;
	w.source = [](const ServerRequest& request) {
		if (request.path == "/v1/loops") return ServerResponse::json(403, R"({"error":"管理者のみ読めます。"})");
		if (request.path == "/v1/monitor") throw std::runtime_error("down");
		if (request.path == "/v1/event-feed") return ServerResponse::json(200, "\"" + std::string(300 * 1024, 'x') + "\"");
		return ServerResponse::json(200, "{}");
	};
	const auto results = w.ask("sync", {{"session", w.open()}, {"reads", Json::array({read("a", "loops.list"), read("b", "sessions.list"), read("c", "events.list"), read("d", "cards.list")})}}).second.at("results");
	LAPILLI_CHECK_EQ(results.at(0).at("error"), "refused");
	LAPILLI_CHECK_EQ(results.at(0).at("message"), "管理者のみ読めます。");
	LAPILLI_CHECK_EQ(results.at(0).at("status"), 403);
	LAPILLI_CHECK_EQ(results.at(1).at("error"), "read_failed");
	LAPILLI_CHECK_EQ(results.at(2).at("error"), "answer_too_large");
	LAPILLI_CHECK_EQ(results.at(3).at("state"), "changed");
}

LAPILLI_TEST("読む口で、書く操作・無い操作・形の違う入力は通さない") {
	World w;
	const auto session = w.open();
	const auto error = [&](Json reads) { return w.ask("sync", {{"session", session}, {"reads", std::move(reads)}}).second.at("error"); };
	LAPILLI_CHECK_EQ(error(Json::array({read("a", "cards.answer")})), "operation_not_listed");
	LAPILLI_CHECK_EQ(error(Json::array({read("a", "cards.nothing")})), "operation_not_listed");
	LAPILLI_CHECK_EQ(error(Json::array({read("a", "cards.list", {{"state", "bogus"}})})), "invalid_body");
	LAPILLI_CHECK_EQ(error(Json::array()), "invalid_body");
	LAPILLI_CHECK_EQ(error(Json(13, read("a", "cards.list"))), "invalid_body");
	LAPILLI_CHECK(w.seen.empty());
	//表に無い名前の入力は、元の口へ渡さない
	w.ask("sync", {{"session", session}, {"reads", Json::array({read("a", "cards.list", {{"extra", 1}})})}});
	LAPILLI_CHECK_EQ(w.seen.at(0).first.target, "/v1/control/cards");
}

LAPILLI_TEST("人の操作も行え、同じ requestId は 1 回しか行わない") {
	World w;
	w.source = [](const ServerRequest&) { return ServerResponse::json(201, R"({"ok":true})"); };
	const auto session = w.open();
	const Json ask{{"session", session}, {"requestId", "r-1"}, {"op", "cards.answer"}, {"input", {{"id", "c/1"}, {"answer", "よい"}}}};
	LAPILLI_CHECK_EQ(w.ask("act", ask).first, 201);
	LAPILLI_CHECK_EQ(w.seen.at(0).first.target, "/v1/control/cards/c%2F1/answer");
	LAPILLI_CHECK_EQ(w.seen.at(0).first.body, R"({"answer":"よい"})");
	LAPILLI_CHECK_EQ(w.seen.at(0).first.header("content-type").value_or(""), "application/json");
	LAPILLI_CHECK_EQ(w.seen.at(0).first.header("origin").value_or(""), "https://cc.example");	//元の口の確かめが、そのまま効く
	const auto again = w.ask("act", ask);
	LAPILLI_CHECK_EQ(again.first, 201);
	LAPILLI_CHECK_EQ(again.second.at("repeated"), true);
	LAPILLI_CHECK_EQ(w.seen.size(), 1U);
	auto other = ask;
	other["input"]["answer"] = "だめ";
	LAPILLI_CHECK_EQ(w.ask("act", other).second.at("error"), "request_id_reused");
	//読む操作は行えない。入力が足りなければ、元の口へ行く前に断る
	LAPILLI_CHECK_EQ(w.ask("act", {{"session", session}, {"requestId", "r-2"}, {"op", "cards.list"}}).second.at("error"), "operation_not_listed");
	LAPILLI_CHECK_EQ(w.ask("act", {{"session", session}, {"requestId", "r-3"}, {"op", "cards.answer"}, {"input", {{"id", "c1"}}}}).second.at("error"), "invalid_body");
	LAPILLI_CHECK_EQ(w.seen.size(), 1U);
}

LAPILLI_TEST("結果の分からない操作は、同じ requestId では行い直さない") {
	World w;
	w.source = [](const ServerRequest&) -> ServerResponse { throw std::runtime_error("cut"); };
	const Json ask{{"session", w.open()}, {"requestId", "r-1"}, {"op", "cards.done"}, {"input", {{"id", "c1"}}}};
	LAPILLI_CHECK_EQ(w.ask("act", ask).second.at("error"), "unknown");
	LAPILLI_CHECK_EQ(w.ask("act", ask).second.at("error"), "unknown");
	LAPILLI_CHECK_EQ(w.seen.size(), 1U);
}

LAPILLI_TEST("まだ終わっていない操作を、同じ requestId で重ねない") {
	World w;
	const auto session = w.open();
	const Json ask{{"session", session}, {"requestId", "r-1"}, {"op", "cards.done"}, {"input", {{"id", "c1"}}}};
	std::string inner;
	w.source = [&](const ServerRequest&) {
		if (inner.empty()) {
			inner = "asked";
			std::thread([&] { inner = w.ask("act", ask).second.at("error").get<std::string>(); }).join();
		}
		return ServerResponse::json(200, "{}");
	};
	LAPILLI_CHECK_EQ(w.ask("act", ask).first, 200);
	LAPILLI_CHECK_EQ(inner, "in_progress");
}

LAPILLI_TEST("確認の操作は、確認の列を通る") {
	World w;
	w.source = [](const ServerRequest&) { return ServerResponse::json(200, R"({"ok":true})"); };
	LAPILLI_CHECK_EQ(w.ask("act", {{"session", w.open()}, {"requestId", "r-1"}, {"op", "confirms.ok"}, {"input", {{"service", "s1"}}}}).first, 200);
	LAPILLI_CHECK_EQ(w.through_lane.load(), 1);
}

LAPILLI_TEST("接続は、つないだ本人だけが使え、使わなければ終わる。続けて呼び過ぎたら待たせる") {
	World w;
	const auto session = w.open();
	const Json sync{{"session", session}, {"reads", Json::array({read("a", "cards.list")})}};
	LAPILLI_CHECK_EQ(w.ask("sync", sync, World::person("u2")).second.at("error"), "not_connected");
	for (int i = 0; i < 20; ++i) LAPILLI_CHECK_EQ(w.ask("sync", sync).first, 200);
	const auto [status, slow] = w.ask("sync", sync);
	LAPILLI_CHECK_EQ(status, 429);
	LAPILLI_CHECK_EQ(slow.at("retryAfterMs"), 1000);
	w.now += 2'000;
	LAPILLI_CHECK_EQ(w.ask("sync", sync).first, 200);
	LAPILLI_CHECK_EQ(w.ask("close", {{"session", session}}, World::person("u2")).second.at("closed"), false);
	LAPILLI_CHECK_EQ(w.ask("close", {{"session", session}}).second.at("closed"), true);
	LAPILLI_CHECK_EQ(w.ask("sync", sync).second.at("error"), "not_connected");
	const auto next = w.open();
	w.now += 61LL * 60'000;
	LAPILLI_CHECK_EQ(w.ask("sync", {{"session", next}, {"reads", Json::array({read("a", "cards.list")})}}).second.at("error"), "not_connected");
}

LAPILLI_TEST("画面の資源は、スクリプトを同じオリジンに限って配る") {
	World w;
	const auto get = [&](const std::string& path, const char* method = "GET") {
		ServerRequest request;
		request.method = method;
		request.target = request.path = path;
		return w.site.handle(request, {});
	};
	for (const char* path : {"/ui", "/ui/", "/ui/page.js", "/ui/declaration.js", "/ui/screen.js", "/ui/cc-front.js", "/ui/screen.css", "/ui/declarations.json", "/ui/operations.json"}) LAPILLI_CHECK_EQ(get(path).status, 200);
	const auto page = get("/ui");
	const auto policy = lapilli::http::header_value(page.headers, "content-security-policy").value_or("");
	LAPILLI_CHECK(policy.find("script-src 'self'") != std::string::npos && policy.find("unsafe") == std::string::npos);
	LAPILLI_CHECK(page.body.find("<script>") == std::string::npos && page.body.find(" style=") == std::string::npos);
	LAPILLI_CHECK_EQ(get("/ui/other.js").status, 404);
	LAPILLI_CHECK_EQ(get("/ui/v1/sync").status, 405);
	LAPILLI_CHECK_EQ(get("/ui", "POST").status, 405);
	LAPILLI_CHECK(declarative_ui::Site::owns("/ui/x") && !declarative_ui::Site::owns("/uix") && !declarative_ui::Site::owns("/v1/ui"));
}

LAPILLI_TEST("カードに答えられるかは、出所と持ち主で決まる") {
	control_cards::ControlCard card;
	card.source_kind = "nexus-judgment:site-a";
	card.owner_user_id = "u1";
	const auto kind = [&](const hub::Viewer& viewer) { return http::card_answer_way(card, viewer).at("kind").get<std::string>(); };
	LAPILLI_CHECK_EQ(kind({"u1", false}), "text");
	LAPILLI_CHECK_EQ(kind({"u2", true}), "none");	//管理者でも、持ち主でなければ答えられない
	LAPILLI_CHECK_EQ(kind({}), "none");
	card.owner_user_id = "nexus-site:site-a";
	LAPILLI_CHECK_EQ(kind({"nexus-site:site-a", false}), "none");
	card.source_kind = "actio-triage:2027-01-01";
	LAPILLI_CHECK_EQ(kind({"u1", false}), "none");
	LAPILLI_CHECK_EQ(http::card_answer_way(card, {"u1", true}).at("options").size(), 2U);
	card.source_kind = "hub:actio";
	LAPILLI_CHECK_EQ(kind({"u1", true}), "none");
	card.source_kind = "actio-triage:2027-01-01";
	card.state = control_cards::CardState::closed;
	LAPILLI_CHECK_EQ(kind({"u1", true}), "none");
}
