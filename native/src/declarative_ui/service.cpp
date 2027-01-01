// Domain: declarative-ui
// @implements SPEC-CC-DECLARATIVE-UI-SERVICE
#include "declarative_ui/service.hpp"

#include "custom_frontend/contract.hpp"
#include "http/interface_routes.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <future>
#include <initializer_list>
#include <memory>
#include <set>

namespace concordia::declarative_ui {

using custom_frontend::refused;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::int64_t kIdleMs = 60LL * 60'000;	//使わなければ接続が終わるまでと、行った操作の控えを持つ長さ
constexpr std::size_t kMaxConnections = 1'000;
constexpr std::size_t kMaxActs = 2'000;
constexpr std::size_t kMaxKey = 40;
constexpr std::size_t kMaxPage = 60;
constexpr std::size_t kMaxRequestId = 100;
constexpr std::size_t kMarkLength = 32;
constexpr const char* kNameLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
constexpr const char* kCodeLetters = "abcdefghijklmnopqrstuvwxyz0123456789_-.";
//道具の鍵と、Cc の AI の資格。付いていれば人の画面ではない
constexpr std::array<std::string_view, 2> kTools = {http::kClientTokenHeader, http::kAssistantTokenHeader};
//本文の形は作り直すので、元の要求の本文についての見出しは渡さない
constexpr std::array<std::string_view, 7> kOwnHeaders = {"content-type", "content-length", "content-encoding", "transfer-encoding", "accept-encoding", "if-none-match", "range"};

std::string text(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it == object.end() || !it->is_string() ? std::string() : it->get<std::string>();
}
bool plain_name(const std::string& value, std::size_t max) { return !value.empty() && value.size() <= max && value.find_first_not_of(kNameLetters) == std::string::npos; }
bool only(const Json& object, std::initializer_list<std::string_view> names) {
	return object.is_object() && std::ranges::all_of(object.items(), [&](const auto& item) { return std::ranges::find(names, item.key()) != names.end(); });
}
Answer wrong(const std::string& message) { return refused(400, "invalid_body", message); }

//ブラウザの別の画面から、本人の cookie や手元の信用を使わせない
bool same_origin(const ServerRequest& request, const http::RequestContext& context) {
	const auto host = request.header("host").value_or("");
	const auto origin = request.header("origin");
	if (host.empty() || !origin) return false;
	const auto site = request.header("sec-fetch-site").value_or("");
	if (context.public_side) return site == "same-origin" && *origin == "https://" + host;
	//ブラウザは、https と localhost でない所へは sec-fetch-site を付けない
	return (site.empty() || site == "same-origin") && (*origin == "http://" + host || *origin == "https://" + host);
}

std::string who_of(const ServerRequest& request, const http::RequestContext& context) {
	if (context.web_identity) return "web:" + context.web_identity->user_id;
	return (context.admin_actor == web_sso::AdminActor::Allowed ? "admin-token:" : "local:") + request.remote_address;
}

std::optional<Json> input_of(const interfaces::Operation& operation, const Json& ask, std::string& error) {
	const auto input = ask.value("input", Json::object());
	return interfaces::checked_input(operation.fields(), &input, error);
}

Json limits() {
	return {{"readsPerSync", custom_frontend::kMaxReads}, {"burst", custom_frontend::kBurst}, {"perSecond", custom_frontend::kPerSecond}, {"bodyBytes", custom_frontend::kMaxBody}, {"answerBytes", custom_frontend::kMaxAnswer}, {"idleMs", kIdleMs}};
}

//元の口の断りは、語の時と文の時がある。文なら message に移し、画面が語として引かないようにする
Answer told(const ServerResponse& response) {
	const auto parsed = lapilli::json::try_parse(response.body);
	if (response.body.size() > custom_frontend::kMaxAnswer) return refused(413, "answer_too_large", "1 回で返せる大きさを超えた。絞って頼む");
	if (!parsed) return response.status >= 200 && response.status < 300 && response.body.empty() ? Answer{} : refused(response.status < 400 ? 502 : response.status, "not_json");
	auto body = parsed->is_object() ? *parsed : Json{{"result", *parsed}};
	if (response.status >= 200 && response.status < 300) {
		body.erase("error");
		return {response.status, std::move(body)};
	}
	const auto code = text(body, "error");
	if (code.empty() || code.find_first_not_of(kCodeLetters) != std::string::npos) {
		if (!code.empty() && !body.contains("message")) body["message"] = code;
		body["error"] = "refused";
	}
	return {response.status, std::move(body)};
}

} // namespace

Answer Service::handle(const std::string& verb, const ServerRequest& request, const http::RequestContext& context) {
	if (context.client || context.assistant || std::ranges::any_of(kTools, [&](std::string_view name) { return request.header(name).has_value(); })) return refused(403, "human_only");
	if (!same_origin(request, context)) return refused(403, "same_origin_only");
	if (!lapilli::text::ascii_lower(request.header("content-type").value_or("")).starts_with("application/json")) return refused(415, "unsupported_media_type");
	const auto ask = lapilli::json::try_parse(request.body);
	if (!ask || !ask->is_object()) return wrong("JSON の object を送る");
	const Seat seat{request, context, who_of(request, context)};
	if (verb == "connect") return connect(seat, *ask);
	if (verb == "sync") return sync(seat, *ask);
	if (verb == "act") return act(seat, *ask);
	if (verb == "close") return close(seat, *ask);
	return refused(404, "not_found");
}

void Service::tidy(std::int64_t now) {
	std::erase_if(connections_, [&](const auto& item) { return now - item.second.seen_at > kIdleMs; });
	std::erase_if(acts_, [&](const auto& item) { return item.second.state != Act::State::running && now - item.second.at > kIdleMs; });
	while (connections_.size() >= kMaxConnections) connections_.erase(std::ranges::min_element(connections_, {}, [](const auto& item) { return item.second.seen_at; }));
}

Answer Service::connect(const Seat& seat, const Json& ask) {
	if (!only(ask, {"contract", "page"}) || lapilli::text::js_length(text(ask, "page")) > kMaxPage) return wrong("contract と page だけを送る");
	if (text(ask, "contract") != custom_frontend::kContract) {
		auto out = refused(409, "contract_not_supported", "画面の契約の版が合わない。画面を読み直す");
		out.body["contracts"] = Json::array({custom_frontend::kContract});
		return out;
	}
	const auto now = options_.now_ms();
	const auto session = "ui_" + lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	{
		const std::lock_guard lock(mutex_);
		tidy(now);
		connections_[session] = {.who = seat.who, .seen_at = now, .left = custom_frontend::kBurst, .filled_at = now};
	}
	Json reads = Json::array(), writes = Json::array(), humans = Json::array();
	for (const auto& operation : interfaces::catalog()) (operation.level == interfaces::Level::Read ? reads : operation.level == interfaces::Level::Write ? writes : humans).push_back(operation.name());
	return {200, Json{{"contract", custom_frontend::kContract}, {"session", session}, {"user", seat.context.viewer.user_id ? Json(*seat.context.viewer.user_id) : Json(nullptr)}, {"reads", reads}, {"writes", writes}, {"humans", humans},
		{"limits", limits()}, {"nextInMs", custom_frontend::kPollMs}, {"now", now}}};
}

std::optional<Answer> Service::enter(const Seat& seat, const Json& ask) {
	const auto now = options_.now_ms();
	const std::lock_guard lock(mutex_);
	const auto found = connections_.find(text(ask, "session"));
	if (found == connections_.end() || found->second.who != seat.who || now - found->second.seen_at > kIdleMs) return refused(409, "not_connected", "接続が無いか、終わっている。connect からやり直す");
	auto& connection = found->second;
	connection.seen_at = now;
	connection.left = std::min(custom_frontend::kBurst, connection.left + (static_cast<double>(std::max<std::int64_t>(0, now - connection.filled_at)) * custom_frontend::kPerSecond / 1000));
	connection.filled_at = now;
	if (connection.left >= 1) {
		connection.left -= 1;
		return std::nullopt;
	}
	auto out = refused(429, "too_fast", "続けて呼び過ぎた");
	out.body["retryAfterMs"] = 1000;
	return out;
}

Answer Service::call(const Seat& seat, const interfaces::Operation& operation, const Json& input) {
	const auto made = interfaces::call_of(operation, input);
	auto request = std::make_shared<ServerRequest>();
	request->method = made.method;
	request->target = made.path;
	const auto mark = made.path.find('?');
	request->path = made.path.substr(0, mark);
	if (mark != std::string::npos) request->query = made.path.substr(mark + 1);
	for (const auto& header : seat.request.headers) {
		if (std::ranges::find(kOwnHeaders, lapilli::text::ascii_lower(header.first)) == kOwnHeaders.end()) request->headers.push_back(header);
	}
	if (made.body) {
		request->body = lapilli::json::stringify(*made.body);
		request->headers.emplace_back("content-type", "application/json");
	}
	request->remote_address = seat.request.remote_address;
	//一覧に照らし直す。組み立てた要求が別の操作に当たるなら通さない
	if (interfaces::match_operation(*request) != &operation) return refused(400, "invalid_input");
	auto* lane = options_.lane ? options_.lane(*request) : nullptr;
	if (lane == nullptr) return told(options_.dispatch(*request, seat.context));
	auto promised = std::make_shared<std::promise<ServerResponse>>();
	auto answer = promised->get_future();
	const bool queued = lane->post([promised, request, context = seat.context, dispatch = options_.dispatch] {
		try {
			promised->set_value(dispatch(*request, context));
		} catch (...) {
			promised->set_exception(std::current_exception());
		}
	});
	return queued ? told(answer.get()) : refused(503, "busy");
}

Answer Service::sync(const Seat& seat, const Json& ask) {
	if (!only(ask, {"session", "reads", "known"})) return wrong("session・reads・known だけを送る");
	if (auto stopped = enter(seat, ask)) return std::move(*stopped);
	const auto reads = ask.find("reads");
	const auto known = ask.value("known", Json::object());
	if (reads == ask.end() || !reads->is_array() || reads->empty() || reads->size() > custom_frontend::kMaxReads) return wrong("reads は 1 から " + std::to_string(custom_frontend::kMaxReads) + " 件");
	if (!known.is_object()) return wrong("known は {key: 印}");
	struct Item {
		std::string key;
		const interfaces::Operation* operation;
		Json input;
	};
	std::vector<Item> items;
	std::set<std::string> keys;
	for (const auto& read : *reads) {
		if (!only(read, {"key", "op", "input"})) return wrong("reads の中は key・op・input だけ");
		const auto key = text(read, "key");
		if (!plain_name(key, kMaxKey) || !keys.insert(key).second) return wrong("key は英数字と - _ で、重ねない");
		const auto* operation = interfaces::find_operation(text(read, "op"));
		if (operation == nullptr || operation->level != interfaces::Level::Read) return refused(403, "operation_not_listed", "読む操作の一覧に無い: " + key);
		std::string error;
		auto input = input_of(*operation, read, error);
		if (!input) return wrong(key + ": " + error);
		items.push_back({key, operation, std::move(*input)});
	}
	Json results = Json::array();
	for (const auto& item : items) {
		Answer answer;
		try {
			answer = call(seat, *item.operation, item.input);
		} catch (const std::exception& failure) {
			if (options_.log) options_.log("ui: " + item.operation->name() + " could not be read: " + failure.what());
			answer = refused(500, "read_failed");
		}
		const auto mark = lapilli::crypto::sha256_hex(std::to_string(answer.status) + lapilli::json::stringify(answer.body)).substr(0, kMarkLength);
		Json one{{"key", item.key}, {"mark", mark}, {"at", options_.now_ms()}};
		if (text(known, item.key.c_str()) == mark) one["state"] = "same";
		else if (answer.status >= 200 && answer.status < 300) one.update({{"state", "changed"}, {"data", std::move(answer.body)}});
		else one.update({{"state", "failed"}, {"status", answer.status}, {"error", answer.body.at("error")}, {"message", answer.body.value("message", Json(nullptr))}});
		results.push_back(std::move(one));
	}
	return {200, Json{{"results", results}, {"nextInMs", custom_frontend::kPollMs}, {"now", options_.now_ms()}}};
}

Answer Service::act(const Seat& seat, const Json& ask) {
	if (!only(ask, {"session", "requestId", "op", "input"})) return wrong("session・requestId・op・input だけを送る");
	if (auto stopped = enter(seat, ask)) return std::move(*stopped);
	const auto request_id = text(ask, "requestId");
	if (!plain_name(request_id, kMaxRequestId)) return wrong("requestId は英数字と - _");
	const auto* operation = interfaces::find_operation(text(ask, "op"));
	if (operation == nullptr || operation->level == interfaces::Level::Read) return refused(403, "operation_not_listed", "行える操作の一覧に無い");
	std::string error;
	const auto input = input_of(*operation, ask, error);
	if (!input) return wrong(error);
	const auto key = seat.who + "\n" + request_id;
	const auto what = lapilli::crypto::sha256_hex(operation->name() + "\n" + lapilli::json::stringify(*input));
	{
		const std::lock_guard lock(mutex_);
		if (const auto before = acts_.find(key); before != acts_.end()) {
			if (before->second.what != what) return refused(409, "request_id_reused", "同じ requestId で、別の操作か別の中身が来た");
			if (before->second.state == Act::State::running) return refused(409, "in_progress", "同じ requestId の操作が、まだ終わっていない");
			if (before->second.state == Act::State::unknown) return refused(409, "unknown", "前の操作が届いたか分からない。一覧で確かめてから、もう一度行う");
			auto again = before->second.answer;
			again.body["repeated"] = true;
			return again;
		}
		tidy(options_.now_ms());
		//控えられない時は行わない。2 度行うよりよい
		if (acts_.size() >= kMaxActs) return refused(503, "busy");
		acts_[key] = {.state = Act::State::running, .what = what, .answer = {}, .at = options_.now_ms()};
	}
	const auto keep = [&](Act::State state, const Answer& answer) {
		const std::lock_guard lock(mutex_);
		acts_[key] = {.state = state, .what = what, .answer = answer, .at = options_.now_ms()};
	};
	try {
		const auto answer = call(seat, *operation, *input);
		keep(Act::State::done, answer);
		return answer;
	} catch (const std::exception& failure) {
		if (options_.log) options_.log("ui: act " + operation->name() + " has no result: " + failure.what());
		const auto answer = refused(409, "unknown", "行われたか分からない。一覧で確かめてから、もう一度行う");
		keep(Act::State::unknown, answer);
		return answer;
	}
}

Answer Service::close(const Seat& seat, const Json& ask) {
	if (!only(ask, {"session"})) return wrong("session だけを送る");
	const std::lock_guard lock(mutex_);
	const auto found = connections_.find(text(ask, "session"));
	const bool mine = found != connections_.end() && found->second.who == seat.who;
	if (mine) connections_.erase(found);
	return {200, Json{{"closed", mine}}};
}

} // namespace concordia::declarative_ui
