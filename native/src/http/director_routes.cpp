// Domain: http-interface
#include "http/director_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 1024 * 1024;

zod::Type reference(std::size_t max) { return zod::string().trim().min(1).max(max).nullable().optional(); }

zod::ObjectType::Shape step_shape(bool references) {
	zod::ObjectType::Shape out{{"kind", zod::enumeration({"plan", "decompose", "delegate", "implement", "review", "confirm", "complete"})},
		{"title", zod::string().trim().min(1).max(300)}, {"task_path", reference(1000)}, {"handoff_note", reference(4000)}};
	//run の ID を持った「待ち」の工程を作ると見回りの判定と食い違うので、後から足す工程には持たせない
	if (references) {
		for (const char* key : {"delegation_run_id", "local_pr_id", "confirm_run_id"}) out.emplace_back(key, reference(200));
	}
	return out;
}

const zod::Type& case_schema() {
	static const zod::Type kSchema = zod::object({{"title", zod::string().trim().min(1).max(200)}, {"goal", zod::string().trim().min(1).max(4000)}, {"project", zod::string().trim().min(1).max(200)},
		{"session_id", reference(200)}, {"team_id", reference(200)}, {"steps", zod::array(zod::object(step_shape(true)), 1, 50)}});
	return kSchema;
}
const zod::Type& append_schema() {
	static const zod::Type kSchema = zod::object(step_shape(false));
	return kSchema;
}
const zod::Type& patch_schema() {
	static const zod::Type kSchema = zod::object({{"status", zod::enumeration({"pending", "active", "blocked", "completed", "cancelled"}).optional()}, {"handoff_note", reference(4000)}})
		.refine([](const Json& value) { return value.contains("status") || value.contains("handoff_note"); }, "Invalid input");
	return kSchema;
}
const zod::Type& decision_schema() {
	static const zod::Type kSchema = zod::object({{"kind", zod::enumeration({"design", "priority", "scope", "authority"})}, {"question", zod::string().trim().min(1).max(4000)},
		{"facts", zod::array(zod::string().trim().min(1).max(2000), std::nullopt, 30).default_value(Json::array())},
		{"options", zod::array(zod::string().trim().min(1).max(80), std::nullopt, 25).default_value(Json::array())}, {"impact", zod::string().trim().min(1).max(4000)}});
	return kSchema;
}
const zod::Type& plan_schema() {
	static const zod::Type kSchema = zod::object({{"markdown", zod::string().min(1).max(100000)}, {"md_ref", zod::string().max(2000).nullable().optional()}});
	return kSchema;
}
const zod::Type& plan_action_schema() {
	static const zod::Type kSchema = zod::object({{"action", zod::enumeration({"approve", "revise", "discard"})}, {"version", zod::number().integer().positive()},
		{"instruction", zod::string().trim().min(1).max(8000).optional()}})
		.refine([](const Json& value) { return value.at("action") != Json("revise") || value.contains("instruction"); }, "revision instruction required");
	return kSchema;
}

std::string query_text(const ServerRequest& request, std::string_view name) {
	return lapilli::text::js_trim(lapilli::url::query_get(lapilli::url::parse_query(request.query), name).value_or(""));
}
//正の整数。違えば nullopt
std::optional<double> query_count(const ServerRequest& request, std::string_view name) {
	const auto value = js_number(query_text(request, name));
	return value && std::isfinite(*value) && *value > 0 && std::floor(*value) == *value ? value : std::nullopt;
}

ServerResponse read(director::Service& service, const ServerRequest& request, const std::vector<std::string>& parts) {
	const auto team = query_text(request, "team_id");
	if (parts.size() == 1 && parts[0] == "cases") {
		const auto limit = query_count(request, "limit");
		return json_response(200, Json{{"cases", service.list_cases(team.empty() ? std::nullopt : std::optional(team), limit ? static_cast<std::int64_t>(std::min(*limit, 500.0)) : 200)}});
	}
	if (parts.size() == 1 && parts[0] == "issue-signals") {
		if (team.empty() || lapilli::text::js_length(team) > 200) return error_response(400, "invalid_team_id");
		return json_response(200, service.issue_signals(team, std::min(query_count(request, "days").value_or(30), 90.0)));
	}
	if (parts.size() == 2 && parts[0] == "cases") {
		const auto detail = service.get_case(parts[1]);
		return detail ? json_response(200, *detail) : error_response(404, "not_found");
	}
	return error_response(404, "not_found");
}

ServerResponse write(director::Service& service, const ServerRequest& request, const std::vector<std::string>& parts) {
	if (parts.empty() || parts[0] != "cases") return error_response(404, "not_found");
	const auto body = [&](const zod::Type& schema) { return schema.parse(zod::read_body(request, kBodyLimit)).value; };
	const bool post = request.method == "POST";
	if (post && parts.size() == 1) {
		const auto input = body(case_schema());
		return input ? json_response(201, service.create_case(*input)) : error_response(400, "invalid_case");
	}
	if (parts.size() < 3) return error_response(404, "not_found");
	const auto& id = parts[1];
	if (post && parts.size() == 3 && parts[2] == "steps") {
		const auto input = body(append_schema());
		return input ? json_response(201, Json{{"step", service.append_step(id, *input)}}) : error_response(400, "invalid_step");
	}
	if (request.method == "PATCH" && parts.size() == 4 && parts[2] == "steps") {
		const auto input = body(patch_schema());
		if (!input) return error_response(400, "invalid_step");
		return json_response(200, Json{{"step", service.update_step(id, parts[3], input->contains("status") ? std::optional(input->at("status").get<std::string>()) : std::nullopt,
			input->contains("handoff_note") ? std::optional(input->at("handoff_note")) : std::nullopt)}});
	}
	if (post && parts.size() == 5 && parts[2] == "steps" && parts[4] == "decisions") {
		const auto input = body(decision_schema());
		return input ? json_response(201, service.request_decision(id, parts[3], *input)) : error_response(400, "invalid_decision");
	}
	if (post && parts.size() == 3 && parts[2] == "plan") {
		const auto input = body(plan_schema());
		if (!input) return error_response(400, "invalid_plan");
		const auto result = service.submit_plan(id, *input);
		return result ? json_response(201, *result) : error_response(404, "plan_step_not_found");
	}
	if (post && parts.size() == 4 && parts[2] == "plan" && parts[3] == "action") {
		const auto input = body(plan_action_schema());
		if (!input) return error_response(400, "invalid_action");
		const auto step = service.decide_plan(id, *input);
		return step ? json_response(200, Json{{"step", *step}}) : error_response(404, "plan_step_not_found");
	}
	return error_response(404, "not_found");
}

} // namespace

std::optional<ServerResponse> handle_director(const DirectorRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, "/v1/director");
	if (!rest) return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (!deps.service) return error_response(503, "director_unavailable");
	if (!is_read(request) && !deps.write_enabled) return error_response(503, "director_disabled");
	try {
		const auto parts = path_segments(*rest);
		return is_read(request) ? read(*deps.service, request, parts) : write(*deps.service, request, parts);
	} catch (const director::NotFound&) {
		return error_response(404, "not_found");
	} catch (const director::InvalidTransition&) {
		return error_response(409, "invalid_transition");
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("director failed: ") + error.what());
		return error_response(500, "internal_error");
	}
}

} // namespace concordia::http
