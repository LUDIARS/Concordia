// Domain: http-interface
#include "http/auto_loop_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/staff_routes.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>

#include <variant>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/admin/auto-loop";
constexpr std::string_view kCardsRoot = "/v1/control/cards";
constexpr std::size_t kBodyLimit = 1024;
constexpr std::size_t kAnswerBodyLimit = 16 * 1024;
constexpr std::size_t kAnswerMax = federation::kApprovalAnswerMax;

struct Toggle {
	bool enabled = false;
	std::optional<std::string> label;
};

bool is_cross_site(const ServerRequest& request) { return request.header("sec-fetch-site") == "cross-site"; }

//TS 版と同じく、";" より前が "/json" で終わるか
bool is_json(const ServerRequest& request) {
	const auto type = request.header("content-type").value_or("");
	return lapilli::text::ascii_lower(lapilli::text::js_trim(std::string_view(type).substr(0, type.find(';')))).ends_with("/json");
}

std::variant<Toggle, ServerResponse> read_toggle(const ServerRequest& request) {
	if (is_cross_site(request)) return error_response(403, "cross-site request");
	if (!is_json(request)) return error_response(415, "application/json required");
	const auto body = lapilli::json::try_parse(request.body);
	if (!body || !body->is_object() || !body->contains("enabled") || !body->at("enabled").is_boolean()) return error_response(400, "enabled must be a boolean");
	Toggle out{body->at("enabled").get<bool>(), std::nullopt};
	if (body->contains("label") && body->at("label").is_string()) out.label = body->at("label").get<std::string>();
	return out;
}

ServerResponse toggle(const AutoLoopRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	const bool stampede = parts.size() == 2 && parts[0] == "mode" && parts[1] == "stampede";
	const bool category = parts.size() == 2 && parts[0] == "categories" && parts[1] == "toggle";
	if (!stampede && !category && parts.size() != 1) return error_response(404, "not_found");
	auto value = read_toggle(request);
	if (auto* refused = std::get_if<ServerResponse>(&value)) return std::move(*refused);
	const auto& [enabled, raw_label] = std::get<Toggle>(value);
	if (stampede) {
		deps.store->set_stampede(enabled);
		return json_response(200, Json{{"stampede", enabled}});
	}
	if (category) {
		const auto label = raw_label ? auto_loop::category_label(*raw_label) : std::nullopt;
		if (!label) return error_response(404, "category not found");
		const auto known = deps.status->has_category(*label);
		if (!known) return error_response(503, "category list unavailable");
		if (!*known) return error_response(404, "category not found");
		deps.store->set_category(*label, enabled);
		return json_response(200, Json{{"label", *label}, {"enabled", enabled}});
	}
	const auto project = deps.projects ? deps.projects->find_by_code(parts[0]) : std::nullopt;
	if (!project) return error_response(404, "project not found");
	deps.store->set_project(project->code, enabled);
	return json_response(200, Json{{"code", project->code}, {"enabled", enabled}});
}

} // namespace

std::optional<ServerResponse> handle_auto_loop(const AutoLoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kRoot);
	if (!rest) return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (!deps.store || !deps.status) return error_response(503, "auto_loop_unavailable");
	if (is_read(request)) {
		if (!rest->empty()) return error_response(404, "not_found");
		auto response = json_response(200, deps.status->read());
		lapilli::http::set_header(response.headers, "cache-control", "no-store");
		return response;
	}
	if (request.method != "PUT") return error_response(405, "method_not_allowed");
	if (!deps.enabled) return error_response(503, "auto_loop_disabled");
	if (request.body.size() > kBodyLimit) return ServerResponse::text(413, "Payload Too Large");
	return toggle(deps, request, path_segments(*rest));
}

std::optional<ServerResponse> handle_auto_loop_answer(const AutoLoopRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kCardsRoot);
	if (!rest || request.method != "POST" || !deps.cards) return std::nullopt;
	const auto parts = path_segments(*rest);
	if (parts.size() != 2 || parts[1] != "answer") return std::nullopt;
	const auto card = deps.cards->find(parts[0]);
	if (!card || !card->source_kind.starts_with(auto_loop::kCardSourcePrefix)) return std::nullopt;
	//人だけが答える。クライアントの鍵 (AI) と、名乗らない手元の要求からは受けない
	if (context.client || context.assistant) return error_response(403, "human_only");
	const bool admin = context.admin_actor == web_sso::AdminActor::Allowed;
	const bool owner = context.viewer.user_id && card->owner_user_id && *context.viewer.user_id == *card->owner_user_id;
	//持ち主の無いカードに答えられるのは管理トークンだけ。足りない物が分かるように返す
	if (!admin && !card->owner_user_id) return admin_actor_rejection(context.admin_actor);
	if (!admin && !owner) return error_response(403, "owner_only");
	if (is_cross_site(request)) return error_response(403, "cross-site request");
	if (!is_json(request)) return error_response(415, "application/json required");
	if (request.body.size() > kAnswerBodyLimit) return error_response(413, "too_large");
	const auto body = lapilli::json::try_parse(request.body);
	if (!body || !body->is_object() || body->size() != 1 || !body->contains("answer") || !body->at("answer").is_string()) return error_response(400, "invalid_body");
	const auto text = lapilli::text::js_trim(body->at("answer").get<std::string>());
	if (text.empty() || lapilli::text::js_length(text) > kAnswerMax) return error_response(400, "invalid_body");
	if (!deps.enabled || !deps.loop) return error_response(503, "auto_loop_disabled");
	using Kind = auto_loop::AnswerResult::Kind;
	const auto result = deps.loop->answer(card->id, text, context.viewer.user_id.value_or(federation::kAdminTokenActor));
	switch (result.kind) {
	case Kind::NotFound:
	case Kind::NotOpen: return error_response(409, "card_not_open");
	case Kind::Unclear:
		return json_response(422, Json{{"error", "answer_unclear"}, {"message", "承認か断りかを読み取れませんでした。「承認」「断る」「承認: 条件の文」のどれかで答えてください。カードは開いたままです。"}});
	case Kind::Approved:
	case Kind::Declined: break;
	}
	if (deps.answered) deps.answered();
	return json_response(200, Json{{"ok", true}, {"decision", result.kind == Kind::Approved ? "approved" : "declined"}, {"answered_at", shared::format_iso_ms(shared::now_ms())}});
}

} // namespace concordia::http
