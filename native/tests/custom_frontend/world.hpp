// Domain: custom-frontend
// 個人の画面の試験で使う組: 本物の登録簿と口、元の口 (/v1/…) と運営エンジンの偽物。
#pragma once
#include "custom_frontend/runtime.hpp"
#include "settings_support.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/client.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/url.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace concordia::test {

using namespace concordia::custom_frontend;
using lapilli::Json;

inline constexpr std::int64_t kFrontStart = 1798761600000;
inline const std::string kOrigin = "https://my-screen.example";
inline const std::string kBack = kOrigin + "/callback";
inline const std::string kVerifier(64, 'v');
inline const std::string kChallenge = lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw(kVerifier));
inline const std::string kHost = "cc.example";

inline std::uint16_t free_port() {
	lapilli::http::Server probe({}, [](lapilli::http::ServerRequest&&, const lapilli::http::Responder&) {});
	return probe.listen();
}

struct Told {
	int status = 0;
	Json body;
	std::string text;
	lapilli::http::Headers headers;
	[[nodiscard]] std::string header(const std::string& name) const { return lapilli::http::header_value(headers, name).value_or(""); }
};

struct FrontWorld {
	TempDb data;
	std::atomic<std::int64_t> now = kFrontStart;
	std::atomic<int> next_id = 1;
	std::atomic<int> calls = 0;	//元の口が呼ばれた回数
	std::mutex mutex;
	std::vector<std::pair<lapilli::http::ServerRequest, http::RequestContext>> seen;
	lapilli::http::ServerResponse source = lapilli::http::ServerResponse::json(200, R"({"cards":[{"id":"c1"}]})");
	Json checked = {{"startable", true}, {"problems", Json::array()}, {"notices", Json::array()}};
	std::vector<std::pair<std::string, Json>> saved;
	std::function<void()> meanwhile;	//元の口と、下書きの検査が呼ばれた時に、途中で起こす事
	std::uint16_t port = free_port();
	std::string base = "http://127.0.0.1:" + std::to_string(port);
	std::unique_ptr<Runtime> runtime;

	FrontWorld() { open(); }
	void open() {
		runtime.reset();
		WorkflowPort workflows;
		workflows.read = [](const std::string& user, const std::string& uid, const std::string& project) { return Answer{200, Json{{"user", user}, {"uid", uid}, {"project", project}}}; };
		workflows.check = [this](const std::string&, const Json&) {
			if (meanwhile) meanwhile();
			return Answer{200, checked};
		};
		workflows.save = [this](const std::string& user, const Json& draft) {
			saved.emplace_back(user, draft);
			return Answer{200, Json{{"workflow", {{"uid", "wf-1"}}}, {"version", {{"rev", 3}}}}};
		};
		runtime = std::make_unique<Runtime>(data.open(), FrontConfig{.url = *worker_gate::parse_gate_url(base), .port = port},
			Runtime::Parts{.public_host = kHost,
				.dispatch = [this](const lapilli::http::ServerRequest& request, const http::RequestContext& context) {
					++calls;
					if (meanwhile) meanwhile();
					const std::lock_guard lock(mutex);
					seen.emplace_back(request, context);
					return source;
				},
				.workflows = workflows, .clock = {[this] { return now.load(); }, [this] { return std::to_string(next_id++); }}, .log = {}});
	}
	Book& book() { return runtime->book(); }

	App registered(Kind kind, std::vector<std::string> grants = {"cards:read"}, const std::string& owner = "alice", bool shared = false) {
		const bool web = kind != Kind::artifact;
		return book().register_app({.name = "わたしの画面", .kind = kind, .shared = shared, .origin = web ? kOrigin : "", .redirect = web ? kBack : "", .grants = std::move(grants)}, owner).value();
	}
	App approved(Kind kind, std::vector<std::string> grants = {"cards:read"}, const std::string& owner = "alice", bool shared = false) {
		const auto app = registered(kind, std::move(grants), owner, shared);
		LAPILLI_CHECK(book().approve(app.id, "admin"));
		return *book().app(app.id);
	}
	Issued pass(const std::string& client, const std::string& user = "alice") {
		const auto redirect = client == kConnectorClient ? std::string(kConnectorCallback) : kBack;
		return book().redeem(book().new_code({.user = user, .client = client, .redirect = redirect, .challenge = kChallenge}), client, redirect, kVerifier).value();
	}

	Told send(const std::string& method, const std::string& path, const std::string& body, const lapilli::http::Headers& headers) const {
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = base + path;
		request.headers = headers;
		if (method == "POST") request.body = body;
		const auto response = lapilli::http::fetch(request);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json()), response.body, response.headers};
	}
	//ブラウザの画面 (origin あり) か、サーバ側 (origin が空) から
	Told front(const std::string& verb, const std::string& token, const Json& body, const std::string& origin = kOrigin) const {
		lapilli::http::Headers headers{{"content-type", "application/json"}, {"authorization", "Bearer " + token}};
		if (!origin.empty()) headers.emplace_back("origin", origin);
		return send("POST", "/front/v1/" + verb, lapilli::json::stringify(body), headers);
	}
	Told mcp(const std::string& token, const Json& body) const { return send("POST", "/mcp", lapilli::json::stringify(body), {{"content-type", "application/json"}, {"accept", "application/json, text/event-stream"}, {"authorization", "Bearer " + token}}); }
	//道具 1 つ。中の答えと、失敗か
	std::pair<Json, bool> tool(const std::string& token, const std::string& name, const Json& input) const {
		const auto told = mcp(token, Json{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", name}, {"arguments", input}}}});
		LAPILLI_CHECK_EQ(told.status, 200);
		const auto& result = told.body.at("result");
		return {lapilli::json::parse(result.at("content").at(0).at("text").get<std::string>()), result.value("isError", false)};
	}

	static http::RequestContext signed_in(const std::string& user) {
		http::RequestContext context;
		context.public_side = true;
		context.viewer.user_id = user;
		context.viewer.is_admin = true;
		context.web_identity = web_sso::EnterpriseSession{.user_id = user, .project_key = "cc", .organization_id = "org", .organization_role = "owner"};
		return context;
	}
	//Cc の側の画面。本人が同じオリジンから送った形
	Told screen(const std::string& method, const std::string& target, const std::string& body, const http::RequestContext& context, const lapilli::http::Headers& more = {{"origin", "https://cc.example"}, {"sec-fetch-site", "same-origin"}}) const {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.target = target;
		const auto mark = target.find('?');
		request.path = target.substr(0, mark);
		if (mark != std::string::npos) request.query = target.substr(mark + 1);
		request.body = body;
		request.headers = {{"host", kHost}};
		request.headers.insert(request.headers.end(), more.begin(), more.end());
		request.remote_address = "203.0.113.9";
		const auto response = runtime->screens().handle(request, context);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json()), response.body, response.headers};
	}
	Told admin(const std::string& path, const Json& body = Json::object(), const std::string& user = "admin") const { return screen("POST", "/v1/admin/fronts" + path, lapilli::json::stringify(body), signed_in(user)); }
	Json view() const { return screen("GET", "/v1/admin/fronts", "", signed_in("admin")).body; }
};

inline Json connect_ask(const std::string& app) { return {{"contract", "cc-front/1"}, {"app", app}, {"page", "v1"}}; }
inline Json read_cards(const std::string& session, const Json& known = Json::object()) { return {{"session", session}, {"reads", Json::array({Json{{"key", "cards"}, {"op", "cards.list"}}})}, {"known", known}}; }

} // namespace concordia::test
