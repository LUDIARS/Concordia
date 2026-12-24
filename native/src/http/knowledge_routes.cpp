// Domain: http-interface
#include "http/knowledge_routes.hpp"

#include "http/admin_guard.hpp"
#include "knowledge/review_page.hpp"

#include <charconv>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr const char* kActor = "Cc の管理者 (管理トークン)";

Json channels_view(org::Store& store) {
	Json channels = Json::array();
	for (const auto& target : knowledge::watched_channels(store)) channels.push_back(Json{{"platform", target.platform}, {"team", target.team}, {"channel", target.channel}});
	return Json{{"channels", std::move(channels)}, {"autoReceive", knowledge::auto_receive(store)}};
}

std::optional<bool> flag_at(const std::optional<Json>& body, const char* key) {
	if (!body || !body->is_object() || !body->contains(key) || !body->at(key).is_boolean()) return std::nullopt;
	return body->at(key).get<bool>();
}

ServerResponse channels(org::Store& store, const ServerRequest& request, const std::string& rest) {
	if (is_read(request) && rest.empty()) return json_response(200, channels_view(store));
	const auto body = lapilli::json::try_parse(request.body);
	const auto enabled = flag_at(body, "enabled");
	if (request.method == "PUT" && rest == "auto-receive") {
		if (!enabled) return error_response(400, "enabled (boolean) を指定してください");
		knowledge::set_auto_receive(store, *enabled);
		return json_response(200, channels_view(store));
	}
	if (request.method == "POST" && rest.empty()) {
		const auto text = body && body->is_object() ? org::text_of(*body, "target") : std::nullopt;
		const auto target = text ? knowledge::parse_watch_target(*text) : std::nullopt;
		if (!target || !enabled) return error_response(400, "有効なチャンネルを指定してください");
		knowledge::change_watch(store, *target, *enabled);
		return json_response(200, channels_view(store));
	}
	return error_response(404, "not_found");
}

std::optional<std::int64_t> number_of(const std::string& text) {
	std::int64_t out = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
	return error == std::errc() && end == text.data() + text.size() && out > 0 ? std::optional(out) : std::nullopt;
}

ServerResponse page(int status, const char* type, std::string body) {
	ServerResponse out;
	out.status = status;
	out.headers = {{"content-type", type}, {"x-content-type-options", "nosniff"}};
	out.body = std::move(body);
	return out;
}

ServerResponse flow(const KnowledgeRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	if (is_read(request)) {
		if (parts.size() == 1 && parts[0] == "review") {
			auto out = page(200, "text/html; charset=utf-8", knowledge::review_html(knowledge::review_list(store), deps.notice ? deps.notice() : ""));
			out.headers.emplace_back("content-security-policy", knowledge::review_policy());
			return out;
		}
		if (parts.size() == 1 && parts[0] == "articles") return json_response(200, knowledge::review_list(store));
		if (parts.size() == 3 && parts[0] == "articles" && (parts[2] == "knowledge.md" || parts[2] == "procedure.md" || parts[2] == "skill.md")) {
			const auto id = number_of(parts[1]);
			auto document = id ? knowledge::adopted_document(store, *id, parts[2].substr(0, parts[2].size() - 3)) : std::nullopt;
			if (!document) return error_response(404, "not_found");
			auto out = page(200, "text/markdown; charset=utf-8", std::move(*document));
			out.headers.emplace_back("content-disposition", "attachment; filename=\"article-" + std::to_string(*id) + ".md\"");
			return out;
		}
		return error_response(404, "not_found");
	}
	const auto id = parts.size() == 3 && request.method == "POST" ? number_of(parts[1]) : std::nullopt;
	if (id && parts[0] == "deliveries" && parts[2] == "retry") {
		return knowledge::retry_delivery(store, *id) ? json_response(200, Json{{"ok", true}}) : error_response(409, "この返信は送り直せません");
	}
	if (id && parts[0] == "articles" && (parts[2] == "adopt" || parts[2] == "skill" || parts[2] == "skip" || parts[2] == "retry")) {
		try {
			knowledge::decide(store, deps.clock, *id, parts[2], kActor);
		} catch (const knowledge::DecisionRefused& error) {
			return error_response(409, error.what());
		}
		return json_response(200, Json{{"ok", true}});
	}
	return error_response(404, "not_found");
}

} // namespace

std::optional<ServerResponse> handle_knowledge(const KnowledgeRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto admin = path_below(request.path, "/v1/admin/knowledge-channels");
	const auto rest = path_below(request.path, "/v1/knowledge-flow");
	if (!admin && !rest) return std::nullopt;
	auto response = [&] {
		if (auto rejected = admin_rejection(request, context)) return std::move(*rejected);
		if (!deps.store) return error_response(503, "knowledge_flow_unavailable");
		if (!is_read(request) && !deps.enabled) return error_response(503, "knowledge_flow_disabled");
		return admin ? channels(*deps.store, request, *admin) : flow(deps, request, path_segments(*rest));
	}();
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

} // namespace concordia::http
