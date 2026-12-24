// Domain: http-interface
#include "http/github_routes.hpp"

#include "github_issues/texts.hpp"
#include "http/admin_guard.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"
#include "settings/github_config.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
namespace issues = github_issues;

namespace {

constexpr std::string_view kWebhook = "/v1/github/webhook";
constexpr std::string_view kRuns = "/v1/github/issue-runs";
constexpr std::size_t kMaxWebhookBytes = 1024 * 1024;

std::string trimmed_header(const ServerRequest& request, std::string_view name) { return lapilli::text::js_trim(request.header(name).value_or("")); }

//始めてよいか。旗と、画面で切り替える workflow の両方が要る
std::optional<ServerResponse> disabled_response(const GithubRouteDeps& deps) {
	if (!deps.enabled || !deps.service) return error_response(503, "github_issue_runs_disabled");
	if (deps.workflow_enabled && deps.workflow_enabled()) return std::nullopt;
	return json_response(409, Json{{"error", "workflow_disabled"}, {"workflow", "github"},
		{"reason", "ワークフロー \"GitHub Issue ワークフロー (Cc ラベル → 修正 → 審査 → GitHub PR)\" は設定で無効です。 "
				   "有効化するには admin.workflow.github.enabled (または env CONCORDIA_WORKFLOW_GITHUB_ENABLED) を有効にしてください。"},
		{"setting_key", "admin.workflow.github.enabled"}, {"env_name", "CONCORDIA_WORKFLOW_GITHUB_ENABLED"}});
}

ServerResponse webhook(const GithubRouteDeps& deps, const ServerRequest& request) {
	const auto refused = [&](int status, const char* error, const char* why) {
		if (deps.log) deps.log(std::string("github webhook rejected: ") + why);
		return error_response(status, error);
	};
	if (request.body.size() > kMaxWebhookBytes) return error_response(413, "payload_too_large");
	const auto payload = lapilli::json::try_parse(request.body);
	const auto repo = payload ? issues::claimed_repository(*payload) : std::nullopt;
	std::optional<std::string> secret;
	try {
		if (!deps.tables) throw std::runtime_error("no database");
		const auto stored = deps.tables->snapshot();
		const settings::GithubConfig config(stored, *deps.env);
		if (repo) secret = config.repo_webhook_secret(*repo);
		if (!secret) secret = config.webhook_secret();
	} catch (const std::exception&) {
		return refused(503, "webhook_secret_unavailable", "secret store is unavailable");
	}
	if (!secret) return refused(503, "webhook_secret_unset", "secret is not configured");
	if (!lapilli::crypto::constant_time_equal("sha256=" + lapilli::crypto::hmac_sha256_hex(*secret, request.body), trimmed_header(request, "x-hub-signature-256"))) {
		return refused(401, "invalid_signature", "signature does not match");
	}
	//動かしているかどうかは、署名を通った相手にだけ見せる
	if (auto disabled = disabled_response(deps)) return std::move(*disabled);
	const auto event = request.header("x-github-event");
	if (event == "ping") return json_response(200, Json{{"ok", true}, {"pong", true}});
	const auto delivery = trimmed_header(request, "x-github-delivery");
	if (delivery.empty()) return error_response(400, "missing_delivery_id");
	if (!deps.service->store().mark_delivery(delivery, event.value_or("unknown"))) return json_response(200, Json{{"ok", true}, {"duplicate", true}});
	if (!payload) return error_response(400, "invalid_json");
	const auto found = issues::classify_event(event.value_or(""), *payload, deps.service->settings().label);
	if (!found.trigger) return json_response(200, Json{{"ok", true}, {"ignored", found.ignored}});
	//断ったときも 202。GitHub が送り直しても結果は変わらない
	return json_response(202, Json{{"ok", true}, {"outcome", deps.service->dispatch(*found.trigger).kind}});
}

ServerResponse invalid_query(const Json& detail) { return json_response(400, Json{{"error", "invalid_query"}, {"detail", detail}}); }

//数の項は文字列で来る (z.coerce.number)
ServerResponse list_runs(const GithubRouteDeps& deps, const ServerRequest& request) {
	static const auto schema = zod::object({{"status", zod::string().trim().min(1).max(200).optional()}, {"limit", zod::number().integer().min(1).max(500).optional()}});
	const auto query = lapilli::url::parse_query(request.query);
	Json raw = Json::object();
	if (const auto status = lapilli::url::query_get(query, "status")) raw["status"] = *status;
	if (const auto limit = lapilli::url::query_get(query, "limit")) {
		const auto number = js_number(*limit);
		//zod は NaN を数と見ない。型の誤りの文だけを合わせる
		if (!number) return invalid_query(Json{{"formErrors", Json::array()}, {"fieldErrors", Json{{"limit", Json::array({"Expected number, received nan"})}}}});
		raw["limit"] = *number;
	}
	const auto parsed = schema.parse(raw);
	if (!parsed.ok()) return invalid_query(parsed.flatten());
	std::vector<std::string> statuses;
	if (parsed.value->contains("status")) {
		for (const auto& part : lapilli::text::split(parsed.value->at("status").get<std::string>(), ',')) {
			auto status = lapilli::text::js_trim(part);
			if (status.empty()) continue;
			if (!issues::is_status(status)) return error_response(400, "invalid_status");
			statuses.push_back(std::move(status));
		}
	}
	Json runs = Json::array();
	const auto limit = parsed.value->contains("limit") ? static_cast<std::int64_t>(parsed.value->at("limit").get<double>()) : 100;
	for (const auto& run : deps.service->store().list(statuses, limit)) runs.push_back(issues::to_json(run));
	return json_response(200, Json{{"runs", runs}});
}

ServerResponse not_awaiting(const std::string& status) { return json_response(409, Json{{"error", "run_not_awaiting_approval"}, {"status", status}}); }

ServerResponse approve(issues::Service& service, const issues::Run& run, const std::string& approved_by) {
	if (run.status != "awaiting_approval") return not_awaiting(run.status);
	//待っている間に対象から外れていたら通さない
	if (!service.is_opted_in(run)) return error_response(409, "project_opted_out");
	issues::RunPatch ready;
	ready.status = "ready";
	ready.detail = std::optional<std::string>();
	const auto claimed = service.store().update(run.id, "awaiting_approval", ready);
	const auto current = [&] { return service.store().find(run.id); };
	if (!claimed) {
		const auto now = current();
		return not_awaiting(now ? now->status : "not_found");
	}
	const auto outcome = service.start(*claimed, approved_by);
	const auto now = current();
	return json_response(200, Json{{"ok", outcome.kind == "dispatched"}, {"outcome", outcome.kind}, {"run", now ? issues::to_json(*now) : Json(nullptr)}});
}

ServerResponse reject(issues::Service& service, const issues::Run& run, const ServerRequest& request) {
	if (run.status != "awaiting_approval") return not_awaiting(run.status);
	static const auto schema = zod::object({{"reason", zod::string().trim().min(1).max(2000)}}).strict();
	const auto parsed = schema.parse(zod::read_body(request, 64 * 1024));
	if (!parsed.ok()) return parsed.invalid_body_response();
	const auto reason = parsed.value->at("reason").get<std::string>();
	issues::RunPatch skipped;
	skipped.status = "skipped";
	skipped.detail = std::optional(reason);
	const auto rejected = service.store().update(run.id, "awaiting_approval", skipped);
	if (!rejected) {
		const auto now = service.store().find(run.id);
		return not_awaiting(now ? now->status : "not_found");
	}
	service.comment(*rejected, issues::approval_rejected_comment(reason));
	return json_response(200, Json{{"ok", true}, {"run", issues::to_json(*rejected)}});
}

//台帳から消して拾い直す。始める条件 (対象・人・ラベル) を、やり直しでも同じ道で確かめる
ServerResponse retry(issues::Service& service, const issues::Run& run) {
	if (!issues::is_terminal(run.status)) return json_response(409, Json{{"error", "run_in_progress"}, {"status", run.status}});
	service.store().remove(run.id);
	const auto polled = service.poll();
	const auto again = service.store().find_by_issue(run.repo_origin, run.issue_number, run.label);
	return json_response(200, Json{{"ok", true}, {"requeued", again ? issues::to_json(*again) : Json(nullptr)}, {"poll", Json{{"scanned", polled.scanned}, {"dispatched", polled.dispatched}}}});
}

} // namespace

bool github_routes_need_lane(const ServerRequest& request) { return request.path.starts_with("/v1/github/") && !is_read(request); }

std::optional<ServerResponse> handle_github(const GithubRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (request.path == kWebhook) return request.method == "POST" ? webhook(deps, request) : error_response(405, "method_not_allowed");
	const auto rest = path_below(request.path, kRuns);
	if (!rest) return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	if (rest->empty()) {
		if (!is_read(request)) return error_response(405, "method_not_allowed");
		return deps.service ? list_runs(deps, request) : error_response(503, "github_issue_runs_unavailable");
	}
	const auto parts = path_segments(*rest);
	if (parts.size() != 2 || (parts[1] != "approve" && parts[1] != "reject" && parts[1] != "retry")) return error_response(404, "not_found");
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	if (auto disabled = disabled_response(deps)) return disabled;
	const auto run = deps.service->store().find(parts[0]);
	if (!run) return error_response(404, "not_found");
	if (parts[1] == "approve") return approve(*deps.service, *run, context.viewer.user_id.value_or(federation::kAdminTokenActor));
	return parts[1] == "reject" ? reject(*deps.service, *run, request) : retry(*deps.service, *run);
}

} // namespace concordia::http
