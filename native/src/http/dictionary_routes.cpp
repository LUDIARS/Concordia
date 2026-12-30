// Domain: http-interface
#include "http/dictionary_routes.hpp"

#include "dictionary/rules.hpp"
#include "http/admin_guard.hpp"
#include "http/sharing_routes.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "org/registry.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 1024 * 1024;

std::optional<std::string> query_value(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}
std::optional<std::string> trimmed_query(const ServerRequest& request, std::string_view name) {
	const auto value = lapilli::text::js_trim(query_value(request, name).value_or(""));
	return value.empty() ? std::nullopt : std::optional(value);
}

Json parsed_or_text(const Json& stored) {
	if (!stored.is_string()) return stored;
	const auto parsed = lapilli::json::try_parse(stored.get<std::string>());
	return parsed ? *parsed : stored;
}

std::int64_t now_sec(const DictionaryRouteDeps& deps) {
	const auto now = deps.clock.now_ms();
	return now / 1000;
}

// ---- 共通ルール ----

Json policy_json(Json row) {
	if (!row.is_object()) return row;
	row["enabled"] = row.at("enabled") == 1;
	row["builtin"] = row.at("builtin") == 1;
	return row;
}

const zod::Type& policy_create_schema() {
	const auto scope = [] { return zod::string().trim().min(1).max(200).nullable().optional(); };
	static const zod::Type kSchema = zod::object({{"kind", zod::enumeration({"allow", "block"})}, {"title", zod::string().max(120).optional()},
		{"description", zod::string().min(1).max(8000)}, {"enabled", zod::boolean().optional()}, {"sort_order", zod::number().integer().optional()},
		{"team_id", scope()}, {"department_id", scope()}})
		.refine([](const Json& rule) { return rule.value("team_id", Json()).is_null() || rule.value("department_id", Json()).is_null(); },
			"team_id and department_id are mutually exclusive", {"department_id"});
	return kSchema;
}
const zod::Type& policy_patch_schema() {
	static const zod::Type kSchema = zod::object({{"kind", zod::enumeration({"allow", "block"}).optional()}, {"title", zod::string().max(120).optional()},
		{"description", zod::string().min(1).max(8000).optional()}, {"enabled", zod::boolean().optional()}, {"sort_order", zod::number().integer().optional()}});
	return kSchema;
}

std::optional<ServerResponse> policies(const DictionaryRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	if (parts.empty() && is_read(request)) {
		dictionary::PolicyQuery query;
		query.include_disabled = query_value(request, "all") == "1";
		query.team_id = trimmed_query(request, "team_id");
		query.department_id = trimmed_query(request, "department_id");
		query.all_scopes = query_value(request, "scope") == "all";
		Json rules = Json::array();
		for (auto& row : dictionary::list_policies(store, query)) rules.push_back(policy_json(std::move(row)));
		return json_response(200, Json{{"rules", std::move(rules)}});
	}
	if (parts.empty() && request.method == "POST") {
		const auto parsed = policy_create_schema().parse(zod::read_body(request, kBodyLimit));
		if (!parsed.ok()) return parsed.invalid_body_response();
		return json_response(201, Json{{"rule", policy_json(dictionary::create_policy(store, deps.clock, *parsed.value))}});
	}
	if (parts.size() != 1) return std::nullopt;
	if (request.method == "PATCH") {
		const auto current = dictionary::find_policy(store, parts[0]);
		if (!current) return error_response(404, "not_found");
		const auto parsed = policy_patch_schema().parse(zod::read_body(request, kBodyLimit));
		if (!parsed.ok()) return parsed.invalid_body_response();
		return json_response(200, Json{{"rule", policy_json(dictionary::update_policy(store, deps.clock, *current, *parsed.value))}});
	}
	if (request.method != "DELETE") return std::nullopt;
	if (const auto reason = dictionary::remove_policy(store, parts[0])) return error_response(*reason == "not_found" ? 404 : 409, *reason);
	return json_response(200, Json{{"ok", true}});
}

// ---- 運用ルール ----

zod::ObjectType::Shape rule_fields(bool patch) {
	const auto needed = [patch](const zod::Type& type) { return patch ? type.optional() : type; };
	const auto text = [] { return zod::string().nullable().optional(); };
	return {{"description", text()}, {"trigger_type", needed(zod::enumeration({"tick", "event"}))},
		{"tick_sec", zod::number().integer().min(5).max(86400).nullable().optional()}, {"event_kind", text()}, {"conditions", zod::array(zod::unknown()).optional()},
		{"instructions", needed(zod::string().min(1).max(4000))}, {"target", text()}, {"cooldown_sec", zod::number().integer().min(0).max(86400).optional()}};
}
//英数字で始まる、英数字と . _ - の並び (空は長さの検査が断る)
bool is_rule_id(std::string_view text) {
	const auto word = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
	return text.empty() || (word(text[0]) && std::all_of(text.begin(), text.end(), [&](char c) { return word(c) || c == '.' || c == '_' || c == '-'; }));
}

//TS 版の型の鍵の順 (断るときの文言が同じ順に並ぶように)
const zod::Type& rule_input_schema() {
	static const zod::Type kSchema = [] {
		//配る先の Nexus と、提案を受ける口 (is_share_name) が読める形だけ。前からある名前はそのまま直せる
		zod::ObjectType::Shape shape = {{"id", zod::string().min(1).max(64).regex(is_rule_id)}};
		for (auto& field : rule_fields(false)) shape.push_back(std::move(field));
		shape.emplace_back("enabled", zod::boolean().optional());
		shape.emplace_back("config_version", zod::any_of({zod::literal(1), zod::literal(2)}).optional());
		shape.emplace_back("action_config", zod::record(zod::unknown()).nullable().optional());
		shape.emplace_back("subsidiary_id", zod::string().min(1).max(64).nullable().optional());
		return zod::object(std::move(shape));
	}();
	return kSchema;
}
const zod::Type& rule_patch_schema() {
	static const zod::Type kSchema = [] {
		zod::ObjectType::Shape shape = {{"subsidiary_id", zod::string().min(1).max(64).nullable().optional()}, {"expected_revision", zod::number().integer().min(1).optional()}};
		for (auto& field : rule_fields(true)) shape.push_back(std::move(field));
		shape.emplace_back("config_version", zod::any_of({zod::literal(1), zod::literal(2)}).optional());
		shape.emplace_back("action_config", zod::record(zod::unknown()).nullable().optional());
		return zod::object(std::move(shape));
	}();
	return kSchema;
}
const zod::Type& rollback_schema() {
	static const zod::Type kSchema = zod::object({{"expected_revision", zod::number().integer().min(1)}, {"to_revision", zod::number().integer().min(1)}});
	return kSchema;
}

Json rule_json(const Json& row) {
	Json out = row;
	const bool patrol = row.at("execution_mode") == "patrol";
	std::string reason = "legacy-observe (投稿しない旧 rule)";
	if (!row.at("removed_at").is_null()) reason = "removed";
	else if (patrol) reason = "patrol (C++ 版の Cc は巡回を動かさない)";
	out["conditions"] = parsed_or_text(row.at("conditions"));
	out["enabled"] = row.at("enabled") != 0;
	out["action_config"] = parsed_or_text(row.at("action_config"));
	out["effective_config"] = nullptr;
	out["readiness"] = Json{{"runnable", false}, {"reason", reason}};
	out["last_run"] = nullptr;
	return out;
}

ServerResponse rule_response(const Json& row) { return json_response(200, Json{{"rule", rule_json(row)}}); }
ServerResponse review_failed(const std::string& reason) { return json_response(422, Json{{"error", "rule_review_failed"}, {"reason", reason}}); }
ServerResponse conflict(const Json& revision) { return json_response(409, Json{{"error", "revision_conflict"}, {"revision", revision}}); }

std::optional<ServerResponse> owner_rejection(const DictionaryRouteDeps& deps, const Json& owner) {
	const auto id = owner.is_string() ? owner.get<std::string>() : std::string();
	if (id.empty() || (deps.registry && org::find_subsidiary(*deps.registry, id))) return std::nullopt;
	return json_response(400, Json{{"error", "invalid_subsidiary"}, {"reason", "unknown subsidiary: " + id}});
}

//本文のうち書ける列を rule に重ねる。conditions は文字列にして持つ
void apply_rule_input(Json& rule, const Json& input) {
	for (const char* key : {"description", "trigger_type", "tick_sec", "event_kind", "instructions", "target", "cooldown_sec", "config_version", "subsidiary_id"}) {
		if (input.contains(key)) rule[key] = input.at(key);
	}
	if (input.contains("conditions")) rule["conditions"] = lapilli::json::stringify(input.at("conditions"));
	//ここに来るのは config_version=1 だけ (2 は先に断る)
	rule["execution_mode"] = "legacy-observe";
	rule["action_config"] = nullptr;
}

ServerResponse create_rule(const DictionaryRouteDeps& deps, const ServerRequest& request) {
	auto& store = *deps.store;
	const auto parsed = rule_input_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return parsed.message_response();
	const auto& input = *parsed.value;
	const auto id = input.at("id").get<std::string>();
	if (dictionary::find_rule(store, id)) return error_response(409, "id already exists; use PATCH /:id to update");
	if (input.value("config_version", 1) == 2) return error_response(503, "patrol_unavailable");
	Json rule{{"id", id}, {"description", nullptr}, {"trigger_type", nullptr}, {"tick_sec", nullptr}, {"event_kind", nullptr}, {"conditions", "[]"}, {"instructions", nullptr},
		{"target", nullptr}, {"cooldown_sec", 60}, {"config_version", 1}, {"subsidiary_id", nullptr}};
	apply_rule_input(rule, input);
	if (auto rejected = owner_rejection(deps, rule.at("subsidiary_id"))) return *rejected;
	const auto now = now_sec(deps);
	if (const auto reason = dictionary::review_rule(rule)) {
		dictionary::log_rule(store, now, id, "error", "rejected by review: " + *reason);
		return review_failed(*reason);
	}
	const bool enabled = input.value("enabled", true);
	const auto row = dictionary::insert_rule(store, now, rule, enabled);
	dictionary::log_rule(store, now, id, "add", std::string(enabled ? "added via API (enabled)" : "proposed via API (disabled)") + " v1");
	return rule_response(row);
}

ServerResponse edit_rule(const DictionaryRouteDeps& deps, const ServerRequest& request, const std::string& id) {
	auto& store = *deps.store;
	const auto current = dictionary::find_rule(store, id);
	if (!current || !current->at("removed_at").is_null()) return error_response(404, "not_found");
	const auto parsed = rule_patch_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return parsed.message_response();
	const auto& patch = *parsed.value;
	const auto& revision = current->at("revision");
	const auto version = patch.value("config_version", current->at("config_version"));
	if ((current->at("config_version") == 2 || version == 2) && !patch.contains("expected_revision")) {
		return json_response(428, Json{{"error", "expected_revision_required"}, {"revision", revision}});
	}
	if (patch.contains("expected_revision") && patch.at("expected_revision") != revision) return conflict(revision);
	if (version == 2) return error_response(503, "patrol_unavailable");
	auto rule = *current;
	apply_rule_input(rule, patch);
	if (auto rejected = owner_rejection(deps, rule.at("subsidiary_id"))) return *rejected;
	const auto now = now_sec(deps);
	if (const auto reason = dictionary::review_rule(rule)) {
		dictionary::log_rule(store, now, id, "error", "edit rejected by review: " + *reason);
		return review_failed(*reason);
	}
	const auto updated = dictionary::revise_rule(store, now, id, revision.get<std::int64_t>(), rule, "edited");
	if (!updated) return conflict(dictionary::find_rule(store, id).value_or(Json::object()).value("revision", Json(nullptr)));
	dictionary::log_rule(store, now, id, "add", "edited via API (rev " + std::to_string(updated->at("revision").get<std::int64_t>()) + ")");
	return rule_response(*updated);
}

ServerResponse toggle_rule(const DictionaryRouteDeps& deps, const std::string& id) {
	auto& store = *deps.store;
	const auto current = dictionary::find_rule(store, id);
	if (!current || !current->at("removed_at").is_null()) return error_response(404, "not_found");
	const bool next = current->at("enabled") == 0;
	if (next) {
		if (current->at("config_version") == 2) return error_response(503, "patrol_unavailable");
		if (const auto reason = dictionary::review_rule(*current)) return review_failed(*reason);
	}
	const auto now = now_sec(deps);
	const auto row = dictionary::set_rule_enabled(store, now, *current, next);
	dictionary::log_rule(store, now, id, "add", std::string("toggle: ") + (next ? "enabled" : "disabled"));
	return rule_response(row);
}

ServerResponse rollback_rule(const DictionaryRouteDeps& deps, const ServerRequest& request, const std::string& id) {
	auto& store = *deps.store;
	const auto current = dictionary::find_rule(store, id);
	if (!current || !current->at("removed_at").is_null()) return error_response(404, "not_found");
	const auto parsed = rollback_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return parsed.message_response();
	const auto& revision = current->at("revision");
	if (parsed.value->at("expected_revision") != revision) return conflict(revision);
	const auto to = parsed.value->at("to_revision").get<std::int64_t>();
	const auto target = dictionary::rule_version(store, id, to);
	if (!target) return error_response(404, "revision_not_found");
	auto rule = lapilli::json::parse(target->at("snapshot").get<std::string>());
	if (rule.at("config_version") == 2) return error_response(503, "patrol_unavailable");
	rule["id"] = id;
	if (const auto reason = dictionary::review_rule(rule)) return review_failed(*reason);
	const auto now = now_sec(deps);
	const auto note = "rollback to rev " + std::to_string(to);
	//有効・無効と持ち主は戻さない (定義だけを戻す)
	const auto updated = dictionary::revise_rule(store, now, id, revision.get<std::int64_t>(), rule, note);
	if (!updated) return conflict(dictionary::find_rule(store, id).value_or(Json::object()).value("revision", Json(nullptr)));
	dictionary::log_rule(store, now, id, "add", note + " (now rev " + std::to_string(updated->at("revision").get<std::int64_t>()) + ")");
	return rule_response(*updated);
}

std::optional<ServerResponse> rules(const DictionaryRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	const auto& method = request.method;
	if (parts.empty()) {
		if (method == "PUT") return create_rule(deps, request);
		if (!is_read(request)) return std::nullopt;
		dictionary::RuleQuery query;
		const auto subsidiary = query_value(request, "subsidiary_id").value_or("");
		query.head_office = query_value(request, "head_office") == "1";
		if (!subsidiary.empty()) query.subsidiary_id = subsidiary;
		if (query.head_office && query.subsidiary_id) return error_response(400, "subsidiary_id and head_office are exclusive");
		Json list = Json::array();
		for (const auto& row : dictionary::list_rules(store, query)) list.push_back(rule_json(row));
		return json_response(200, Json{{"rules", std::move(list)}});
	}
	if (parts.size() == 1 && is_read(request)) {
		if (parts[0] == "event-kinds") return json_response(200, Json{{"event_kinds", dictionary::known_event_kinds()}});
		if (parts[0] != "log") return std::nullopt;
		const auto raw = js_number(query_value(request, "limit").value_or("100"));
		const auto limit = raw && std::trunc(*raw) == *raw ? static_cast<std::int64_t>(std::clamp(*raw, 1.0, 200.0)) : 100;
		return json_response(200, Json{{"logs", dictionary::rule_logs(store, limit)}});
	}
	const auto& id = parts[0];
	if (parts.size() == 1 && method == "PATCH") return edit_rule(deps, request, id);
	if (parts.size() == 1 && method == "DELETE") {
		const auto body = zod::read_body(request, kBodyLimit);
		const auto reason = org::text_of(body, "reason");
		const auto now = now_sec(deps);
		if (!dictionary::remove_rule(store, now, id, reason)) return error_response(404, "not_found");
		dictionary::log_rule(store, now, id, "remove", reason);
		return json_response(200, Json{{"ok", true}});
	}
	if (parts.size() != 2) return std::nullopt;
	if (method == "POST" && parts[1] == "toggle") return toggle_rule(deps, id);
	if (method == "POST" && parts[1] == "rollback") return rollback_rule(deps, request, id);
	if (!is_read(request) || parts[1] != "versions") return std::nullopt;
	Json versions = Json::array();
	for (const auto& row : dictionary::rule_versions(store, id)) {
		versions.push_back(Json{{"revision", row.at("revision")}, {"actor", row.at("actor")}, {"note", row.at("note")}, {"created_at", row.at("created_at")},
			{"snapshot", parsed_or_text(row.at("snapshot"))}});
	}
	return json_response(200, Json{{"versions", std::move(versions)}});
}

// ---- スキル ----

const zod::Type& snapshot_schema() {
	static const zod::Type kSchema = zod::object({{"repo_origin", zod::string().nullable().optional()}, {"repo_path", zod::string().min(1)},
		{"skill_name", zod::string().min(1).max(64)}, {"content", zod::string().min(0).max(200000)},
		{"source", zod::enumeration({"setup", "self-update", "external", "hook"}).default_value("hook")}});
	return kSchema;
}

Json snapshot_json(const Json& row) {
	Json out = row;
	const auto content = row.at("content").get<std::string>();
	out.erase("content");
	out["poison_reasons"] = parsed_or_text(row.at("poison_reasons"));
	out["growth_notes"] = parsed_or_text(row.at("growth_notes"));
	out["content_preview"] = lapilli::text::js_length(content) > 1500 ? lapilli::text::js_slice(content, 0, 1500) + "…" : content;
	return out;
}
Json snapshots_json(const std::vector<Json>& rows) {
	Json out = Json::array();
	for (const auto& row : rows) out.push_back(snapshot_json(row));
	return out;
}

std::optional<ServerResponse> skills(const DictionaryRouteDeps& deps, const ServerRequest& request, const std::vector<std::string>& parts) {
	auto& store = *deps.store;
	const auto catalog = [&] { return deps.catalog ? deps.catalog->current() : Json{{"skills", Json::array()}, {"scanned_at", 0}, {"notes", Json::array()}}; };
	if (parts.empty()) {
		if (!is_read(request)) return std::nullopt;
		const auto listed = catalog();
		return json_response(200, Json{{"skills", snapshots_json(dictionary::latest_skills(store))}, {"catalog", listed.at("skills")}, {"catalog_scanned_at", listed.at("scanned_at")}});
	}
	if (parts.size() != 1) return std::nullopt;
	if (parts[0] == "catalog" && is_read(request)) return json_response(200, catalog());
	if (parts[0] == "refresh" && request.method == "POST") return json_response(200, deps.catalog ? deps.catalog->refresh() : catalog());
	if (parts[0] == "history" && is_read(request)) {
		const auto repo = query_value(request, "repo_path").value_or("");
		if (repo.empty()) return error_response(400, "repo_path required");
		return json_response(200, Json{{"history", snapshots_json(dictionary::skill_history(store, repo, query_value(request, "skill_name").value_or("concordia")))}});
	}
	if (parts[0] != "snapshot" || request.method != "POST") return std::nullopt;
	const auto parsed = snapshot_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return parsed.message_response();
	const auto result = dictionary::record_skill(store, now_sec(deps), *parsed.value);
	if (!result.changed) return json_response(200, Json{{"skipped", "no_change"}, {"snapshot", snapshot_json(result.row)}});
	return json_response(200, Json{{"snapshot", snapshot_json(result.row)}});
}

using Handler = std::optional<ServerResponse> (*)(const DictionaryRouteDeps&, const ServerRequest&, const std::vector<std::string>&);

} // namespace

std::optional<ServerResponse> handle_dictionary(const DictionaryRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	static constexpr std::pair<std::string_view, Handler> kRoots[] = {{"/v1/harness-rules", policies}, {"/v1/rules", rules}, {"/v1/skills", skills}};
	for (const auto& [root, handler] : kRoots) {
		const auto rest = path_below(request.path, root);
		if (!rest) continue;
		if (!deps.org_mode) return json_response(404, Json{{"error", "not_found"}, {"detail", "organization features are not registered in solo mode"}});
		if (auto refused = admin_rejection(request, context)) return refused;
		if (!deps.store) return error_response(503, "dictionary_unavailable");
		if (!is_read(request) && !deps.write_enabled) return error_response(503, "org_write_disabled");
		//ルールは各自へ配るので、明らかな鍵の形は保存しない (計画の決定 71)
		if (!is_read(request) && root != "/v1/skills") {
			if (auto refused = sharing::secret_rejection(zod::read_body(request, kBodyLimit))) return refused;
		}
		return handler(deps, request, path_segments(*rest));	//写していない口は後ろの理由付き 404 へ
	}
	return std::nullopt;
}

} // namespace concordia::http
