// Domain: http-interface
#include "http/management_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "http/taskflow_routes.hpp"
#include "management/breaker.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cmath>
#include <map>
#include <regex>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using management::EventInputError;
using management::ManagementError;

namespace {

constexpr std::string_view kAdmin = "/v1/admin/management";
constexpr std::string_view kDots = "/v1/management";
constexpr std::string_view kBreaker = "/v1/autonomous-loop/circuit-breaker";
constexpr std::size_t kBreakerBodyLimit = 4096;

ServerResponse failure(int status, const std::string& code, const std::string& message) { return json_response(status, Json{{"error", code}, {"message", message}}); }

//口の断りを応答にする
template <class Run>
ServerResponse answered(Run&& run) {
	try {
		return run();
	} catch (const ManagementError& error) {
		return failure(error.status, error.code, error.what());
	} catch (const EventInputError& error) {
		return failure(400, error.code, error.what());
	}
}

Json object_body(const ServerRequest& request, bool allow_empty = false) {
	if (allow_empty && request.body.empty()) return Json::object();
	auto body = lapilli::json::try_parse(request.body);
	if (!body || !body->is_object()) throw EventInputError("JSON object が必要です", "invalid_body");
	return std::move(*body);
}

std::optional<std::string> bearer(const ServerRequest& request) {
	static const std::regex kBearer("Bearer\\s+(\\S+)", std::regex::icase);
	const auto header = lapilli::text::js_trim(request.header("authorization").value_or(""));
	std::smatch match;
	return std::regex_match(header, match, kBearer) ? std::optional(match[1].str()) : std::nullopt;
}

std::optional<std::int64_t> int_query(const ServerRequest& request, const char* name, std::int64_t min, std::int64_t max) {
	const auto raw = lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
	if (!raw || raw->empty()) return std::nullopt;
	const auto value = js_number(*raw);
	if (!value || std::floor(*value) != *value || *value < static_cast<double>(min) || *value > static_cast<double>(max)) {
		throw EventInputError("query は " + std::to_string(min) + "〜" + std::to_string(max) + " の整数です", "invalid_query");
	}
	return static_cast<std::int64_t>(*value);
}

ServerResponse created(const char* name, const management::Created& result) {
	return json_response(result.created ? 201 : 200, Json{{name, result.row}, {"created", result.created}});
}

ServerResponse issued(int status, const management::IssuedMission& result) { return json_response(status, Json{{"mission", result.mission}, {"token", result.token}}); }

ServerResponse disabled() { return error_response(503, "management_disabled"); }

//---- 人間の管理面

ServerResponse admin_missions(management::Service& service, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (parts.size() == 1) return is_read(request) ? json_response(200, Json{{"missions", service.missions()}}) : issued(201, service.create_mission(object_body(request)));
	const auto& id = parts[1];
	if (parts.size() == 2) return json_response(200, Json{{"mission", service.update_mission(id, object_body(request))}});
	if (parts[2] == "token") return issued(200, service.rotate_token(id));
	return json_response(200, Json{{"mission", service.set_mission_status(id, parts[2] == "stop" ? "stopped" : "active")}});
}

ServerResponse admin_requests(management::Service& service, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (parts.size() == 1) {
		auto mission = lapilli::text::js_trim(lapilli::url::query_get(lapilli::url::parse_query(request.query), "mission_id").value_or(""));
		const auto limit = int_query(request, "limit", 1, 500).value_or(100);
		return json_response(200, Json{{"requests", service.request_cards(mission.empty() ? std::nullopt : std::optional(mission), limit)}});
	}
	if (parts[2] == "delivery") return json_response(200, Json{{"request", service.record_delivery(parts[1], object_body(request))}});
	if (!management::is_human_action(parts[2])) return error_response(404, "unknown_action");
	return json_response(200, Json{{"request", service.human_action(parts[1], parts[2], object_body(request))}});
}

//「方法 道の形」。: は 1 区切り
std::string shape_of(const ServerRequest& request, const std::vector<std::string>& parts) {
	std::string out = is_read(request) ? "GET" : request.method;
	if (!parts.empty()) out += " " + parts[0];
	for (std::size_t i = 1; i < parts.size(); ++i) out += i == 1 ? "/:" : "/" + parts[i];
	return out;
}

std::optional<ServerResponse> admin(const ManagementRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const auto shape = shape_of(request, parts);
	const bool missions = shape == "GET missions" || shape == "POST missions" || shape == "PATCH missions/:" || shape == "POST missions/:/stop" || shape == "POST missions/:/resume" ||
		shape == "POST missions/:/token";
	const bool requests = shape == "GET requests" || (request.method == "POST" && parts.size() == 3 && parts[0] == "requests");
	const bool deliveries = shape == "GET deliveries";
	if (!missions && !requests && !deliveries) return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (!deps.service) return error_response(503, "management_unavailable");
	if (!deps.write_enabled && (!is_read(request) || deliveries)) return disabled();
	return answered([&] {
		if (deliveries) return json_response(200, Json{{"deliveries", deps.service->deliveries()}});
		return missions ? admin_missions(*deps.service, request, parts) : admin_requests(*deps.service, request, parts);
	});
}

//---- 変更の受付口と成果の記録

std::optional<ServerResponse> local_intake(const ManagementRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts) {
	const auto shape = shape_of(request, parts);
	const bool events = shape == "POST events";
	if (!events && shape != "POST requests/:/outcome") return std::nullopt;
	if (auto rejected = viewer_rejection(request, context)) return rejected;
	if (!deps.service) return error_response(503, "management_unavailable");
	if (!deps.write_enabled) return disabled();
	return answered([&] {
		if (events) return created("event", deps.service->ingest_event(object_body(request)));
		return json_response(200, Json{{"request", deps.service->record_outcome(parts[1], object_body(request))}});
	});
}

//---- 自走ループの遮断器

Json target_of(const Json& body) {
	return Json{{"project_code", management::project_field(body, "project_code")}, {"target_key", management::key_field(body, "target_key")},
		{"session_id", org::or_null(management::optional_key(body, "session_id"))}};
}

Json config_patch(const Json& body) {
	static const std::map<std::string, std::int64_t> kLimits = {{"consecutive_failures", 1000}, {"target_oscillation", 1000}, {"concurrency_limit", 1000}, {"trigger_rate_limit", 1000},
		{"cooldown_ms", 7LL * 24 * 60 * 60000}};
	Json out = Json::object();
	for (const auto& [key, value] : body.items()) {
		const auto limit = kLimits.find(key);
		if (limit == kLimits.end()) throw EventInputError("未知の設定項目です " + key, "invalid_config");
		const auto number = management::as_integer(value);
		const bool cleared = key == "cooldown_ms" && value.is_null();
		if (!cleared && (!number || *number < 1 || *number > limit->second)) {
			throw EventInputError(key + " は 1〜" + std::to_string(limit->second) + " の整数です", "invalid_config");
		}
		out[key] = cleared ? Json(nullptr) : Json(*number);
	}
	return out;
}

//Actio の自律スプリントは走りを名乗らず状態だけを聞く
bool is_status_probe(const Json& body) {
	return body.value("source", Json(nullptr)) == "actio_sprint" && !body.contains("run_id") && !body.contains("project_code") && !body.contains("target_key");
}

ServerResponse check_response(Json result) {
	if (result.contains("error")) return json_response(409, result);
	if (result.at("breaker").at("status") != "OPEN") return json_response(200, result);
	result["error"] = "circuit_breaker_open";
	return json_response(409, result);
}

ServerResponse breaker_call(const ManagementRouteDeps& deps, const ServerRequest& request, const std::string& action) {
	namespace breaker = management::breaker;
	auto& service = *deps.service;
	const auto snapshot = [&] { return Json{{"breaker", service.with_breaker([](org::Tx& tx, std::int64_t now) { return breaker::snapshot(tx, now); })}}; };
	if (is_read(request)) return json_response(200, snapshot());
	if (action == "reset" && deps.write_enabled) {
		return json_response(200, Json{{"breaker", service.with_breaker([](org::Tx& tx, std::int64_t now) { return breaker::reset(tx, now); })}});
	}
	const auto body = object_body(request, action == "trip");
	if (action == "check" && is_status_probe(body)) return check_response(snapshot());
	if (!deps.write_enabled) return disabled();
	if (action == "trip") {
		const auto target = body.empty() ? Json(nullptr) : target_of(body);
		return json_response(200, Json{{"breaker", service.with_breaker([&](org::Tx& tx, std::int64_t now) { return breaker::trip(tx, target, now); })}});
	}
	if (action == "config") {
		const auto patch = config_patch(body);
		return json_response(200, Json{{"breaker", service.with_breaker([&](org::Tx& tx, std::int64_t now) { return breaker::configure(tx, patch, now); })}});
	}
	const auto run_id = management::key_field(body, "run_id");
	if (action == "check") {
		const auto target = target_of(body);
		return check_response(service.with_breaker([&](org::Tx& tx, std::int64_t now) { return breaker::check(tx, run_id, target, now); }));
	}
	const auto session = management::optional_key(body, "session_id");
	const auto result = service.with_breaker([&](org::Tx& tx, std::int64_t now) { return breaker::report(tx, run_id, action, session, now); });
	const auto status = !result.contains("error") ? 200 : result.at("error") == "run_not_found" ? 404 : 409;
	return json_response(status, result);
}

std::optional<ServerResponse> autonomous_loop(const ManagementRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& action) {
	const bool read = action.empty() && is_read(request);
	const bool post = request.method == "POST" && (action == "check" || action == "failure" || action == "success" || action == "trip" || action == "reset");
	if (!read && !post && !(request.method == "PATCH" && action == "config")) return std::nullopt;
	if (context.public_side || !federation::is_loopback_address(request.remote_address)) return error_response(403, "local_only");
	if (request.body.size() > kBreakerBodyLimit) return error_response(413, "payload_too_large");
	if (!deps.service) return error_response(503, "management_unavailable");
	return answered([&] { return breaker_call(deps, request, action); });
}

std::optional<ServerResponse> dispatch(const ManagementRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (const auto rest = path_below(request.path, kBreaker)) return autonomous_loop(deps, request, context, *rest);
	if (const auto rest = path_below(request.path, kAdmin)) return admin(deps, request, context, path_segments(*rest));
	const auto rest = path_below(request.path, kDots);
	if (!rest) return std::nullopt;
	const auto parts = path_segments(*rest);
	if (auto response = local_intake(deps, request, context, parts)) return response;
	if (parts.empty() || !deps.service) return parts.empty() ? std::nullopt : std::optional(error_response(503, "management_unavailable"));
	if (!deps.write_enabled && !is_read(request)) return disabled();
	return handle_dots(*deps.service, request, parts);
}

} // namespace

std::optional<ServerResponse> handle_dots(management::Service& service, const ServerRequest& request, const std::vector<std::string>& parts, const DotsGuard& guard) {
	const auto shape = shape_of(request, parts);
	static const std::vector<std::string> kShapes = {"GET context", "GET changes", "POST decisions", "POST requests", "GET requests/:", "POST requests/:/evaluate", "POST acknowledge"};
	if (std::find(kShapes.begin(), kShapes.end(), shape) == kShapes.end()) return std::nullopt;
	return answered([&]() -> ServerResponse {
		if (guard.limited && guard.limited()) throw ManagementError("rate_limited", "認証失敗が多すぎます。しばらく待ってください", 429);
		Json mission;
		try {
			mission = service.authenticate(bearer(request));
		} catch (const ManagementError&) {
			if (guard.failed) guard.failed();
			throw;
		}
		if (shape == "GET context") return json_response(200, service.context(mission));
		if (shape == "GET changes") {
			const auto after = int_query(request, "after", 0, management::kMaxSafeInteger);
			return json_response(200, service.changes(mission, after, int_query(request, "limit", 1, 500).value_or(100)));
		}
		if (shape == "GET requests/:") return json_response(200, Json{{"request", service.get_request(mission, parts[1])}});
		const auto body = object_body(request);
		if (shape == "POST decisions") return created("decision", service.record_decision(mission, body));
		if (shape == "POST requests") return created("request", service.submit_request(mission, body));
		if (shape == "POST acknowledge") return json_response(200, Json{{"acknowledged_seq", service.acknowledge(mission, body)}});
		return json_response(200, Json{{"request", service.evaluate_request(mission, parts[1], body)}});
	});
}

std::optional<ServerResponse> handle_management(const ManagementRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	auto response = dispatch(deps, request, context);
	if (response) response->headers.emplace_back("cache-control", "no-store");
	return response;
}

} // namespace concordia::http
