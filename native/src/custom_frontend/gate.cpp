// Domain: custom-frontend
// @implements SPEC-CC-CUSTOM-FRONTEND-GATE
#include "custom_frontend/gate.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>

namespace concordia::custom_frontend {

using lapilli::http::Responder;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kFront = "/front/v1/";
constexpr std::string_view kClaude = "https://claude.ai";
constexpr std::size_t kMaxLines = 120;
constexpr std::int64_t kStartWithinMs = 15'000;
constexpr std::chrono::milliseconds kLineIdle{90'000};	//画面は 30 秒ごとに {"type":"ping"} を送る
constexpr std::int64_t kTouchEveryMs = 30'000;
constexpr int kNotAllowed = 4003;
constexpr int kBadMessage = 4000;
constexpr int kBusy = 4008;
constexpr std::array<std::string_view, 4> kVerbs = {"connect", "sync", "act", "close"};

ServerResponse json(int status, const Json& body) {
	auto out = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(out.headers, "cache-control", "no-store");
	lapilli::http::set_header(out.headers, "x-content-type-options", "nosniff");
	return out;
}
ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }
ServerResponse told(const Answer& answer) {
	auto out = json(answer.status, answer.body);
	if (answer.status == 429) lapilli::http::set_header(out.headers, "retry-after", std::to_string((answer.body.value("retryAfterMs", 1000) + 999) / 1000));
	return out;
}

std::optional<Json> body_of(const ServerRequest& request) {
	const auto type = lapilli::text::ascii_lower(request.header("content-type").value_or(""));
	if (!type.starts_with("application/json")) return std::nullopt;
	auto body = lapilli::json::try_parse(request.body);
	return body && body->is_object() ? body : std::nullopt;
}
std::string value(const lapilli::url::QueryList& form, const char* name) {
	const auto all = lapilli::url::query_get_all(form, name);
	return all.size() == 1 ? all[0] : std::string();	//重ねて書いた物は、無い物とする
}

std::vector<interfaces::McpTool> tools() {
	using namespace interfaces;
	const auto hints = [](bool reads) { return Json{{"readOnlyHint", reads}, {"destructiveHint", false}, {"idempotentHint", true}, {"openWorldHint", false}}; };
	return {
		{"front_connect", "登録した個人の画面として Cc につなぐ。返る session を、ほかの道具に渡す", {text("contract", 1, 40), text("app", 1, 100), optional(text("page", 0, 60))}, hints(false)},
		{"front_sync", "画面が要る物を 1 回でまとめて読む。known に前の印を渡すと、変わった物だけが返る",
			{text("session", 1, 200), described(json_value("reads"), "[{key, op, input?}]。12 件まで"), optional(described(json_value("known"), "{key: 前に受けた mark}"))}, hints(true)},
		{"front_act", "画面から行える操作を 1 つ行う。同じ requestId は 1 回しか行わない。承認など人の権限が要る操作は無い", {text("session", 1, 200), text("requestId", 1, 100), text("op", 1, 100), optional(json_value("input"))}, hints(false)},
		{"front_close", "接続を終える", {text("session", 1, 200)}, hints(false)},
	};
}

} // namespace

Gate::Gate(Options options, Book& book, Service& service)
	: options_(std::move(options)), book_(book), service_(service), ticker_("front changes", options_.push_every, [this] { tick(); }, options_.log) {}
Gate::~Gate() { stop(); }

std::uint16_t Gate::start() {
	lane_ = std::make_unique<http::SlowLane>(4, 128);
	lapilli::http::ServerOptions server;
	server.port = options_.port;
	server.limits.body_bytes = kMaxBody;
	server.limits.max_connections = 256;
	server.limits.handler_timeout = std::chrono::milliseconds(30'000);
	server.threads = 2;
	server_ = std::make_unique<lapilli::http::Server>(server, [this](ServerRequest&& request, const Responder& responder) { handle(std::move(request), responder); });
	const auto port = server_->listen();
	server_->start();
	ticker_.start();
	return port;
}

void Gate::stop() {
	if (!server_) return;
	ticker_.stop();
	server_->stop();
	server_->wait();
	lane_->stop();
	server_.reset();
	const std::lock_guard lock(mutex_);
	lines_.clear();
}

void Gate::handle(ServerRequest&& request, const Responder& responder) {
	const auto count = [&](std::string_view key) { return std::ranges::count_if(request.headers, [&](const auto& pair) { return lapilli::text::ascii_lower(pair.first) == key; }); };
	if (count("host") != 1 || count("origin") > 1 || count("authorization") > 1 || request.header("host") != std::optional(options_.url.host)) {
		(void)responder.send(error(403, "not_allowed"));
		return;
	}
	const auto origin = request.header("origin").value_or("");
	const auto shared = std::make_shared<ServerRequest>(std::move(request));
	//DB と元の口を読むので、受ける糸では答えない
	const bool queued = lane_->post([this, shared, origin, responder] {
		const bool browser = shared->path.starts_with(kFront) || shared->path == "/oauth/token" || shared->path == "/oauth/revoke";
		//ブラウザから使えるのは、承認された site の発信元だけ
		if (!origin.empty() && (browser ? !book_.open_origin(origin) : shared->path == "/mcp" && origin != kClaude)) {
			(void)responder.send(error(403, "origin_not_allowed"));
			return;
		}
		if (shared->path == "/front/v1/live" && shared->upgrade) {
			open_line(origin, responder);
			return;
		}
		auto response = answer(*shared, origin);
		if (browser && !origin.empty()) {
			lapilli::http::set_header(response.headers, "access-control-allow-origin", origin);
			lapilli::http::set_header(response.headers, "access-control-expose-headers", "retry-after");
			lapilli::http::set_header(response.headers, "vary", "origin");
		}
		(void)responder.send(std::move(response));
	});
	if (!queued) {
		auto response = error(503, "busy");
		lapilli::http::set_header(response.headers, "retry-after", "2");
		(void)responder.send(std::move(response));
	}
}

ServerResponse Gate::answer(const ServerRequest& request, const std::string& origin) {
	const auto& path = request.path;
	try {
		const bool front_path = path.starts_with(kFront);
		if (request.method == "OPTIONS" && !origin.empty() && (front_path || path.starts_with("/oauth/"))) {
			ServerResponse out;
			out.status = 204;
			out.headers = {{"access-control-allow-methods", "GET, POST"}, {"access-control-allow-headers", "authorization, content-type"}, {"access-control-max-age", "600"}};
			return out;
		}
		if (path == "/mcp") return mcp(request);
		if (path == "/oauth/token") return token(request);
		if (path == "/oauth/revoke") return revoke(request);
		if (path == "/.well-known/oauth-protected-resource" || path == "/.well-known/oauth-protected-resource/mcp") {
			if (request.method != "GET") return error(405, "method_not_allowed");
			return json(200, Json{{"resource", options_.url.base + "/mcp"}, {"authorization_servers", Json::array({options_.url.base})}, {"bearer_methods_supported", Json::array({"header"})}, {"resource_name", "Concordia"}});
		}
		if (path == "/.well-known/oauth-authorization-server" || path == "/.well-known/oauth-authorization-server/mcp") {
			if (request.method != "GET") return error(405, "method_not_allowed");
			const auto& base = options_.url.base;
			return json(200, Json{{"issuer", base}, {"authorization_endpoint", options_.authorize_url}, {"token_endpoint", base + "/oauth/token"}, {"revocation_endpoint", base + "/oauth/revoke"}, {"response_types_supported", Json::array({"code"})},
				{"grant_types_supported", Json::array({"authorization_code", "refresh_token"})}, {"code_challenge_methods_supported", Json::array({"S256"})}, {"token_endpoint_auth_methods_supported", Json::array({"none", "client_secret_post"})},
				{"authorization_response_iss_parameter_supported", true}});
		}
		if (!front_path) return error(404, "not_found");
		const auto verb = path.substr(kFront.size());
		if (verb == "meta") return request.method == "GET" ? json(200, Service::meta()) : error(405, "method_not_allowed");
		if (verb == "live") return error(426, "websocket_only");
		if (std::ranges::find(kVerbs, verb) == kVerbs.end()) return error(404, "not_found");
		return front(request, origin, verb);
	} catch (const std::exception& failure) {
		if (options_.log) options_.log(std::string("front: failed: ") + failure.what());
		return error(500, "internal_error");
	}
}

std::optional<Pass> Gate::pass_of(const ServerRequest& request) {
	constexpr std::string_view kScheme = "bearer ";
	const auto header = request.header("authorization").value_or("");
	if (!lapilli::text::ascii_lower(header).starts_with(kScheme)) return std::nullopt;
	return book_.open_pass(std::string_view(header).substr(kScheme.size()));
}

Answer Gate::perform(const std::string& verb, const Caller& caller, const Json& body) {
	if (verb == "connect") return service_.connect(caller, body);
	if (verb == "sync") return service_.sync(caller, body);
	if (verb == "act") return service_.act(caller, body);
	auto out = service_.close(caller, body);
	recheck();
	return out;
}

ServerResponse Gate::front(const ServerRequest& request, const std::string& origin, const std::string& verb) {
	if (request.method != "POST") return error(405, "method_not_allowed");
	const auto pass = pass_of(request);
	if (!pass) {
		auto out = error(401, "unauthorized");
		lapilli::http::set_header(out.headers, "www-authenticate", "Bearer");
		return out;
	}
	//コネクタの資格は、/mcp だけで使える
	if (pass->connector()) return error(403, "wrong_route");
	const auto body = body_of(request);
	if (!body) return error(400, "invalid_body");
	return told(perform(verb, {.pass = *pass, .origin = origin}, *body));
}

ServerResponse Gate::mcp(const ServerRequest& request) {
	const auto pass = pass_of(request);
	if (!pass || !pass->connector()) {
		auto out = error(401, "unauthorized");
		lapilli::http::set_header(out.headers, "www-authenticate", "Bearer resource_metadata=\"" + options_.url.base + "/.well-known/oauth-protected-resource/mcp\"");
		return out;
	}
	if (request.method != "POST") return error(405, "method_not_allowed");
	const auto body = body_of(request);
	if (!body) return json(400, Json{{"jsonrpc", "2.0"}, {"id", nullptr}, {"error", {{"code", -32700}, {"message", "Parse error"}}}});
	static const auto kTools = tools();
	const interfaces::McpService mcp_service{.name = "concordia-fronts", .tools = kTools, .call = [&](const interfaces::McpTool& tool, const Json& input) {
		const auto told = perform(tool.name.substr(std::string_view("front_").size()), {.pass = *pass, .origin = {}}, input);
		const bool good = told.status >= 200 && told.status < 300;
		auto out = told.body;
		if (!good) out["status"] = told.status;
		return interfaces::text_result(lapilli::json::stringify(out), !good);
	}};
	const auto line = interfaces::answer_line(mcp_service, request.body);
	if (!line) {
		ServerResponse out;
		out.status = 202;
		return out;
	}
	auto out = ServerResponse::json(200, *line);
	lapilli::http::set_header(out.headers, "cache-control", "no-store");
	return out;
}

ServerResponse Gate::token(const ServerRequest& request) {
	if (request.method != "POST") return error(405, "method_not_allowed");
	if (!lapilli::text::ascii_lower(request.header("content-type").value_or("")).starts_with("application/x-www-form-urlencoded")) return error(400, "invalid_request");
	const auto form = lapilli::url::parse_query(request.body);
	const auto client = value(form, "client_id");
	if (!book_.client_ok(client, value(form, "client_secret"))) return error(401, "invalid_client");
	const auto grant = value(form, "grant_type");
	std::optional<Issued> issued;
	if (grant == "authorization_code") issued = book_.redeem(value(form, "code"), client, value(form, "redirect_uri"), value(form, "code_verifier"));
	else if (grant == "refresh_token") issued = book_.refresh(value(form, "refresh_token"), client);
	else return error(400, "unsupported_grant_type");
	if (!issued) {
		recheck();	//盗まれた更新だったなら、その資格の知らせも切る
		return error(400, "invalid_grant");
	}
	return json(200, Json{{"access_token", issued->access}, {"token_type", "Bearer"}, {"expires_in", issued->access_ms / 1000}, {"refresh_token", issued->refresh}});
}

ServerResponse Gate::revoke(const ServerRequest& request) {
	if (request.method != "POST") return error(405, "method_not_allowed");
	book_.end_token(value(lapilli::url::parse_query(request.body), "token"));
	recheck();
	return json(200, Json::object());
}

void Gate::open_line(const std::string& origin, const Responder& responder) {
	auto line = std::make_shared<Line>();
	line->origin = origin;
	line->opened_at = options_.now_ms();
	const std::lock_guard lock(mutex_);
	if (lines_.size() >= kMaxLines) {
		(void)responder.send(error(503, "busy"));
		return;
	}
	const auto number = next_line_++;
	lapilli::http::WebSocketEvents events;
	events.on_message = [this, weak = std::weak_ptr(line)](std::string&& message) {
		const auto held = weak.lock();
		if (!held) return;
		const auto body = lapilli::json::try_parse(message);
		const auto type = body && body->is_object() ? body->value("type", Json()) : Json();
		lapilli::http::WebSocket socket;
		{
			//開いた糸が socket を置き終わるのを待つ
			const std::lock_guard placed(mutex_);
			socket = held->socket;
		}
		if (type == "ping") {
			(void)socket.send(R"({"type":"pong"})");
			return;
		}
		if (type != "start") {
			socket.close(kBadMessage, "invalid_message");
			return;
		}
		if (held->busy.exchange(true) || !lane_->post([this, held, message = std::move(message)] { begin(held, message); held->busy = false; })) socket.close(kBusy, "busy");
	};
	events.on_close = [this, number] {
		const std::lock_guard held(mutex_);
		lines_.erase(number);
	};
	lapilli::http::WebSocketOptions options;
	options.limits.max_message_bytes = 32 * 1024;
	options.limits.max_queued_bytes = 2 * (kMaxPush + kMaxAnswer);
	options.limits.idle_timeout = kLineIdle;
	//作業の列から開くので、upgrade が戻る前に最初の文や終わりが来ることがある。どちらも mutex_ を待つ
	lines_[number] = line;
	line->socket = responder.upgrade(options, std::move(events));
	if (!line->socket) lines_.erase(number);
}

void Gate::begin(const std::shared_ptr<Line>& line, const std::string& message) {
	try {
		auto ask = lapilli::json::parse(message);
		const auto access = ask.value("token", Json(""));
		const auto pass = access.is_string() ? book_.open_pass(access.get<std::string>()) : std::nullopt;
		ask.erase("token");
		ask.erase("type");
		if (!pass || pass->connector()) {
			line->socket.close(kNotAllowed, "unauthorized");
			return;
		}
		auto watch = service_.watch({.pass = *pass, .origin = line->origin}, ask);
		if (!watch) {
			auto told = watch.error().body;
			told.update({{"type", "refused"}, {"status", watch.error().status}});
			(void)line->socket.send(lapilli::json::stringify(told));
			line->socket.close(kNotAllowed, "refused");
			return;
		}
		{
			const std::lock_guard lock(line->mutex);
			line->app = watch->app.id;
			line->pass = pass->id;
			line->connection = watch->connection.id;
		}
		line->watch = std::move(*watch);
		(void)line->socket.send(R"({"type":"started"})");
		push(*line);
	} catch (const std::exception&) {
		line->socket.close(kBadMessage, "invalid_message");
	}
}

void Gate::push(Line& line) {
	if (!line.watch) return;
	//許可や承認が後で変わっても、その場で効く。読むのに時間がかかることがあるので、送る前にも確かめる
	const auto ended = [&] {
		if (usable(line)) return false;
		line.socket.close(kNotAllowed, "ended");
		return true;
	};
	if (ended()) return;
	const auto results = service_.changes(*line.watch);
	if (ended()) return;
	if (!results.empty()) (void)line.socket.send(lapilli::json::stringify(Json{{"type", "changes"}, {"results", results}, {"now", options_.now_ms()}}));
	//見せる「最後の通信」のためだけなので、毎回は書かない
	if (options_.now_ms() - line.touched_at < kTouchEveryMs) return;
	line.touched_at = options_.now_ms();
	book_.touch(line.watch->connection.id);
}

bool Gate::usable(Line& line) {
	std::string front;
	std::string pass;
	std::string connection;
	{
		const std::lock_guard lock(line.mutex);
		front = line.app;
		pass = line.pass;
		connection = line.connection;
	}
	if (connection.empty()) return options_.now_ms() - line.opened_at < kStartWithinMs;
	const auto app = book_.app(front);
	return app && app->state == AppState::approved && book_.pass_live(pass) && book_.connection_live(connection);
}

void Gate::recheck() {
	std::vector<std::shared_ptr<Line>> held;
	{
		const std::lock_guard lock(mutex_);
		for (const auto& [number, line] : lines_) held.push_back(line);
	}
	for (const auto& line : held) {
		if (!usable(*line)) line->socket.close(kNotAllowed, "ended");
	}
}

void Gate::tick() {
	recheck();
	std::vector<std::shared_ptr<Line>> held;
	{
		const std::lock_guard lock(mutex_);
		for (const auto& [number, line] : lines_) held.push_back(line);
	}
	for (const auto& line : held) {
		{
			//始まっていない物を busy にすると、ちょうど来た start を断ってしまう
			const std::lock_guard lock(line->mutex);
			if (line->connection.empty()) continue;
		}
		if (line->busy.exchange(true)) continue;	//前の回がまだ読んでいる
		if (!lane_->post([this, line] {
				try {
					push(*line);
				} catch (const std::exception& failure) {
					if (options_.log) options_.log(std::string("front: push failed: ") + failure.what());
				}
				line->busy = false;
			})) line->busy = false;
	}
}

std::set<std::string> Gate::live() {
	std::vector<std::shared_ptr<Line>> held;
	{
		const std::lock_guard lock(mutex_);
		for (const auto& [number, line] : lines_) held.push_back(line);
	}
	std::set<std::string> out;
	for (const auto& line : held) {
		const std::lock_guard lock(line->mutex);
		if (!line->connection.empty()) out.insert(line->connection);
	}
	return out;
}

} // namespace concordia::custom_frontend
