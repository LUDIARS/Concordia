// Domain: service-chain
#include "chain/screen_chains.hpp"

#include "ana/contract/primitives.hpp"
#include "chain/json_bridge.hpp"
#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cmath>
#include <exception>
#include <utility>
#include <vector>

namespace concordia::chain {

using lapilli::Json;
using lapilli::http::Responder;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using portus::ChainError;

namespace {

constexpr std::uint16_t kVersion = 1;
constexpr std::string_view kChains = "/api/chains";
constexpr std::string_view kSocket = "/ws/chains";
constexpr const char* kClientTokenHeader = "x-concordia-client-token";
constexpr std::int64_t kRetainMs = 60LL * 60'000;
constexpr std::size_t kMaxAnswer = 700 * 1024;	//封筒は 1 MiB まで
constexpr const char* kCreate = R"SQL(CREATE TABLE IF NOT EXISTS screen_chains (
    chain       TEXT    NOT NULL,
    call        TEXT    NOT NULL,
    record_json TEXT    NOT NULL,     -- 要求の要約値と状態。答えの中身は書かない
    updated_at  INTEGER NOT NULL,
    PRIMARY KEY (chain, call)
  ))SQL";

portus::ChainOperation declaration_of(const interfaces::SlowOperation& operation) {
	portus::ChainOperation out;
	out.operation = operation.number;
	out.contract_version = kVersion;
	out.root_name = operation.name;
	out.timeout_ms = operation.timeout_ms;
	out.retain_ms = kRetainMs;
	out.durable = true;
	out.status_only = true;
	return out;
}

const interfaces::SlowOperation* operation_of(std::uint16_t number) {
	for (const auto& each : interfaces::slow_operations()) {
		if (each.number == number) return &each;
	}
	return nullptr;
}

ServerResponse to_response(const portus::ChainHttpAnswer& answer) {
	auto out = ServerResponse::json(answer.status, answer.body);
	lapilli::http::set_header(out.headers, "cache-control", "no-store");
	return out;
}
void refuse(const Responder& responder, ChainError error) { responder.send(to_response(portus::chain_http_refusal(error))); }

//チェーンの JSON は整数だけを運ぶ。ほかの数は 10 進の文字列にする
Json carried(const Json& value) {
	if (value.is_number_float()) {
		const auto number = value.get<double>();
		return std::trunc(number) == number && std::abs(number) <= static_cast<double>(ana::kMaxSafeInteger) ? value : Json(lapilli::json::stringify(value));
	}
	if (value.is_number_integer()) return std::abs(value.get<double>()) <= static_cast<double>(ana::kMaxSafeInteger) ? value : Json(lapilli::json::stringify(value));
	if (!value.is_structured()) return value;
	Json out = value.is_array() ? Json::array() : Json::object();
	for (const auto& [key, item] : value.items()) {
		if (value.is_array()) out.push_back(carried(item));
		else out[key] = carried(item);
	}
	return out;
}

//今の口の答え。answer は本文 (JSON でなければ文字列)。大きすぎれば載せない
Json data_of(const ServerResponse& response) {
	Json out{{"status", response.status}};
	if (response.body.size() > kMaxAnswer) out["tooLarge"] = true;
	else if (!response.body.empty()) out["answer"] = carried(lapilli::json::try_parse(response.body).value_or(Json(response.body)));
	return out;
}

bool is_busy(const Json& data) {
	const auto answer = data.find("answer");
	if (answer == data.end() || !answer->is_object()) return false;
	const auto error = answer->find("error");
	return error != answer->end() && *error == Json("busy");
}

void settle(portus::ChainTree& tree, std::int64_t now, const Json& data) {
	const auto& root = tree.call();
	(void)tree.set_data(to_portus(data), now);
	const int status = data["status"].get<int>();
	if (status < 400) (void)tree.finish(root, now, portus::UnitEffect::committed);
	else if (status == 503 && is_busy(data)) (void)tree.fail(root, {.kind = "busy", .retryable = true, .retry_after_ms = std::nullopt}, portus::UnitEffect::none, now);
	else if (status < 500) (void)tree.fail(root, {.kind = "refused", .retryable = false, .retry_after_ms = std::nullopt}, portus::UnitEffect::none, now);
	else (void)tree.fail(root, {.kind = "failed", .retryable = false, .retry_after_ms = std::nullopt}, portus::UnitEffect::unknown, now);
}

//ブラウザなら、自分の画面からだけ。Origin の無い道具は通す
bool from_own_screen(const ServerRequest& request) {
	const auto origin = request.header("origin").value_or("");
	if (origin.empty()) return true;
	const auto host = request.header("host").value_or("");
	const auto url = lapilli::url::parse("http://" + host);
	return url && federation::is_loopback_address(url->bare_hostname() == "localhost" ? "127.0.0.1" : url->bare_hostname()) && origin == "http://" + host;
}

//begin は start_from_screen を呼んだ糸で動く。その間だけ、もとの要求を渡す
thread_local const ServerRequest* starting = nullptr;

} // namespace

void ensure_screen_chains_schema(lapilli::sqlite::Database& db) { db.exec(kCreate); }

struct ScreenChains::Caller {
	std::string subject;
	bool public_side = false;
	std::optional<std::string> set_cookie;

	[[nodiscard]] celeritas::ScreenAnswer answer_to(const Responder& responder) const {
		return [responder, cookie = set_cookie](portus::ChainHttpAnswer&& answer) {
			auto response = to_response(answer);
			if (cookie) response.headers.emplace_back("set-cookie", *cookie);
			responder.send(std::move(response));
		};
	}
};

ScreenChains::ScreenChains(ScreenChainsOptions options, lapilli::sqlite::Database db)
	: options_(std::move(options)), db_(std::move(db)), chains_([this] {
		  celeritas::ChainServiceOptions out;
		  out.save = [this](const portus::ChainRecord& record) { return save(record); };
		  out.forget = [this](const portus::ChainKey& key) { forget(key); };
		  out.log = options_.log;
		  return out;
	  }()) {
	ensure_screen_chains_schema(db_);
	std::vector<celeritas::ChainEntrance> entrances;
	for (const auto& each : interfaces::slow_operations()) {
		celeritas::ChainEntrance entrance;
		entrance.declaration = declaration_of(each);
		entrance.begin = [this](const portus::ChainKey& key, const celeritas::Request&) { begin(key); };
		entrance.open_to = celeritas::OpenTo::Screens;
		entrances.push_back(std::move(entrance));
	}
	(void)chains_.operations(std::move(entrances));	//サービスには開かない
	restore();
}
ScreenChains::~ScreenChains() { stop(); }

void ScreenChains::stop() {
	work_.stop();
	doors_.stop();
}

void ScreenChains::log(const std::string& message) const {
	if (options_.log) options_.log("screen chains: " + message);
}

// ---- 要求の振り分け

lapilli::http::Handler ScreenChains::wrap(lapilli::http::Handler rest) {
	return [this, rest = std::move(rest)](ServerRequest&& request, Responder responder) {
		std::function<void(const ServerRequest&, const Responder&)> act;
		if (request.path == kSocket) act = [this](const ServerRequest& r, const Responder& to) { connect(r, to); };
		else if (http::path_below(request.path, kChains)) act = [this](const ServerRequest& r, const Responder& to) { read_or_cancel(r, to); };
		else if (const auto* operation = interfaces::find_slow_operation(request.method, request.path)) {
			auto body = lapilli::json::try_parse(request.body);
			if (body && body->is_object() && body->contains("ctx")) {
				act = [this, operation, body = std::move(*body)](const ServerRequest& r, const Responder& to) { start(*operation, r, body, to); };
			}
		}
		if (!act) {
			rest(std::move(request), std::move(responder));
			return;
		}
		if (!options_.access->needs_lane(request)) {
			act(request, responder);
			return;
		}
		const auto shared = std::make_shared<ServerRequest>(std::move(request));
		if (!doors_.post([act = std::move(act), shared, responder] { act(*shared, responder); })) refuse(responder, ChainError::busy);
	};
}

std::optional<ScreenChains::Caller> ScreenChains::caller_of(const ServerRequest& request, const Responder& responder) const {
	auto access = options_.access->resolve(request);
	if (access.denied) {
		responder.send(std::move(*access.denied));
		return std::nullopt;
	}
	Caller out;
	out.public_side = access.context.public_side;
	out.set_cookie = std::move(access.set_cookie);
	if (const auto token = request.header(kClientTokenHeader)) {
		//鍵が正しいかは口の側が確かめる。ここでは、同じ鍵の人にだけ続きを見せる
		out.subject = "client:" + lapilli::crypto::sha256_hex(lapilli::text::js_trim(*token));
	} else if (access.context.viewer.user_id) {
		out.subject = "user:" + *access.context.viewer.user_id;
	} else if (out.public_side || http::viewer_rejection(request, access.context)) {
		refuse(responder, ChainError::unauthenticated);
		return std::nullopt;
	}
	return out;
}

void ScreenChains::start(const interfaces::SlowOperation& operation, const ServerRequest& request, const Json& body, const Responder& responder) {
	const auto caller = caller_of(request, responder);
	if (!caller) return;
	if (operation.needs_admin && !request.header(kClientTokenHeader)) {
		const auto actor = options_.access->admin_actor(request);
		if (actor != web_sso::AdminActor::Allowed) return refuse(responder, actor == web_sso::AdminActor::Missing ? ChainError::unauthenticated : ChainError::forbidden);
	}
	auto inner = request;
	auto fields = body;
	fields.erase("ctx");
	inner.body = fields.empty() ? std::string() : lapilli::json::stringify(fields);
	//同じ要求かどうかは、道と本文の全部で比べる
	const Json asked{{"ctx", body["ctx"]}, {"target", request.target}, {"body", inner.body}};
	starting = &inner;
	chains_.start_from_screen(operation.number, lapilli::json::stringify(asked), caller->subject, caller->answer_to(responder));
	starting = nullptr;
}

void ScreenChains::read_or_cancel(const ServerRequest& request, const Responder& responder) {
	const auto parts = http::path_segments(http::path_below(request.path, kChains).value_or(""));
	const bool cancels = parts.size() == 3 && parts[2] == "cancel";
	if (parts.size() != 2 && !cancels) {
		responder.send(http::error_response(404, "not_found"));
		return;
	}
	if (request.method != (cancels ? "POST" : "GET")) {
		responder.send(http::error_response(405, "method_not_allowed"));
		return;
	}
	const auto caller = caller_of(request, responder);
	if (!caller) return;
	if (cancels) chains_.cancel_from_screen(parts[0], parts[1], request.body, caller->subject, caller->answer_to(responder));
	else chains_.read_from_screen(parts[0], parts[1], request.query, caller->subject, caller->answer_to(responder));
}

void ScreenChains::connect(const ServerRequest& request, const Responder& responder) {
	const auto caller = caller_of(request, responder);
	if (!caller) return;
	//公開側の人の証明が途中で切れたことを、ここでは知れない。公開側は読み直しで受ける
	if (caller->public_side || !from_own_screen(request)) return refuse(responder, ChainError::forbidden);
	if (!request.upgrade) return refuse(responder, ChainError::invalid_argument);
	struct Line {
		std::mutex mutex;
		lapilli::http::WebSocket socket;
		celeritas::ScreenConnection chain;
	};
	const auto line = std::make_shared<Line>();
	const std::lock_guard lock(line->mutex);
	line->socket = responder.upgrade({},
		{.on_open = [] {},
			.on_message =
				[line](const std::string& message) {
					const std::lock_guard held(line->mutex);
					if (!line->chain.receive(message)) line->socket.close(1008, "unknown message");
				},
			.on_close =
				[line] {
					const std::lock_guard held(line->mutex);
					line->chain.leave();
				}});
	if (!line->socket) return;
	line->chain = chains_.connect_screen(caller->subject, {.send = [socket = line->socket](const std::string& message) { socket.send(message); },
															  .close = [socket = line->socket](const std::string&) { socket.close(1008, "refused"); }});
}

// ---- 仕事

void ScreenChains::begin(const portus::ChainKey& key) {
	const auto request = std::make_shared<ServerRequest>(*starting);
	chains_.advance(key, [&key](portus::ChainTree& tree, std::int64_t now) { (void)tree.start(key.call, now); });
	auto* const chosen = options_.lane ? options_.lane(*request) : nullptr;
	if ((chosen != nullptr ? *chosen : work_).post([this, key, request] { run(key, *request); })) return;
	chains_.advance(key, [](portus::ChainTree& tree, std::int64_t now) { settle(tree, now, Json{{"status", 503}, {"answer", {{"error", "busy"}}}}); });
}

void ScreenChains::run(const portus::ChainKey& key, const ServerRequest& request) {
	Json data{{"status", 500}};
	try {
		data = data_of(options_.answer(request));
	} catch (const std::exception& error) {
		log(std::string("an operation failed: ") + error.what());
	}
	chains_.advance(key, [&data](portus::ChainTree& tree, std::int64_t now) {
		if (!tree.finished()) settle(tree, now, data);
	});
}

// ---- 控え

bool ScreenChains::save(const portus::ChainRecord& record) {
	try {
		const std::lock_guard lock(db_mutex_);
		auto statement = db_.prepare("INSERT INTO screen_chains (chain, call, record_json, updated_at) VALUES (?, ?, ?, ?) "
									 "ON CONFLICT(chain, call) DO UPDATE SET record_json = excluded.record_json, updated_at = excluded.updated_at");
		statement.bind_all(record.key.chain, record.key.call, portus::to_json(record).dump(), shared::now_ms());
		statement.run();
		return true;
	} catch (const std::exception& error) {
		log(std::string("cannot save: ") + error.what());
		return false;
	}
}

void ScreenChains::forget(const portus::ChainKey& key) {
	try {
		const std::lock_guard lock(db_mutex_);
		auto statement = db_.prepare("DELETE FROM screen_chains WHERE chain = ? AND call = ?");
		statement.bind_all(key.chain, key.call);
		statement.run();
	} catch (const std::exception& error) {
		log(std::string("cannot forget: ") + error.what());
	}
}

void ScreenChains::restore() {
	std::vector<std::string> kept;
	{
		const std::lock_guard lock(db_mutex_);
		auto statement = db_.prepare("SELECT record_json FROM screen_chains");
		while (statement.step()) kept.push_back(statement.column_text(0));
	}
	for (const auto& text : kept) {
		try {
			const auto record = portus::parse_chain_record(portus::Json::parse(text));
			if (!record.value) continue;
			const auto* operation = operation_of(record.value->operation);
			if (operation == nullptr || !chains_.restore(*record.value, declaration_of(*operation))) forget(record.value->key);
		} catch (const std::exception&) {
			log("a kept record cannot be read");
		}
	}
}

} // namespace concordia::chain
