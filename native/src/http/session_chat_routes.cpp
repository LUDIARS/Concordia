// Domain: http-interface
#include "http/session_chat_routes.hpp"

#include "http/admin_guard.hpp"
#include "nexus/session_view.hpp"
#include "nexus/visibility.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kSessions = "/v1/chat/sessions";
constexpr std::string_view kRequests = "/v1/chat/requests";
constexpr std::size_t kBodyLimit = 64 * 1024;
constexpr std::size_t kMaxRequestId = 100;

ServerResponse reply(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}
ServerResponse refuse(int status, const char* code) { return reply(status, Json{{"error", code}}); }
//detail には欄の名前だけを書く (送られた文は返さない)
ServerResponse invalid(const char* detail) { return reply(400, Json{{"error", "invalid_request"}, {"detail", detail}}); }

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

bool finished(const std::string& state) { return state == "ended" || state == "archived"; }

bool is_json_request(const ServerRequest& request) {
	const auto type = lapilli::text::js_trim(lapilli::text::ascii_lower(request.header("content-type").value_or("")));
	return type == "application/json" || type.starts_with("application/json;");
}

//Cookie だけで動く口なので、別のサイトからの送信を断る
bool same_origin(const ServerRequest& request) {
	const auto host = request.header("host");
	return host && request.header("sec-fetch-site") == std::optional<std::string>("same-origin") && request.header("origin") == "https://" + *host;
}

bool is_request_id(const std::string& id) {
	return !id.empty() && id.size() <= kMaxRequestId && std::all_of(id.begin(), id.end(), [](char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::string_view("._:-").find(c) != std::string_view::npos;
	});
}

//要求した人と、その人の拠点。管理者でも、見えるのは自分の拠点だけ
struct Caller {
	std::string user_id;
	std::vector<std::string> sites;
	[[nodiscard]] bool owns(const std::string& site) const { return std::find(sites.begin(), sites.end(), site) != sites.end(); }
};
std::optional<Caller> caller_of(const SessionChatRouteDeps& deps, const RequestContext& context) {
	if (context.client || !context.viewer.user_id || context.viewer.user_id->empty()) return std::nullopt;
	Caller caller{*context.viewer.user_id, nexus::own_sites(deps.owners, context.viewer)};
	if (caller.sites.empty()) return std::nullopt;
	return caller;
}

std::vector<nexus::SessionView> own_sessions(const SessionChatRouteDeps& deps, const Caller& caller) {
	hub::Viewer viewer;
	viewer.user_id = caller.user_id;	//管理者の見え方を持ち込まない
	auto sessions = nexus::visible_sessions(*deps.observations, deps.owners, viewer, deps.now_ms());
	std::erase_if(sessions, [&](const nexus::SessionView& s) { return !caller.owns(s.site_id); });
	return sessions;
}

ServerResponse list(const SessionChatRouteDeps& deps, const Caller& caller) {
	const auto titles = deps.titles ? deps.titles() : std::map<std::pair<std::string, std::string>, std::string>{};
	Json items = Json::array();
	for (const auto& session : own_sessions(deps, caller)) {
		const auto& o = session.observation;
		if (finished(o.state)) continue;
		const auto title = titles.find({session.site_id, o.native_session_id});
		const auto observed = shared::parse_iso_ms(o.observed_at);
		items.push_back(Json{{"site_id", session.site_id}, {"run_id", o.native_session_id}, {"title", title == titles.end() ? Json(nullptr) : Json(title->second)},
			{"project", nullable(o.project_key)}, {"provider", o.provider}, {"state", session.stale ? "unknown" : o.state},
			{"connected", deps.relay->connected(session.site_id)}, {"observed_at", observed ? Json(shared::format_iso_ms(*observed)) : Json(nullptr)}});
	}
	return reply(200, Json{{"items", std::move(items)}});
}

struct Run {
	std::string site;
	std::string run;
	std::optional<std::string> state;	//観測があるとき
};
//自分の拠点の、知っている走行。観測から外れても、見ている間は続きを読める
std::optional<Run> find_run(const SessionChatRouteDeps& deps, const Caller& caller, const std::string& site, const std::string& run) {
	if (!caller.owns(site)) return std::nullopt;
	for (const auto& session : own_sessions(deps, caller)) {
		if (session.site_id == site && session.observation.native_session_id == run) return Run{site, run, session.observation.state};
	}
	if (deps.relay->watching(site, run)) return Run{site, run, std::nullopt};
	return std::nullopt;
}

ServerResponse read(const SessionChatRouteDeps& deps, const ServerRequest& request, const Caller& caller, const Run& run) {
	auto after = lapilli::url::query_get(lapilli::url::parse_query(request.query), "after");
	if (after && after->empty()) after.reset();
	if (run.state && finished(*run.state) && !deps.relay->watching(run.site, run.run)) {
		//もう終わった走行を、見始めない
		return reply(200, Json{{"status", "closed"}, {"closed_reason", "ended"}, {"state", *run.state}, {"cursor", ""}, {"reset", after.has_value()},
			{"truncated", false}, {"messages", Json::array()}});
	}
	const auto reading = deps.relay->read(run.site, run.run, caller.user_id, after);
	if (reading.outcome == nexus::SessionChatReading::Outcome::SiteOffline) return refuse(503, "site_offline");
	if (reading.outcome == nexus::SessionChatReading::Outcome::TooMany) return refuse(429, "too_many_sessions");
	Json messages = Json::array();
	for (const auto& message : reading.log.messages) messages.push_back(federation::chat_message_json(message));
	return reply(200, Json{{"status", reading.status}, {"closed_reason", nullable(reading.closed_reason)}, {"state", nullable(reading.state ? reading.state : run.state)},
		{"cursor", reading.log.cursor}, {"reset", reading.log.reset}, {"truncated", reading.truncated}, {"messages", std::move(messages)}});
}

struct Body {
	Json value;
	const char* error = nullptr;
	std::string request_id;
};
Body parse_body(const ServerRequest& request, std::initializer_list<std::string_view> allowed) {
	Body out;
	lapilli::json::JsonLimits limits;
	limits.max_bytes = kBodyLimit;
	limits.max_depth = 4;
	auto parsed = lapilli::json::try_parse(request.body, limits);
	if (!parsed || !parsed->is_object()) return {{}, "body: object expected", {}};
	for (const auto& [key, value] : parsed->items()) {
		(void)value;
		if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) return {{}, "body: unknown key", {}};
	}
	const auto id = parsed->find("request_id");
	if (id == parsed->end() || !id->is_string() || !is_request_id(id->get<std::string>())) return {{}, "request_id: 1..100 characters of A-Z a-z 0-9 . _ : -", {}};
	out.request_id = id->get<std::string>();
	out.value = std::move(*parsed);
	return out;
}

const Json* present(const Json& body, const char* key) {
	const auto it = body.find(key);
	return it == body.end() || it->is_null() ? nullptr : &*it;
}

//人の書いた文。空白だけの物と長すぎる物は断る
std::optional<std::string> text_of(const Json* value) {
	if (!value || !value->is_string()) return std::nullopt;
	auto text = value->get<std::string>();
	if (lapilli::text::js_length(text) > federation::kChatMaxTextChars || lapilli::text::js_trim(text).empty()) return std::nullopt;
	return text;
}

std::optional<std::vector<int>> choices_of(const Json& value) {
	if (!value.is_array() || value.empty() || value.size() > federation::kChatMaxOptions) return std::nullopt;
	std::vector<int> out;
	for (const auto& item : value) {
		if (!item.is_number_integer()) return std::nullopt;
		const auto number = item.get<std::int64_t>();
		if (number < 0 || number >= static_cast<std::int64_t>(federation::kChatMaxOptions)) return std::nullopt;
		if (std::find(out.begin(), out.end(), static_cast<int>(number)) != out.end()) return std::nullopt;
		out.push_back(static_cast<int>(number));
	}
	return out;
}

struct Draft {
	std::optional<federation::Frame> frame;
	const char* error = nullptr;
};

Draft draft_message(const ServerRequest& request, const Caller& caller, const Run& run, std::int64_t now) {
	auto body = parse_body(request, {"request_id", "text"});
	if (body.error) return {std::nullopt, body.error};
	auto text = text_of(present(body.value, "text"));
	if (!text) return {std::nullopt, "text: 1..8000 characters"};
	return {federation::ChatSendFrame{std::move(body.request_id), run.run, caller.user_id, std::move(*text), now}, nullptr};
}

Draft draft_reply(const ServerRequest& request, const Caller& caller, const Run& run, std::int64_t now) {
	auto body = parse_body(request, {"request_id", "prompt_id", "choices", "text"});
	if (body.error) return {std::nullopt, body.error};
	federation::ChatReplyFrame out{std::move(body.request_id), run.run, caller.user_id, {}, {}, std::nullopt, now};
	const auto* prompt = present(body.value, "prompt_id");
	if (prompt && prompt->is_string()) out.prompt_id = prompt->get<std::string>();
	if (out.prompt_id.empty() || lapilli::text::js_length(out.prompt_id) > federation::kChatMaxPromptId) return {std::nullopt, "prompt_id: 1..200 characters"};
	const auto* choices = present(body.value, "choices");
	const auto* text = present(body.value, "text");
	if (choices && !(choices->is_array() && choices->empty())) {
		auto list = choices_of(*choices);
		if (!list) return {std::nullopt, "choices: up to 12 different numbers from 0"};
		out.choices = std::move(*list);
	}
	if (text) {
		out.text = text_of(text);
		if (!out.text) return {std::nullopt, "text: 1..8000 characters"};
	}
	if (out.choices.empty() && !out.text) return {std::nullopt, "choices or text: required"};
	return {std::move(out), nullptr};
}

Draft draft_control(const ServerRequest& request, const Caller& caller, const Run& run, std::int64_t now) {
	auto body = parse_body(request, {"request_id", "action"});
	if (body.error) return {std::nullopt, body.error};
	const auto* action = present(body.value, "action");
	if (!action || (*action != Json("interrupt") && *action != Json("end"))) return {std::nullopt, "action: interrupt or end"};
	return {federation::ChatControlFrame{std::move(body.request_id), run.run, caller.user_id, action->get<std::string>(), now}, nullptr};
}

Json request_json(const nexus::ChatRequest& request) {
	return Json{{"request_id", request.request_id}, {"kind", request.kind}, {"result", request.result}, {"reason", nullable(request.reason)}};
}

ServerResponse write(const SessionChatRouteDeps& deps, const Draft& draft, const Run& run) {
	if (!draft.frame) return invalid(draft.error);
	const auto done = deps.relay->submit(run.site, *draft.frame, run.state && finished(*run.state));
	switch (done.outcome) {
	case nexus::SessionChatSubmission::Outcome::Sent: break;
	case nexus::SessionChatSubmission::Outcome::Known: return reply(200, request_json(*done.request));
	case nexus::SessionChatSubmission::Outcome::Reused: return refuse(409, "request_id_reused");
	case nexus::SessionChatSubmission::Outcome::SessionEnded: return refuse(409, "session_ended");
	case nexus::SessionChatSubmission::Outcome::SiteOffline: return refuse(503, "site_offline");
	case nexus::SessionChatSubmission::Outcome::TooMany: return refuse(429, "too_many_requests");
	}
	return reply(202, Json{{"request_id", done.request->request_id}, {"result", "pending"}});
}

ServerResponse request_result(const SessionChatRouteDeps& deps, const Caller& caller, const std::string& id) {
	const auto found = deps.relay->request(caller.user_id, id);
	return found ? reply(200, request_json(*found)) : refuse(404, "not_found");
}

} // namespace

std::optional<ServerResponse> handle_session_chat(const SessionChatRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto below = path_below(request.path, kSessions);
	const auto request_below = path_below(request.path, kRequests);
	if (!below && !request_below) return std::nullopt;
	if (!deps.relay || !deps.observations) return refuse(503, "session_chat_disabled");
	const auto caller = caller_of(deps, context);
	if (!caller) return refuse(403, "owner_only");
	const auto parts = path_segments(below ? *below : *request_below);
	const bool get = request.method == "GET";
	if (request_below) {
		if (parts.size() != 1) return refuse(404, "not_found");
		return get ? request_result(deps, *caller, parts[0]) : refuse(405, "method_not_allowed");
	}
	if (parts.empty()) return get ? list(deps, *caller) : refuse(405, "method_not_allowed");
	const bool writes = parts.size() == 3 && (parts[2] == "messages" || parts[2] == "replies" || parts[2] == "control");
	if (parts.size() != 2 && !writes) return refuse(404, "not_found");
	if (writes ? request.method != "POST" : !get) return refuse(405, "method_not_allowed");
	if (writes) {
		if (!same_origin(request)) return reply(403, Json{{"error", "owner_only"}, {"detail", "同じオリジンの Web 画面から送信してください。"}});
		if (!is_json_request(request)) return refuse(415, "unsupported_media_type");
	}
	const auto run = find_run(deps, *caller, parts[0], parts[1]);
	if (!run) return refuse(404, "not_found");
	if (!writes) return read(deps, request, *caller, *run);
	const auto now = deps.now_ms();
	if (parts[2] == "messages") return write(deps, draft_message(request, *caller, *run, now), *run);
	if (parts[2] == "replies") return write(deps, draft_reply(request, *caller, *run, now), *run);
	return write(deps, draft_control(request, *caller, *run, now), *run);
}

} // namespace concordia::http
