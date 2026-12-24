// Domain: http-interface
#include "http/integration_admin_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "pr/normalize.hpp"
#include "pr/revisor_config.hpp"
#include "settings/github_config.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using settings::SettingStore;

namespace {

constexpr std::size_t kBodyLimit = 64 * 1024;
constexpr int kActorLimit = 100;

const zod::Type& secret_schema() {
	static const zod::Type kSchema =
		zod::object({{"secret", zod::string().trim().min(16).max(200).optional()}, {"repo", zod::string().trim().min(3).max(200).optional()}}).strict();
	return kSchema;
}

const zod::Type& revisor_schema() {
	static const zod::Type kSchema = zod::object({{"workflow_token",
		zod::string().max(512).refine([](const Json& value) {
			const auto text = value.get<std::string>();
			return std::none_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
		}, "workflow_token must not contain control characters").nullable().optional()}});
	return kSchema;
}

//保存のキーと同じ形 (owner/name) に揃える。揃えられない表記は「保存できたのに引かれない secret」になるので断る
std::optional<std::string> owner_repo(const std::string& raw) {
	auto normalized = shared::normalize_repo_origin(raw);
	if (!pr::is_owner_repo(normalized)) return std::nullopt;
	return normalized;
}

Json actors_json(const IntegrationAdminDeps& deps, const std::vector<std::string>& trusted) {
	Json out = Json::array();
	auto db = deps.open_db ? deps.open_db() : std::nullopt;
	if (!db || db->table_columns("github_actors").empty()) return out;
	auto stmt = db->prepare("SELECT login, display_login, last_kind, last_repo, last_issue_number, seen_count, first_seen_at, last_seen_at "
							"FROM github_actors ORDER BY last_seen_at DESC LIMIT ?");
	stmt.bind_all(kActorLimit);
	stmt.for_each([&](const lapilli::sqlite::Statement& s) {
		const auto login = s.column_text(0);
		const bool known = std::find(trusted.begin(), trusted.end(), lapilli::text::ascii_lower(login)) != trusted.end();
		out.push_back(Json{{"login", login}, {"display_login", s.column_text(1)}, {"last_kind", s.column_text(2)}, {"last_repo", s.column_text(3)},
			{"last_issue_number", s.column_int64(4)}, {"seen_count", s.column_int64(5)}, {"first_seen_at", s.column_int64(6)}, {"last_seen_at", s.column_int64(7)},
			{"trusted", known}});
	});
	return out;
}

Json projects_json(const IntegrationAdminDeps& deps, const settings::GithubConfig& config) {
	Json out = Json::array();
	if (!deps.projects) return out;
	for (const auto& row : deps.projects->list()) {
		if (!row.github_issue_workflow) continue;
		out.push_back(Json{{"code", row.code}, {"project", row.project}, {"repo_origin", row.repo_origin ? Json(*row.repo_origin) : Json(nullptr)},
			{"webhook_secret_set", row.repo_origin && config.has_repo_webhook_secret(*row.repo_origin)}});
	}
	return out;
}

ServerResponse github_status(const IntegrationAdminDeps& deps) {
	const auto snapshot = deps.tables->snapshot();
	const settings::GithubConfig config(snapshot, *deps.env);
	bool secret_set = false;
	Json secret_error = nullptr;
	try {
		secret_set = config.webhook_secret().has_value();
	} catch (const settings::ConfigTableError&) {
		secret_error = "webhook secret を復号できません。Concordia の secret-box 設定を確認してください";
	}
	const auto trusted = config.trusted_actors();
	return json_response(200, Json{{"webhook_secret_set", secret_set}, {"webhook_secret_error", secret_error}, {"label", config.label()},
		{"trusted_actors", trusted}, {"base_branch", config.base_branch()}, {"fix_call_name", config.fix_call_name()},
		{"poll_interval_min", static_cast<std::int64_t>(std::floor(config.poll_interval_min() + 0.5))}, {"projects", projects_json(deps, config)}, {"actors", actors_json(deps, trusted)}});
}

ServerResponse put_webhook_secret(const IntegrationAdminDeps& deps, const ServerRequest& request) {
	auto body = zod::read_body(request, kBodyLimit);
	//本文が無いときだけ鍵を作る。壊れた本文や大きすぎる本文では、今の鍵を変えない
	if (request.body.empty()) body = Json::object();
	const auto parsed = secret_schema().parse(body);
	if (!parsed.ok()) return parsed.invalid_body_response();
	std::optional<std::string> repo;
	if (parsed.value->contains("repo")) {
		repo = owner_repo(parsed.value->at("repo").get<std::string>());
		if (!repo) return error_response(400, "invalid_repo");
	}
	const bool given = parsed.value->contains("secret");
	const auto secret = given ? parsed.value->at("secret").get<std::string>() : lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(24));
	try {
		deps.tables->transaction([&](settings::ConfigOps& ops) { settings::set_github_webhook_secret(ops, repo, secret); });
	} catch (const std::exception&) {
		return error_response(503, "secret_store_unavailable");
	}
	//作ったときだけ値を返す (GitHub の側へ貼る先がここしか無いため)
	return json_response(200, Json{{"ok", true}, {"secret", given ? Json(nullptr) : Json(secret)}});
}

ServerResponse delete_webhook_secret(const IntegrationAdminDeps& deps, const ServerRequest& request) {
	const auto raw = lapilli::text::js_trim(lapilli::url::query_get(lapilli::url::parse_query(request.query), "repo").value_or(""));
	std::optional<std::string> repo;
	if (!raw.empty()) {
		repo = owner_repo(raw);
		if (!repo) return error_response(400, "invalid_repo");
	}
	try {
		deps.tables->transaction([&](settings::ConfigOps& ops) { settings::clear_github_webhook_secret(ops, repo); });
	} catch (const std::exception&) {
		return error_response(503, "secret_store_unavailable");
	}
	return json_response(200, Json{{"ok", true}});
}

ServerResponse put_revisor_config(const IntegrationAdminDeps& deps, const ServerRequest& request) {
	const auto parsed = revisor_schema().parse(zod::read_body(request, kBodyLimit));
	if (!parsed.ok()) return parsed.message_response();
	if (const auto it = parsed.value->find("workflow_token"); it != parsed.value->end()) {
		const auto token = it->is_string() ? lapilli::text::js_trim(it->get<std::string>()) : std::string();
		deps.tables->transaction([&token](settings::ConfigOps& ops) {
			if (token.empty()) ops.remove(SettingStore::Revisor, pr::kRevisorWorkflowTokenKey);
			else ops.set(SettingStore::Revisor, pr::kRevisorWorkflowTokenKey, token);
		});
		if (deps.log) deps.log(token.empty() ? "revisor workflow token cleared" : "revisor workflow token saved (encrypted)");
	}
	pr::RevisorTokenResolution resolution;
	resolution.token = lapilli::text::js_trim(deps.tables->snapshot().get(SettingStore::Revisor, pr::kRevisorWorkflowTokenKey).value_or(""));
	return json_response(200, pr::revisor_config_status_json(resolution));
}

} // namespace

std::optional<ServerResponse> handle_integration_admin(const IntegrationAdminDeps& deps, const ServerRequest& request, const RequestContext& context) {
	using Action = ServerResponse (*)(const IntegrationAdminDeps&, const ServerRequest&);
	Action action = nullptr;
	if (request.path == "/v1/admin/revisor/config") {
		if (request.method != "PUT") return std::nullopt;
		action = put_revisor_config;
	} else if (const auto rest = path_below(request.path, "/v1/admin/github")) {
		if (rest->empty() && is_read(request)) action = [](const IntegrationAdminDeps& d, const ServerRequest&) { return github_status(d); };
		else if (*rest == "webhook-secret" && request.method == "PUT") action = put_webhook_secret;
		else if (*rest == "webhook-secret" && request.method == "DELETE") action = delete_webhook_secret;
		else return error_response(404, "not_found");
	} else {
		return std::nullopt;
	}
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (!deps.tables || !deps.env) return error_response(503, "admin_settings_unavailable");
	if (!is_read(request) && !deps.writable) return error_response(503, "admin_settings_disabled");
	try {
		return action(deps, request);
	} catch (const std::exception& error) {
		if (deps.log) deps.log(std::string("integration settings failed: ") + error.what());
		return error_response(500, "internal_error");
	}
}

} // namespace concordia::http
