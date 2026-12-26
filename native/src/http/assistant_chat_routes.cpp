// Domain: http-interface
#include "http/assistant_chat_routes.hpp"

#include "chat/assistant_service.hpp"
#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "nexus/secret_shapes.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using Begin = chat::AssistantStore::Begin;

namespace {

constexpr std::string_view kRoot = "/v1/chat/assistant";
constexpr std::size_t kBodyLimit = 64 * 1024;
constexpr std::size_t kTextLimit = 8000;

//会話の持ち主。使えない人なら nullopt
std::optional<std::string> owner_of(const ServerRequest& request, const RequestContext& context) {
	if (context.client || context.assistant) return std::nullopt;
	if (context.web_identity) return context.web_identity->user_id;
	if (!context.public_side && federation::is_loopback_address(request.remote_address)) return "local";
	return std::nullopt;
}

//SSO は Cookie だけで動くので、同じオリジンの画面だと分かる要求だけを通す。手元の画面は、別のサイトからだと分かる要求を断る
//手元の画面を開く名前か。知らない名前が手元を指していても (DNS の付け替え)、手元の画面とは見ない
bool is_own_name(const ServerRequest& request) {
	auto name = lapilli::text::ascii_lower(request.header("host").value_or("localhost"));
	if (name.starts_with('[')) return true;	//IPv6 の番地
	name = name.substr(0, name.find(':'));
	if (name.find('.') == std::string::npos || name.ends_with(".localhost") || name.ends_with(".local") || name.ends_with(".ts.net")) return !name.empty();
	return name.find_first_not_of("0123456789.") == std::string::npos;
}

bool same_origin(const ServerRequest& request, const RequestContext& context) {
	const auto host = request.header("host").value_or("localhost");
	const auto site = request.header("sec-fetch-site");
	const auto origin = request.header("origin");
	if (context.web_identity) return site == std::optional<std::string>("same-origin") && origin == std::optional("https://" + host);
	return (!site || *site == "same-origin") && (!origin || *origin == "http://" + host || *origin == "https://" + host);
}

bool is_json(const ServerRequest& request) {
	const auto type = request.header("content-type").value_or("");
	return lapilli::text::ascii_lower(lapilli::text::js_trim(type.substr(0, type.find(';')))) == "application/json";
}

const zod::Type& message_schema() {
	const auto not_blank = [](const Json& value) { return !lapilli::text::js_trim(value.get<std::string>()).empty(); };
	static const zod::Type kSchema = zod::object({{"request_id", zod::string().min(1).max(100)}, {"text", zod::string().min(1).max(kTextLimit).refine(not_blank, "blank")}}).strict();
	return kSchema;
}

Json iso(const Json& epoch_ms) { return shared::format_iso_ms(epoch_ms.get<std::int64_t>()); }

Json thread_json(const Json& row) {
	return Json{{"id", row.at("id")}, {"title", row.at("title")}, {"created_at", iso(row.at("created_at"))}, {"updated_at", iso(row.at("updated_at"))}, {"busy", row.at("busy")}};
}

ServerResponse overview(chat::AssistantService& service, const std::string& owner) {
	const auto reason = service.unavailable();
	Json threads = Json::array();
	for (const auto& row : service.store().threads(owner)) {
		threads.push_back(Json{{"id", row.at("id")}, {"title", row.at("title")}, {"updated_at", iso(row.at("updated_at"))}, {"busy", row.at("busy")}});
	}
	return json_response(200, Json{{"available", !reason.has_value()}, {"reason", reason ? Json(*reason) : Json(nullptr)}, {"threads", std::move(threads)}});
}

ServerResponse detail(chat::AssistantService& service, const std::string& owner, const std::string& id) {
	const auto thread = service.store().thread(owner, id);
	if (!thread) return error_response(404, "not_found");
	Json messages = Json::array();
	for (const auto& row : service.store().messages(id)) {
		messages.push_back(Json{{"id", row.at("id")}, {"role", row.at("role")}, {"text", row.at("text")}, {"created_at", iso(row.at("created_at"))}, {"operations", row.at("operations")}});
	}
	return json_response(200, Json{{"thread", thread_json(*thread)}, {"messages", std::move(messages)}});
}

ServerResponse send(chat::AssistantService& service, const ServerRequest& request, const RequestContext& context, const std::string& owner, const std::string& id) {
	const auto body = message_schema().parse(zod::read_body(request, kBodyLimit));
	if (!body.ok()) return error_response(400, "invalid_request");
	const auto request_id = body.value->at("request_id").get<std::string>();
	const auto text = body.value->at("text").get<std::string>();
	if (nexus::find_secret_shape(text) || nexus::find_secret_shape(request_id)) return error_response(400, "secret_shape");
	const auto accepted = [&](int status) { return json_response(status, Json{{"request_id", request_id}, {"accepted", true}}); };
	switch (service.send({owner, id, request_id, text}, assistant_person(request, context))) {
	case Begin::Started: return accepted(202);
	case Begin::Duplicate: return accepted(200);
	case Begin::Busy: return error_response(409, "busy");
	case Begin::NotFound: break;
	}
	return error_response(404, "not_found");
}

ServerResponse answer(const AssistantChatRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	if (!deps.service) return error_response(503, "assistant_chat_disabled");
	auto& service = *deps.service;
	const auto owner = owner_of(request, context);
	if (!owner) return error_response(403, "sign_in_required");
	if (!context.web_identity && !is_own_name(request)) return error_response(403, "host_not_allowed");
	const bool post = request.method == "POST";
	const bool remove = request.method == "DELETE";
	if (!is_read(request)) {
		if (!same_origin(request, context)) return error_response(403, "cross_origin");
		if (post && !is_json(request)) return error_response(400, "invalid_request");
	}
	const auto wrong_method = [] { return error_response(405, "method_not_allowed"); };
	if (parts.empty()) return is_read(request) ? overview(service, *owner) : wrong_method();
	if (parts[0] != "threads" || parts.size() > 3) return error_response(404, "not_found");
	if (parts.size() == 1) return post ? json_response(201, Json{{"thread", thread_json(service.store().create(*owner))}}) : wrong_method();
	if (parts.size() == 3) {
		if (parts[2] != "messages") return error_response(404, "not_found");
		return post ? send(service, request, context, *owner, parts[1]) : wrong_method();
	}
	if (is_read(request)) return detail(service, *owner, parts[1]);
	if (!remove) return wrong_method();
	return service.store().remove(*owner, parts[1]) ? json_response(200, Json{{"ok", true}}) : error_response(404, "not_found");
}

} // namespace

std::optional<ServerResponse> handle_assistant_chat(const AssistantChatRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kRoot);
	if (!rest) return std::nullopt;
	ServerResponse response;
	try {
		response = answer(deps, request, context, path_segments(*rest));
	} catch (const std::exception&) {
		if (deps.log) deps.log("assistant chat: a request failed");	//例外の文は発言を含みうるので残さない
		response = error_response(500, "internal_error");
	}
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

} // namespace concordia::http
