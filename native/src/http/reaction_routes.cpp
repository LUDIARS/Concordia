// Domain: http-interface
#include "http/reaction_routes.hpp"

#include "admin/admin_settings.hpp"
#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "reactions/policy.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 256 * 1024;

const Json* member(const Json& body, const char* name) {
	if (!body.is_object()) return nullptr;
	const auto it = body.find(name);
	return it == body.end() ? nullptr : &*it;
}
std::string text_member(const Json& body, const char* name) {
	const auto* value = member(body, name);
	return value && value->is_string() ? value->get<std::string>() : std::string();
}

Json skill_entries(const Json& entries) {
	Json out = Json::array();
	for (const auto& entry : entries) {
		if (reactions::is_skill_entry(entry)) out.push_back(entry);
	}
	return out;
}

const zod::Type& upsert_schema() {
	static const zod::Type kSchema = zod::object({{"emoji", zod::string().trim().min(1).max(32)}, {"skill", zod::string().trim().min(1).max(64)},
		{"args", zod::string().trim().max(200).refine([](const Json& value) {
			return value.get_ref<const std::string&>().find_first_of(std::string("\r\n\0", 3)) == std::string::npos;
		}, "args must be a single line").optional()},
		{"mode", zod::enumeration({"inject", "headless"})}, {"model", zod::string().trim().max(64).optional()}, {"cwd", zod::string().trim().max(400).optional()},
		{"action", zod::string().trim().max(64).optional()}, {"label", zod::string().trim().max(80).optional()}}).strict();
	return kSchema;
}

ServerResponse bad_action() { return error_response(400, "body.action must be one of " + reactions::action_names()); }

class Handler {
public:
	Handler(const ReactionRouteDeps& deps, const ServerRequest& request) : deps_(deps), request_(request) {}

	ServerResponse status() const {
		if (!is_read(request_)) {
			static const zod::Type kSchema = zod::object({{"enabled", zod::boolean()}}).strict();
			const auto parsed = kSchema.parse(body());
			if (!parsed.ok()) return parsed.message_response();
			write([&](settings::ConfigOps& ops) { reactions::set_enabled(ops, parsed.value->at("enabled").get<bool>()); });
		}
		const auto stored = deps_.tables->snapshot();
		const bool enabled = admin::AdminSettings(stored, *deps_.env).reaction_workflow_enabled();
		const auto [discord, slack] = deps_.authorized();
		return json_response(200, Json{{"enabled", enabled}, {"readiness", reactions::readiness(enabled, discord, slack)}});
	}

	ServerResponse mappings() const {
		if (is_read(request_)) {
			Json names = Json::array();
			Json help = Json::object();
			for (const auto& action : reactions::actions()) {
				names.push_back(action.name);
				help[std::string(action.name)] = action.help();
			}
			return json_response(200, Json{{"defaults", reactions::default_emoji_map()}, {"overrides", overrides()}, {"actions", names}, {"action_help", help}});
		}
		const auto input = body();
		const auto emoji = lapilli::text::js_trim(text_member(input, "emoji"));
		const auto action = text_member(input, "action");
		if (emoji.empty()) return error_response(400, "body.emoji (string) required");
		if (reactions::is_reserved_non_action(emoji)) return error_response(400, "body.emoji is reserved as non-actionable");
		if (!reactions::find_action(action)) return bad_action();
		if (reactions::is_knowledge_emoji(emoji)) return error_response(400, "body.emoji is reserved for the knowledge flow");
		if (reactions::is_powershell_emoji(emoji) || reactions::is_fixed_policy(action)) return error_response(400, "powershell-run and its emoji are reserved");
		write([&](settings::ConfigOps& ops) { reactions::set_emoji_override(ops, emoji, action); });
		return json_response(200, Json{{"overrides", overrides()}});
	}

	ServerResponse remove_mapping(const std::string& emoji) const {
		write([&](settings::ConfigOps& ops) { reactions::remove_emoji_override(ops, emoji); });
		return json_response(200, Json{{"overrides", overrides()}});
	}

	ServerResponse policies() const {
		if (is_read(request_)) {
			const auto stored = reactions::action_policies(deps_.tables->snapshot());
			Json rows = Json::array();
			for (const auto& action : reactions::actions()) {
				const std::string name(action.name);
				rows.push_back(Json{{"action", name}, {"help", action.help()}, {"defaults", reactions::policy_defaults(name)}, {"override", stored.value(name, Json(nullptr))}});
			}
			return json_response(200, Json{{"actions", std::move(rows)}, {"capabilities", reactions::policy_capabilities()}});
		}
		const auto input = body();
		const auto action = text_member(input, "action");
		if (!reactions::find_action(action)) return bad_action();
		if (reactions::is_fixed_policy(action)) return error_response(400, "body.action has a fixed policy");
		Json patch = Json::object();
		if (const auto* subsidiary = member(input, "subsidiary")) {
			if (!subsidiary->is_null() && !subsidiary->is_boolean()) return error_response(400, "body.subsidiary must be boolean or null");
			patch["subsidiary"] = *subsidiary;
		}
		if (const auto* capability = member(input, "capability")) {
			const auto& known = reactions::policy_capabilities();
			const auto name = capability->is_string() ? capability->get<std::string>() : std::string();
			if (!capability->is_null() && name != "none" && std::find(known.begin(), known.end(), name) == known.end()) {
				return error_response(400, "body.capability must be none/session_spawn/merge_pr/kill_switch/session_end or null");
			}
			patch["capability"] = *capability;
		}
		write([&](settings::ConfigOps& ops) { reactions::set_action_policy(ops, action, patch); });
		return json_response(200, Json{{"overrides", reactions::action_policies(deps_.tables->snapshot())}});
	}

	ServerResponse skills() const {
		if (!is_read(request_)) return assign();
		const auto catalog = deps_.catalog->current();
		Json presets = reactions::presets();
		for (auto& preset : presets) preset["available"] = deps_.catalog->find(preset.at("skill").get<std::string>()).has_value();
		Json skills = Json::array();
		for (const auto& skill : catalog.at("skills")) {
			skills.push_back(Json{{"name", skill.at("name")}, {"description", skill.at("description")}, {"source", skill.at("source")}, {"rwf", skill.at("rwf")}});
		}
		return json_response(200, Json{{"path", deps_.entries->path()}, {"entries", skill_entries(deps_.entries->read())}, {"presets", std::move(presets)},
			{"skills", std::move(skills)}, {"scanned_at", catalog.at("scanned_at")}, {"notes", catalog.at("notes")}});
	}

	ServerResponse install_presets() const {
		const auto available = [this](const std::string& skill) { return deps_.catalog->find(skill).has_value(); };
		const auto updated = deps_.entries->update([&](const Json& existing) { return reactions::add_missing_presets(existing, available); });
		Json missing = Json::array();
		for (const auto& preset : reactions::presets()) {
			if (!available(preset.at("skill").get<std::string>())) missing.push_back(preset.at("skill"));
		}
		return json_response(200, Json{{"entries", skill_entries(updated)}, {"missing_skills", std::move(missing)}});
	}

	ServerResponse unassign(const std::string& emoji) const {
		const auto updated = deps_.entries->update([&](const Json& existing) { return reactions::without_skill(existing, emoji); });
		return json_response(200, Json{{"entries", skill_entries(updated)}});
	}

	ServerResponse migrate() const {
		if (deps_.catalog->current().at("scanned_at") == Json(0)) deps_.catalog->refresh();
		const auto seed = reactions::build_seed(deps_.catalog->current().at("skills"));
		deps_.entries->update([&](const Json& existing) { return reactions::merge_skills(existing, seed.at("entries")); });
		return json_response(200, Json{{"path", deps_.entries->path()}, {"migrated", seed.at("entries").size()}, {"entries", seed.at("entries")},
			{"uncovered", seed.at("uncovered")}, {"added", seed.at("added")}, {"notes", seed.at("notes")}});
	}

private:
	[[nodiscard]] Json body() const { return zod::read_body(request_, kBodyLimit); }
	[[nodiscard]] Json overrides() const { return reactions::emoji_overrides(deps_.tables->snapshot()); }
	void write(const std::function<void(settings::ConfigOps&)>& update) const { deps_.tables->transaction(update); }

	[[nodiscard]] ServerResponse assign() const {
		const auto parsed = upsert_schema().parse(body());
		if (!parsed.ok()) return parsed.message_response();
		const auto& input = *parsed.value;
		const auto emoji = input.at("emoji").get<std::string>();
		const auto action = text_member(input, "action");
		if (reactions::is_reserved_non_action(emoji)) return error_response(400, "body.emoji is reserved as non-actionable");
		if (input.contains("action") && !reactions::find_action(action)) return bad_action();
		if (reactions::is_knowledge_emoji(emoji)) return error_response(400, "body.emoji is reserved for the knowledge flow");
		if (reactions::is_powershell_emoji(emoji) || action == "powershell-run") return error_response(400, "powershell-run and its emoji are reserved");
		const auto builtin = reactions::classify(emoji);
		if (builtin && !action.empty() && action != *builtin) return error_response(400, "body.action must be " + *builtin + " for builtin emoji " + emoji);
		const auto skill = input.at("skill").get<std::string>();
		if (!deps_.catalog->find(skill)) return error_response(400, "unknown skill: " + skill);
		Json entry{{"kind", "skill"}, {"emoji", emoji}, {"skill", skill}, {"mode", input.at("mode")}};
		for (const char* field : {"args", "model", "cwd"}) entry[field] = text_member(input, field);
		entry["action"] = builtin.value_or(action);
		entry["label"] = text_member(input, "label");
		//空の項目は書くときの検査が落とす
		const auto updated = deps_.entries->update([&](const Json& existing) {
			auto kept = reactions::without_skill(existing, emoji);
			kept.push_back(entry);
			return kept;
		});
		return json_response(200, Json{{"entries", skill_entries(updated)}});
	}

	const ReactionRouteDeps& deps_;
	const ServerRequest& request_;
};

using Run = std::function<ServerResponse(const Handler&)>;

//無い道は nullptr
Run route(const std::string& name, const std::vector<std::string>& parts, const std::string& method) {
	const bool read = method == "GET" || method == "HEAD";
	const bool put = method == "PUT";
	if (name == "reaction-workflow" && parts.empty() && (read || put)) return &Handler::status;
	if (name == "reaction-mappings") {
		if (parts.empty() && (read || put)) return &Handler::mappings;
		if (parts.size() == 1 && method == "DELETE") return [emoji = parts[0]](const Handler& h) { return h.remove_mapping(emoji); };
	}
	if (name == "reaction-action-policies" && parts.empty() && (read || put)) return &Handler::policies;
	if (name == "reaction-skill-workflows") {
		if (parts.empty() && (read || put)) return &Handler::skills;
		if (parts.size() == 1 && parts[0] == "presets" && method == "POST") return &Handler::install_presets;
		if (parts.size() == 1 && method == "DELETE") return [emoji = parts[0]](const Handler& h) { return h.unassign(emoji); };
	}
	if (name == "migrate" && parts.size() == 1 && parts[0] == "migrate-builtin" && method == "POST") return &Handler::migrate;
	return nullptr;
}

} // namespace

std::optional<ServerResponse> handle_reactions(const ReactionRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	std::string name;
	std::optional<std::string> rest;
	for (const char* candidate : {"reaction-workflow", "reaction-mappings", "reaction-action-policies", "reaction-skill-workflows"}) {
		rest = path_below(request.path, std::string("/v1/admin/") + candidate);
		name = candidate;
		if (rest) break;
	}
	if (!rest) {
		rest = path_below(request.path, "/v1/reaction-workflow");
		name = "migrate";
	}
	if (!rest) return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (!deps.tables || !deps.env || !deps.entries || !deps.catalog) return error_response(503, "reactions_unavailable");
	if (!is_read(request) && !deps.write_enabled) return error_response(503, "reactions_disabled");
	try {
		const auto stored = deps.tables->snapshot();
		if (!admin::AdminSettings(stored, *deps.env).workflow("reaction").enabled) return workflow_disabled_response("reaction", "ReactionWorkflow (絵文字リアクション)");
		const auto run = route(name, path_segments(*rest), request.method);
		return run ? run(Handler(deps, request)) : error_response(404, "not_found");
	} catch (const std::exception& error) {
		//ファイルの場所が入りうるので応答に出さない
		if (deps.log) deps.log(std::string("reaction settings failed: ") + error.what());
		return error_response(500, "internal_error");
	}
}

} // namespace concordia::http
