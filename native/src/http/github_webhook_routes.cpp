#include "http/github_webhook_routes.hpp"

#include "org/store.hpp"
#include "settings/github_config.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

ServerResponse json(int status, const Json& body) { return ServerResponse::json(status, lapilli::json::stringify(body)); }
ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

//署名を確かめる secret を選ぶためだけに読む。嘘の名乗りは、そのリポジトリの secret で署名が合わずに落ちる
std::optional<std::string> claimed_repository(const std::optional<Json>& payload) {
	if (!payload || !payload->is_object()) return std::nullopt;
	const auto repository = payload->find("repository");
	if (repository == payload->end() || !repository->is_object()) return std::nullopt;
	auto name = lapilli::text::js_trim(org::text_of(*repository, "full_name").value_or(""));
	return name.empty() ? std::nullopt : std::optional(std::move(name));
}

std::string trimmed_header(const ServerRequest& request, std::string_view name) { return lapilli::text::js_trim(request.header(name).value_or("")); }

} // namespace

bool is_github_webhook(const ServerRequest& request) { return request.path == "/v1/github/webhook"; }

std::optional<ServerResponse> handle_github_webhook(const GithubWebhookDeps& deps, const ServerRequest& request) {
	if (!is_github_webhook(request) || !deps.on_pull_request) return std::nullopt;
	if (request.method != "POST") return error(405, "method_not_allowed");
	const auto payload = lapilli::json::try_parse(request.body);
	const auto repo = claimed_repository(payload);
	std::optional<std::string> repo_secret;
	std::optional<std::string> secret;
	try {
		if (!deps.tables) throw std::runtime_error("no database");
		const auto stored = deps.tables->snapshot();
		const settings::GithubConfig config(stored, *deps.env);
		if (repo) repo_secret = config.repo_webhook_secret(*repo);
		secret = repo_secret ? repo_secret : config.webhook_secret();
	} catch (const std::exception&) {
		deps.log("github webhook rejected: secret store is unavailable");
		return error(503, "webhook_secret_unavailable");
	}
	if (!secret) {
		deps.log("github webhook rejected: secret is not configured");
		return error(503, "webhook_secret_unset");
	}
	if (!lapilli::crypto::constant_time_equal("sha256=" + lapilli::crypto::hmac_sha256_hex(*secret, request.body), trimmed_header(request, "x-hub-signature-256"))) {
		return error(401, "invalid_signature");
	}
	const auto event = request.header("x-github-event").value_or("");
	if (event == "ping") return json(200, Json{{"ok", true}, {"pong", true}});
	if (trimmed_header(request, "x-github-delivery").empty()) return error(400, "missing_delivery_id");
	if (!payload) return error(400, "invalid_json");
	if (event == "pull_request" && repo && repo_secret) {
		try {
			deps.on_pull_request(*repo, *payload);
		} catch (const std::exception& failure) {
			deps.log(std::string("pull_request hook failed: ") + failure.what());
		}
	}
	return json(200, Json{{"ok", true}, {"ignored", event == "issues" ? "issue_workflow_unavailable" : "not_issue_event"}});
}

} // namespace concordia::http
