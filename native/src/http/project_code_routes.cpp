// Domain: http-interface
#include "http/project_code_routes.hpp"

#include "projects/views.hpp"

#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <exception>
#include <string>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kPrefix = "/v1/project-codes";

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse ok(const Json& body) {
	return ServerResponse::json(200, lapilli::json::stringify(body));
}

//path の 1 区間 (Hono と同じく percent を戻し、戻せない並びはそのまま)
std::string path_param(std::string_view raw) {
	const auto decoded = lapilli::url::decode_uri_component(raw);
	return decoded ? *decoded : std::string(raw);
}

//管理の一覧。Revisor の登録が分かれば、食い違う写しを先に直す
ServerResponse admin_list(const ProjectCodeRouteDeps& deps) {
	const auto rows = deps.repo->list();
	const auto records = deps.revisor ? deps.revisor->read() : std::nullopt;
	const auto answer = [&](Json listing) {
		if (deps.org) org::add_assignments(*deps.org, listing);
		return ok(listing);
	};
	if (!records) return answer(projects::admin_json(rows, deps.repo->renamed_from()));
	projects::RevisorStates states;
	for (const auto& row : rows) {
		const auto* record = pr::find_repository_record(*records, row);
		projects::RevisorState state;
		if (record) state = {true, record->workflow.value_or("revisor")};
		if (deps.repair_workflow && state.workflow != row.revisor_workflow) deps.repair_workflow(row.code, state.workflow);
		states.emplace(row.code, std::move(state));
	}
	return answer(projects::admin_json(rows, deps.repo->renamed_from(), states));
}

} // namespace

std::optional<ServerResponse> handle_project_codes(const ProjectCodeRouteDeps& deps, const ServerRequest& request, const RequestContext&) {
	const std::string_view path = request.path;
	if (path.substr(0, kPrefix.size()) != kPrefix) return std::nullopt;
	const std::string_view rest = path.substr(kPrefix.size());
	if (!rest.empty() && rest.front() != '/') return std::nullopt;

	enum class Kind { list, admin, origin, unknown };
	Kind kind = Kind::unknown;
	std::string_view raw_code;
	if (rest.empty()) {
		kind = Kind::list;
	} else if (rest == "/admin") {
		kind = Kind::admin;
	} else {
		constexpr std::string_view tail = "/origin";
		const std::string_view middle = rest.substr(1);
		if (middle.size() > tail.size() && middle.substr(middle.size() - tail.size()) == tail) {
			raw_code = middle.substr(0, middle.size() - tail.size());
			if (raw_code.find('/') == std::string_view::npos) kind = Kind::origin;
		}
	}
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (!read) return error(405, "method_not_allowed");
	if (kind == Kind::unknown) return error(404, "not_found");
	if (deps.repo == nullptr) return error(503, "project_codes_unavailable");
	try {
		switch (kind) {
		case Kind::list:
			return ok(projects::list_json(deps.repo->list()));
		case Kind::admin:
			return admin_list(deps);
		case Kind::origin: {
			const std::string code = path_param(raw_code);
			if (!projects::is_project_code_syntax(code)) return error(400, "invalid_project_code");
			const auto row = deps.repo->find_by_code(code);
			if (!row) return error(404, "project_code_not_found");
			return ok(projects::origin_view_json(*row));
		}
		case Kind::unknown:
			break;
		}
	} catch (const std::exception&) {
		return error(500, "project_codes_unreadable");
	}
	return error(404, "not_found");
}

} // namespace concordia::http
