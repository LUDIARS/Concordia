// Domain: http-interface
// 差し込みの文の口。説明は sharing_routes.hpp。
#include "dictionary/inject_editor.hpp"
#include "http/admin_guard.hpp"
#include "http/sharing_routes.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"

#include <algorithm>
#include <cmath>
#include <concepts>

namespace concordia::http::sharing {

using dictionary::InjectEditor;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kSourceBodyLimit = 128 * 1024;
constexpr std::size_t kManualBodyLimit = 1024 * 1024;

InjectEditor editor(const SharingRouteDeps& deps) { return {*deps.store, deps.clock, deps.write_enabled}; }

zod::ObjectType::Shape expected_shape() {
	return {{"expected_revision", zod::string().length(64)}, {"expected_version_id", zod::number().integer().positive().nullable().optional()}};
}
const zod::Type& write_schema() {
	static const zod::Type kSchema = zod::object({{"content", zod::string()}}).extend(expected_shape()).strict();
	return kSchema;
}
const zod::Type& restore_schema() {
	static const zod::Type kSchema = zod::object(expected_shape()).strict();
	return kSchema;
}
const zod::Type& resolve_schema() {
	static const zod::Type kSchema = zod::object(expected_shape()).extend({{"operation_id", zod::string().uuid()}}).strict();
	return kSchema;
}

InjectEditor::Expected expected_of(const Json& body) {
	const auto version = body.value("expected_version_id", Json(nullptr));
	return {body.at("expected_revision").get<std::string>(), version.is_null() ? std::nullopt : std::optional(version.get<std::int64_t>())};
}

ServerResponse source_error(const dictionary::InjectError& error) {
	Json body{{"error", error.what()}};
	if (error.status == 409) body["source"] = error.detail;
	else if (error.status == 400 && !error.detail.is_null()) body["detail"] = error.detail;
	return json_response(error.status, body);
}

//Number(text) が正の整数なら
std::optional<std::int64_t> positive(const std::string& text) {
	const auto value = js_number(text);
	if (!value || std::trunc(*value) != *value || *value < 1 || *value > 9007199254740991.0) return std::nullopt;
	return static_cast<std::int64_t>(*value);
}

const char* label_of(const std::string& id) {
	static constexpr std::pair<std::string_view, const char*> kLabels[] = {{"session", "セッション"}, {"delegation", "委託"}, {"rules", "関連ルール"}, {"startup", "起動"},
		{"normal", "通常"}, {"escalation", "エスカレーション"}, {"launch", "起動"}, {"implementation", "実装"}, {"parttimer", "パートタイマー"}, {"manual", "kind 別マニュアル"},
		{"template", "個別テンプレート"}, {"file", "参照ファイル"}};
	for (const auto& [key, label] : kLabels) {
		if (key == id) return label;
	}
	return nullptr;
}

ServerResponse list_sources(InjectEditor& injects) {
	const auto sources = injects.list();
	Json workflows = Json::array();
	for (const char* workflow : {"session", "delegation", "rules"}) {
		Json cases = Json::array();
		std::vector<std::string> seen;
		for (const auto& source : sources) {
			const auto id = source.at("case").get<std::string>();
			if (source.at("workflow") != Json(workflow) || std::find(seen.begin(), seen.end(), id) != seen.end()) continue;
			seen.push_back(id);
			const auto* label = label_of(id);
			cases.push_back(Json{{"id", id}, {"label", label ? label : id}});
		}
		workflows.push_back(Json{{"id", workflow}, {"label", label_of(workflow)}, {"cases", std::move(cases)}});
	}
	return json_response(200, Json{{"workflows", std::move(workflows)}, {"sources", sources}});
}

ServerResponse read_history(InjectEditor& injects, const ServerRequest& request, const std::string& id) {
	std::optional<std::int64_t> before;
	std::int64_t limit = 20;
	if (const auto raw = query_value(request, "before")) {
		before = positive(*raw);
		if (!before) return error_response(400, "invalid_pagination");
	}
	if (const auto raw = query_value(request, "limit")) {
		const auto parsed = positive(*raw);
		if (!parsed || *parsed > 50) return error_response(400, "invalid_pagination");
		limit = *parsed;
	}
	return json_response(200, injects.history(id, before, limit));
}

template <std::invocable<const Json&> F>
ServerResponse with_body(const SharingRouteDeps& deps, const ServerRequest& request, const zod::Type& schema, F&& run) {
	const auto parsed = schema.parse(zod::read_body(request, kSourceBodyLimit));
	if (!parsed.ok()) return parsed.invalid_body_response();
	if (parsed.value->contains("content")) {
		if (auto rejected = secret_rejection(parsed.value->at("content"))) return *rejected;
	}
	Json source = run(*parsed.value);
	sync_now(deps, "admin");
	return json_response(200, Json{{"source", std::move(source)}});
}

} // namespace

std::optional<ServerResponse> inject_manuals(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts) {
	auto injects = editor(deps);
	if (parts.empty() && is_read(request)) return json_response(200, Json{{"manuals", injects.manuals()}});
	if (parts.size() != 1 || request.method != "PUT") return std::nullopt;
	const auto& kinds = dictionary::manual_kinds();
	if (std::find(kinds.begin(), kinds.end(), parts[0]) == kinds.end()) return json_response(400, Json{{"error", "unknown_kind"}, {"kinds", kinds}});
	static const zod::Type kSchema = zod::object({{"content", zod::string()}});
	const auto parsed = kSchema.parse(zod::read_body(request, kManualBodyLimit));
	if (!parsed.ok()) return parsed.invalid_body_response();
	const auto content = parsed.value->at("content").get<std::string>();
	if (content.size() > dictionary::kInjectMaxBytes) return json_response(400, Json{{"error", "content_too_large"}, {"max_bytes", dictionary::kInjectMaxBytes}});
	if (auto rejected = secret_rejection(parsed.value->at("content"))) return rejected;
	auto manual = injects.put_manual(parts[0], content);
	sync_now(deps, "admin");
	return json_response(200, Json{{"manual", std::move(manual)}});
}

std::optional<ServerResponse> inject_sources(const SharingRouteDeps& deps, const ServerRequest& request, const Parts& parts) {
	if (request.body.size() > kSourceBodyLimit) return error_response(413, "request_too_large");
	auto injects = editor(deps);
	const bool read = is_read(request);
	const bool post = request.method == "POST";
	if (parts.empty()) return read ? std::optional(list_sources(injects)) : std::nullopt;
	const auto& id = parts[0];
	try {
		if (parts.size() == 1 && read) return json_response(200, Json{{"source", injects.get(id)}});
		if (parts.size() == 1 && request.method == "PUT") {
			return with_body(deps, request, write_schema(), [&](const Json& body) { return injects.put(id, body.at("content").get<std::string>(), expected_of(body)); });
		}
		if (parts.size() == 2 && parts[1] == "restore" && post) {
			return with_body(deps, request, restore_schema(), [&](const Json& body) { return injects.restore_default(id, expected_of(body)); });
		}
		if (parts.size() < 2 || parts[1] != "history") return std::nullopt;
		if (parts.size() == 2 && read) return read_history(injects, request, id);
		if (parts.size() == 4 && parts[2] == "file-outcome" && parts[3] == "resolve" && post) {
			return with_body(deps, request, resolve_schema(),
				[&](const Json& body) { return injects.resolve_file_outcome(id, body.at("operation_id").get<std::string>(), expected_of(body)); });
		}
		const bool one = parts.size() == 3 && read;
		if (!one && !(parts.size() == 4 && parts[3] == "restore" && post)) return std::nullopt;
		const auto version = positive(parts[2]);
		if (!version) return error_response(400, "invalid_version");
		if (one) return json_response(200, injects.history_version(id, *version));
		return with_body(deps, request, restore_schema(), [&](const Json& body) { return injects.restore_version(id, *version, expected_of(body)); });
	} catch (const dictionary::InjectError& error) {
		return source_error(error);
	}
}

} // namespace concordia::http::sharing
