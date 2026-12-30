// Domain: http-interface
// ユースケースと人の訂正の口。説明は sharing_routes.hpp。
#include "dictionary/use_cases.hpp"
#include "http/admin_guard.hpp"
#include "http/sharing_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"

namespace concordia::http::sharing {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 1024 * 1024;

//^[a-z0-9]+(?:-[a-z0-9]+)*$
bool is_slug(std::string_view text) {
	bool word = false;
	for (const char c : text) {
		const bool letter = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (!letter && !(c == '-' && word)) return false;
		word = letter;
	}
	return word;
}

const zod::Type& use_case_schema(bool patch) {
	const auto build = [](bool optional) {
		const auto needed = [optional](const zod::Type& type) { return optional ? type.optional() : type; };
		std::vector<std::string> formats;
		for (const auto& format : dictionary::use_case_formats()) formats.push_back(format.at("key").get<std::string>());
		return zod::Type(zod::object({{"name", needed(zod::string().trim().min(1).max(100))}, {"slug", needed(zod::string().min(1).max(100).regex(is_slug))},
			{"format", needed(zod::enumeration(formats))}, {"summary", zod::string().max(2000).optional()}, {"work_mode", zod::enumeration({"edit", "read-only"}).optional()},
			{"pre_data", zod::string().max(50000).optional()}, {"use_requester_profile", zod::boolean().optional()}, {"intake_enabled", zod::boolean().optional()}}).strict());
	};
	static const zod::Type kCreate = build(false);
	static const zod::Type kPatch = build(true);
	return patch ? kPatch : kCreate;
}
const zod::Type& correction_schema(bool patch) {
	static const zod::Type kCreate = zod::object({{"subsidiary_id", zod::string().trim().min(1).max(120).nullable().optional()}, {"question", zod::string().max(4000).default_value("")},
		{"correction", zod::string().trim().min(1).max(8000)}, {"author", zod::string().max(200).default_value("")}}).strict();
	static const zod::Type kPatch = zod::object({{"question", zod::string().max(4000).optional()}, {"correction", zod::string().trim().min(1).max(8000).optional()},
		{"active", zod::boolean().optional()}}).strict();
	return patch ? kPatch : kCreate;
}

struct Body {
	Json value;
	std::optional<ServerResponse> rejection;
};
Body read_valid(const ServerRequest& request, const zod::Type& schema, const char* error) {
	const auto parsed = schema.parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return {nullptr, json_response(400, Json{{"error", error}, {"detail", parsed.flatten()}})};
	if (auto rejected = secret_rejection(*parsed.value)) return {nullptr, std::move(rejected)};
	return {*parsed.value, std::nullopt};
}

ServerResponse answer(const dictionary::UseCaseResult& result, int status) {
	if (!result.refusal) return json_response(status, Json{{"use_case", dictionary::use_case_json(result.row)}});
	Json body{{"error", result.refusal->error}};
	if (result.refusal->references) body["references"] = *result.refusal->references;
	return json_response(result.refusal->error == "use_case_not_found" ? 404 : 409, body);
}

std::optional<ServerResponse> corrections(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts) {
	auto& store = *deps.store;
	const auto& id = parts[0];
	if (parts.size() == 2 && (is_read(request) || request.method == "POST")) {
		if (!dictionary::find_use_case(store, id)) return error_response(404, "use_case_not_found");
		if (is_read(request)) {
			dictionary::CorrectionQuery query;
			const auto scope = query_value(request, "subsidiary_id");
			query.all_companies = !scope;
			if (scope && *scope != "hq") query.subsidiary_id = *scope;
			query.include_inactive = query_value(request, "include_inactive") == "1";
			return json_response(200, Json{{"corrections", dictionary::list_corrections(store, id, query)}});
		}
		auto body = read_valid(request, correction_schema(false), "invalid_correction");
		if (body.rejection) return std::move(body.rejection);
		return json_response(201, Json{{"correction", dictionary::create_correction(store, deps.clock, id, body.value)}});
	}
	if (parts.size() != 3 || (request.method != "PATCH" && request.method != "DELETE")) return std::nullopt;
	if (!dictionary::has_correction(store, id, parts[2])) return error_response(404, "correction_not_found");
	if (request.method == "DELETE") {
		dictionary::delete_correction(store, id, parts[2]);
		return json_response(200, Json{{"ok", true}});
	}
	auto body = read_valid(request, correction_schema(true), "invalid_correction");
	if (body.rejection) return std::move(body.rejection);
	return json_response(200, Json{{"correction", dictionary::update_correction(store, deps.clock, id, parts[2], body.value).value_or(Json(nullptr))}});
}

} // namespace

std::optional<ServerResponse> use_cases(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts) {
	auto& store = *deps.store;
	const auto& method = request.method;
	if (parts.empty()) {
		if (is_read(request)) {
			Json list = Json::array();
			for (const auto& row : dictionary::list_use_cases(store, query_value(request, "include_archived") == "1")) list.push_back(dictionary::use_case_json(row));
			return json_response(200, Json{{"use_cases", std::move(list)}});
		}
		if (method != "POST") return std::nullopt;
		auto body = read_valid(request, use_case_schema(false), "invalid_use_case");
		if (body.rejection) return std::move(body.rejection);
		return answer(dictionary::create_use_case(store, deps.clock, body.value), 201);
	}
	const auto& id = parts[0];
	if (parts.size() >= 2 && parts[1] == "corrections") return corrections(deps, request, parts);
	if (parts.size() == 2 && method == "POST" && (parts[1] == "archive" || parts[1] == "restore")) {
		return answer(dictionary::archive_use_case(store, deps.clock, id, parts[1] == "archive"), 200);
	}
	if (parts.size() != 1) return std::nullopt;
	if (is_read(request)) {
		if (id == "formats") return json_response(200, Json{{"formats", dictionary::use_case_formats()}});
		const auto row = dictionary::find_use_case(store, id);
		return row ? json_response(200, Json{{"use_case", dictionary::use_case_json(*row)}}) : error_response(404, "use_case_not_found");
	}
	if (method == "PATCH") {
		auto body = read_valid(request, use_case_schema(true), "invalid_use_case");
		if (body.rejection) return std::move(body.rejection);
		return answer(dictionary::update_use_case(store, deps.clock, id, body.value), 200);
	}
	if (method != "DELETE") return std::nullopt;
	const auto result = dictionary::delete_use_case(store, id);
	return result.refusal ? answer(result, 200) : json_response(200, Json{{"ok", true}});
}

} // namespace concordia::http::sharing
