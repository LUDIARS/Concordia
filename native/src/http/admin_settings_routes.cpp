// Domain: http-interface
#include "http/admin_settings_routes.hpp"

#include "admin/admin_settings.hpp"
#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "settings/apply.hpp"
#include "settings/registry.hpp"
#include "settings/resolve.hpp"

#include <algorithm>
#include <map>

namespace concordia::http {

using admin::AdminSettings;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using settings::ConfigOps;

namespace {

constexpr std::string_view kPrefix = "/v1/admin";
constexpr std::size_t kBodyLimit = 256 * 1024;

//1 つの設定の口。body の検査に落ちれば write が 400 の応答を返す (何も書いていない)
struct Endpoint {
	std::function<Json(const AdminSettings& state)> read;
	std::function<std::optional<ServerResponse>(const Json& body, ConfigOps& ops)> write;
};

const Json* member(const Json& body, const char* name) {
	if (!body.is_object()) return nullptr;
	const auto it = body.find(name);
	return it == body.end() ? nullptr : &*it;
}

bool is_string_array(const Json* value) {
	return value && value->is_array() && std::all_of(value->begin(), value->end(), [](const Json& item) { return item.is_string(); });
}

//{ <name>: boolean } の口
Endpoint flag_endpoint(const char* name, bool (AdminSettings::*read)() const, void (*write)(ConfigOps&, bool)) {
	return Endpoint{[name, read](const AdminSettings& state) { return Json{{name, (state.*read)()}}; },
		[name, write](const Json& body, ConfigOps& ops) -> std::optional<ServerResponse> {
			const auto* value = member(body, name);
			if (!value || !value->is_boolean()) return error_response(400, std::string("body.") + name + " (boolean) required");
			write(ops, value->get<bool>());
			return std::nullopt;
		}};
}

std::optional<ServerResponse> write_watchdog(const Json& body, ConfigOps& ops) {
	//JS の !body と同じ
	const bool falsy = body.is_null() || body == Json(false) || body == Json("") || (body.is_number() && lapilli::json::js_number_value(body) == 0);
	if (falsy) return error_response(400, "json body required");
	if (const auto* enabled = member(body, "enabled")) {
		if (!enabled->is_boolean()) return error_response(400, "enabled must be a boolean");
		admin::set_watchdog_enabled(ops, enabled->get<bool>());
	}
	for (const char* field : {"idle_sec", "max_nudges", "unstarted_sec"}) {
		const auto* value = member(body, field);
		if (!value) continue;
		if (!value->is_number()) return error_response(400, std::string(field) + " must be a number");
		try {
			admin::set_watchdog_number(ops, field, lapilli::json::js_number_value(*value));
		} catch (const admin::InvalidSetting& error) {
			return error_response(400, error.what());
		}
	}
	return std::nullopt;
}

std::optional<ServerResponse> write_workspace_root(const Json& body, ConfigOps& ops) {
	const auto* root = member(body, "workspace_root");
	if (!root || !root->is_string()) return error_response(400, "body.workspace_root (string) required");
	admin::set_workspace_roots(ops, {root->get<std::string>()});
	return std::nullopt;
}

std::optional<ServerResponse> write_workspace_roots(const Json& body, ConfigOps& ops) {
	const auto* roots = member(body, "workspace_roots");
	if (!is_string_array(roots)) return error_response(400, "body.workspace_roots (string[]) required");
	admin::set_workspace_roots(ops, roots->get<std::vector<std::string>>());
	return std::nullopt;
}

std::optional<ServerResponse> write_github_org(const Json& body, ConfigOps& ops) {
	const auto* org = member(body, "github_org");
	if (!org || !org->is_string()) return error_response(400, "body.github_org (string) required");
	admin::set_github_org(ops, org->get<std::string>());
	return std::nullopt;
}

std::optional<ServerResponse> write_strong_models(const Json& body, ConfigOps& ops) {
	const auto* models = member(body, "models");
	if (!is_string_array(models)) return error_response(400, "models_must_be_string_array");
	admin::set_strong_impl_models(ops, models->get<std::vector<std::string>>());
	return std::nullopt;
}

std::optional<ServerResponse> write_mention_user(const Json& body, ConfigOps& ops) {
	const auto* user = member(body, "user_id");
	if (!user || !(user->is_null() || user->is_string())) return error_response(400, "invalid_user_id");
	admin::set_mention_user_id(ops, user->is_null() ? std::nullopt : std::optional<std::string>(user->get<std::string>()));
	return std::nullopt;
}

const std::map<std::string, Endpoint, std::less<>>& endpoints() {
	static const std::map<std::string, Endpoint, std::less<>> kEndpoints = {
		{"state", {[](const AdminSettings& s) { return s.snapshot(); }, nullptr}},
		{"chat-mute", flag_endpoint("muted", &AdminSettings::chat_muted, &admin::set_chat_muted)},
		{"rules-enabled", flag_endpoint("enabled", &AdminSettings::rules_enabled, &admin::set_rules_enabled)},
		{"cc-workflow", flag_endpoint("enabled", &AdminSettings::cc_workflow_enabled, &admin::set_cc_workflow_enabled)},
		{"revisor-auto-submit", flag_endpoint("enabled", &AdminSettings::revisor_auto_submit_enabled, &admin::set_revisor_auto_submit_enabled)},
		{"delegation-watchdog", {[](const AdminSettings& s) { return s.delegation_watchdog().json(); }, write_watchdog}},
		{"workspace-root", {[](const AdminSettings& s) { return Json{{"workspace_root", s.workspace_root()}}; }, write_workspace_root}},
		{"workspace-roots", {[](const AdminSettings& s) { return Json{{"workspace_roots", s.workspace_roots()}}; }, write_workspace_roots}},
		{"github-org", {[](const AdminSettings& s) { return Json{{"github_org", s.github_org()}}; }, write_github_org}},
		{"workflows", {[](const AdminSettings& s) { return Json{{"workflows", s.workflows_json()}}; }, nullptr}},
	};
	return kEndpoints;
}

//PUT だけの口 (応答の形は書いた後の値)
const std::map<std::string, Endpoint, std::less<>>& write_only_endpoints() {
	static const std::map<std::string, Endpoint, std::less<>> kEndpoints = {
		{"harness-strong-impl-models", {[](const AdminSettings& s) { return Json{{"models", s.strong_impl_models()}}; }, write_strong_models}},
		{"mention-user-id",
			{[](const AdminSettings& s) {
				 const auto user = s.mention_user_id();
				 return Json{{"user_id", user ? Json(*user) : Json(nullptr)}};
			 },
				write_mention_user}},
	};
	return kEndpoints;
}

//検査に落ちたら書き込みを取り消すための印
struct Rejected {
	ServerResponse response;
};

class Handler {
public:
	Handler(const AdminSettingsDeps& deps, const ServerRequest& request) : deps_(deps), request_(request) {}

	ServerResponse settings() const {
		if (is_read(request_)) return json_response(200, Json{{"sections", sections()}});
		const auto body = zod::read_body(request_, kBodyLimit);
		static const zod::Type kUpdates = zod::object({{"updates",
			zod::record(zod::unknown()).refine([](const Json& updates) { return !updates.empty(); }, "updates must not be empty")}});
		const auto parsed = kUpdates.parse(body);
		if (!parsed.ok()) return parsed.invalid_body_response();
		//1 件でも受けられなければ何も書かない (どこまで保存されたか分からない状態を作らない)
		std::vector<settings::PreparedUpdate> prepared;
		Json rejected = Json::array();
		for (const auto& [key, value] : parsed.value->at("updates").items()) {
			auto result = settings::prepare_update(key, value);
			if (const auto* rejection = std::get_if<settings::UpdateRejection>(&result)) {
				rejected.push_back(rejection->json());
				continue;
			}
			auto update = std::move(std::get<settings::PreparedUpdate>(result));
			if (update.stored && !deps_.tables->can_encrypt()) {
				rejected.push_back(settings::UpdateRejection{"backend_unavailable", key, std::nullopt, "secret box (CONCORDIA_SECRET_KEY) is not configured"}.json());
				continue;
			}
			prepared.push_back(std::move(update));
		}
		if (!rejected.empty()) return json_response(400, Json{{"error", "rejected"}, {"rejected", std::move(rejected)}});
		try {
			deps_.tables->transaction([&prepared](ConfigOps& ops) {
				for (const auto& update : prepared) settings::persist_update(update, ops);
			});
		} catch (const std::exception& error) {
			//DB の例外にはファイルの場所が入りうるので応答に出さない
			warn(std::string("settings could not be saved: ") + error.what());
			return error_response(503, "persistence_failed");
		}
		return json_response(200, Json{{"ok", true}, {"sections", sections()}});
	}

	ServerResponse endpoint(const Endpoint& entry) const {
		if (!is_read(request_)) {
			const auto body = zod::read_body(request_, kBodyLimit);
			if (auto rejected = write([&](ConfigOps& ops) { return entry.write(body, ops); })) return std::move(*rejected);
		}
		return with_state(entry.read);
	}

	ServerResponse workflow(const std::string& key) const {
		if (!admin::is_workflow_key(key)) {
			std::string names;
			for (const auto name : admin::kWorkflowKeys) names += (names.empty() ? "" : ", ") + std::string(name);
			return error_response(404, "unknown workflow: " + key + " (valid: " + names + ")");
		}
		const auto body = zod::read_body(request_, kBodyLimit);
		const auto* enabled = member(body, "enabled");
		if (!enabled || !enabled->is_boolean()) return error_response(400, "body.enabled (boolean) required");
		if (auto rejected = write([&](ConfigOps& ops) -> std::optional<ServerResponse> {
				admin::set_workflow_enabled(ops, key, enabled->get<bool>());
				return std::nullopt;
			})) {
			return std::move(*rejected);
		}
		return with_state([&key](const AdminSettings& state) {
			Json out{{"workflow", key}};
			out.update(state.workflow(key).json());
			return out;
		});
	}

private:
	[[nodiscard]] Json sections() const {
		const auto snapshot = deps_.tables->snapshot();
		return settings::settings_by_section(snapshot, *deps_.env);
	}

	[[nodiscard]] ServerResponse with_state(const std::function<Json(const AdminSettings&)>& read) const {
		const auto snapshot = deps_.tables->snapshot();
		return json_response(200, read(AdminSettings(snapshot, *deps_.env)));
	}

	//断られたらその応答 (書いた分は戻す)
	[[nodiscard]] std::optional<ServerResponse> write(const std::function<std::optional<ServerResponse>(ConfigOps&)>& update) const {
		try {
			deps_.tables->transaction([&update](ConfigOps& ops) {
				if (auto rejected = update(ops)) throw Rejected{std::move(*rejected)};
			});
		} catch (Rejected& rejected) {
			return std::move(rejected.response);
		}
		return std::nullopt;
	}

	void warn(const std::string& message) const {
		if (deps_.log) deps_.log(message);
	}

	const AdminSettingsDeps& deps_;
	const ServerRequest& request_;
};

//この口が受ける道なら処理を返す。method が合わなければ 404 (Hono と同じ)
std::function<ServerResponse(const Handler&)> route(const ServerRequest& request, const std::vector<std::string>& parts) {
	const bool read = is_read(request);
	const bool put = request.method == "PUT";
	const auto not_found = [](const Handler&) { return error_response(404, "not_found"); };
	if (parts.empty()) return nullptr;
	const auto& name = parts[0];
	if (name == "settings") {
		if (parts.size() == 1 && (read || put)) return [](const Handler& h) { return h.settings(); };
		return not_found;
	}
	if (name == "cron-jobs") {
		if (parts.size() == 1 && read) return [](const Handler&) { return json_response(200, Json{{"jobs", Json::array()}}); };
		if (parts.size() >= 2 && put) return [job = parts[1]](const Handler&) { return error_response(404, "unknown cron job: " + job); };
		return not_found;
	}
	if (name == "workflows" && parts.size() == 2) {
		if (put) return [key = parts[1]](const Handler& h) { return h.workflow(key); };
		return not_found;
	}
	if (const auto it = endpoints().find(name); it != endpoints().end()) {
		if (parts.size() == 1 && (read || (put && it->second.write))) return [&entry = it->second](const Handler& h) { return h.endpoint(entry); };
		return not_found;
	}
	if (const auto it = write_only_endpoints().find(name); it != write_only_endpoints().end()) {
		if (parts.size() == 1 && put) return [&entry = it->second](const Handler& h) { return h.endpoint(entry); };
		return not_found;
	}
	return nullptr;
}

} // namespace

std::optional<ServerResponse> handle_admin_settings(const AdminSettingsDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kPrefix);
	if (!rest) return std::nullopt;
	const auto action = route(request, path_segments(*rest));
	if (!action) return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (!deps.tables || !deps.env) return error_response(503, "admin_settings_unavailable");
	if (!is_read(request) && !deps.writable) return error_response(503, "admin_settings_disabled");
	try {
		return action(Handler(deps, request));
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("admin settings failed: ") + error.what());
		return error_response(500, "internal_error");
	}
}

} // namespace concordia::http
