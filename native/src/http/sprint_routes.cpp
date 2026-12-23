#include "http/sprint_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 5 * 1024 * 1024;

bool is_fingerprint(std::string_view text) {
	return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

//^\/tasks\/planning(?:[/?#]|$) で、逆斜線と改行を含まない
bool is_planning_path(const Json& value) {
	constexpr std::string_view kRoot = "/tasks/planning";
	const auto& path = value.get_ref<const std::string&>();
	if (!path.starts_with(kRoot) || path.find_first_of("\\\r\n") != std::string::npos) return false;
	return path.size() == kRoot.size() || std::string_view("/?#").find(path[kRoot.size()]) != std::string_view::npos;
}

const zod::Type& projection_schema() {
	const auto id = [] { return zod::string().min(1).max(200); };
	static const zod::Type kSchema = zod::object({{"version", zod::literal(1)}, {"dialogueKey", zod::string().min(1).max(420)}, {"teamId", id()}, {"sprintId", id()},
		{"sprintName", zod::string().trim().min(1).max(200)}, {"phase", zod::enumeration({"planning", "implementation", "acceptance", "retrospective", "next_planning"})},
		{"revision", zod::number().integer().positive()}, {"sourceFingerprint", zod::string().regex(is_fingerprint)}, {"held", zod::boolean()}, {"closed", zod::boolean()},
		{"reason", zod::string().max(4000)}, {"summary", zod::string().max(24000)}, {"taskIds", zod::array(id(), std::nullopt, 5000)},
		{"actioPath", zod::string().max(1000).refine(is_planning_path, "approved planning path required")}}).strict()
		.refine([](const Json& p) {
			return p.at("dialogueKey") == "actio:" + p.at("teamId").get<std::string>() + ":" + p.at("sprintId").get<std::string>();
		}, "dialogue identity mismatch");
	return kSchema;
}

const zod::Type& acknowledgement_schema() {
	static const zod::Type kSchema = zod::object({{"outcome", zod::enumeration({"applied", "rejected"})}, {"reason", zod::string().trim().min(1).max(4000)}}).strict();
	return kSchema;
}

bool is_local_service(const ServerRequest& request) {
	if (!federation::is_loopback_address(request.remote_address)) return false;
	static constexpr std::array<std::string_view, 5> kForwarded = {"origin", "sec-fetch-site", "forwarded", "x-forwarded-for", "cf-connecting-ip"};
	return std::none_of(kForwarded.begin(), kForwarded.end(), [&](std::string_view name) { return request.header(name).value_or("") != ""; });
}

std::int64_t event_limit(const ServerRequest& request) {
	const auto text = lapilli::url::query_get(lapilli::url::parse_query(request.query), "limit");
	if (!text) return 100;
	const auto trimmed = lapilli::text::js_trim(*text);
	try {
		std::size_t used = 0;
		const double value = trimmed.empty() ? 0 : std::stod(trimmed, &used);
		if (used != trimmed.size() || std::floor(value) != value) return 100;
		return static_cast<std::int64_t>(std::clamp(value, 1.0, 100.0));
	} catch (const std::exception&) {
		return 100;
	}
}

ServerResponse board(sprints::Ledger& ledger) {
	Json rows = Json::array();
	for (const auto& dialogue : ledger.list()) {
		const auto& p = dialogue.projection;
		rows.push_back(Json{{"dialogue_key", p.at("dialogueKey")}, {"team_id", p.at("teamId")}, {"sprint_id", p.at("sprintId")}, {"sprint_name", p.at("sprintName")},
			{"phase", p.at("phase")}, {"held", p.at("held")}, {"closed", p.at("closed")}, {"task_count", p.at("taskIds").size()},
			{"summary", lapilli::text::js_slice(dialogue.text("summary"), 0, 600)}, {"actio_path", p.at("actioPath")}, {"revision", p.at("revision")}});
	}
	return json_response(200, Json{{"sprints", std::move(rows)}});
}

ServerResponse acknowledge(sprints::Ledger& ledger, const ServerRequest& request, const std::string& id) {
	const auto value = acknowledgement_schema().parse(zod::read_body(request, kBodyLimit));
	if (!value.ok()) return error_response(400, "invalid acknowledgement");
	if (!ledger.event(id)) return error_response(404, "event not found");
	ledger.acknowledge(id, *value.value);
	return json_response(200, Json{{"ok", true}});
}

ServerResponse publish(sprints::Ledger& ledger, const ServerRequest& request, const std::string& key) {
	const auto value = projection_schema().parse(zod::read_body(request, kBodyLimit));
	if (!value.ok() || value.value->at("dialogueKey") != key) return error_response(400, "invalid sprint projection");
	return json_response(200, Json{{"dialogue", sprints::receipt(ledger.publish(*value.value))}});
}

std::optional<ServerResponse> service(const SprintRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	const bool events = !parts.empty() && parts[0] == "events";
	const bool read = is_read(request) && parts.size() == 1;
	const bool ack = request.method == "POST" && events && parts.size() == 3 && parts[2] == "ack";
	const bool put = request.method == "PUT" && parts.size() == 1;
	if (!read && !ack && !put) return std::nullopt;
	auto& ledger = *deps.ledger;
	if (read && events) return json_response(200, Json{{"events", ledger.pending_events(event_limit(request))}});
	if (read) {
		const auto dialogue = ledger.find(parts[0]);
		return dialogue ? json_response(200, Json{{"dialogue", sprints::receipt(*dialogue)}}) : error_response(404, "dialogue not found");
	}
	if (!deps.write_enabled) return error_response(503, "sprint_dialogues_disabled");
	return ack ? acknowledge(ledger, request, parts[1]) : publish(ledger, request, parts[0]);
}

} // namespace

std::optional<ServerResponse> handle_sprints(const SprintRouteDeps& deps, const ServerRequest& request) {
	if (request.path == "/v1/control/sprints" && is_read(request)) return deps.ledger ? board(*deps.ledger) : error_response(503, "sprint_dialogues_unavailable");
	const auto rest = path_below(request.path, "/v1/sprint-dialogues");
	if (!rest) return std::nullopt;
	if (!is_local_service(request)) return error_response(403, "local service integration only");
	if (!deps.ledger) return error_response(503, "sprint_dialogues_unavailable");
	std::optional<ServerResponse> response;
	try {
		response = service(deps, request, path_segments(*rest));
	} catch (const sprints::DialogueConflict& error) {
		response = error_response(409, error.what());
	}
	if (response) response->headers.emplace_back("cache-control", "no-store");
	return response;
}

} // namespace concordia::http
