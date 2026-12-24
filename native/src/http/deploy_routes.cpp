// Domain: http-interface
// 配備とリリースの知らせの受け口 (P7g)。説明は deploy_routes.hpp。
#include "http/deploy_routes.hpp"

#include "http/zod_check.hpp"

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kServiceDeployedPath = "/v1/events/service-deployed";
constexpr std::string_view kReleasePublishedPath = "/v1/events/release-published";
constexpr std::string_view kPackageUpdatesPath = "/v1/events/package-updates";
//TS 版 (Hono) の本文に上限は無い。通知の本文 (notice は 2 万字まで) が収まる大きさで切る
constexpr std::size_t kBodyLimit = 512 * 1024;

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

void log(const DeployRouteDeps& deps, const std::string& message) {
	if (deps.log) deps.log(message);
}

bool is_deploy_path(std::string_view path) { return path == kServiceDeployedPath || path == kReleasePublishedPath || path == kPackageUpdatesPath; }

Json targets_only(const std::vector<deploy::DeliveryResult>& results) {
	Json out = Json::array();
	for (const auto& result : results) out.push_back(deploy::target_json(result.target));
	return out;
}

ServerResponse service_deployed(const DeployRouteDeps& deps, const Json& body) {
	const auto event = deploy::parse_service_deployed(body);
	if (!event) return error(400, "invalid_body");
	const auto outcome = deps.runtime->service_deployed(*event);
	const Json detail{{"code", event->code}, {"currentHash", event->current_hash}, {"delivered", deploy::delivery_results_json(outcome.results.delivered)},
		{"failed", deploy::delivery_results_json(outcome.results.failed)}};
	log(deps, std::string(outcome.results.failed.empty() ? "service.deployed delivery completed " : "service.deployed delivery partially failed ") +
		detail.dump());
	return json(outcome.duplicate ? 200 : 202, deploy::deployment_outcome_json(outcome));
}

ServerResponse release_published(const DeployRouteDeps& deps, const Json& body) {
	const auto event = deploy::parse_release_published(body);
	if (!event) return error(400, "invalid_body");
	const auto outcome = deps.runtime->release_published(*event);
	const Json detail{{"repository", event->repository}, {"tag", event->tag}, {"duplicate", outcome.duplicate}, {"unconfigured", outcome.unconfigured},
		{"delivered", targets_only(outcome.results.delivered)}, {"failed", deploy::delivery_results_json(outcome.results.failed)}};
	const char* message = !outcome.results.failed.empty() ? "release-published delivery failed "
		: outcome.unconfigured							  ? "release-published delivery skipped because no destination is configured "
														  : "release-published delivery completed ";
	log(deps, message + detail.dump());
	return json(outcome.duplicate ? 200 : 202, deploy::release_outcome_json(outcome));
}

ServerResponse package_updates(const DeployRouteDeps& deps, const Json& body) {
	const auto event = deploy::parse_package_updates(body);
	if (!event) return error(400, "invalid_body");
	if (!deps.runtime->deploy_channel_configured()) return error(503, "not_configured");
	const auto outcome = deps.runtime->package_updates(*event);
	const auto result = deploy::package_outcome_json(outcome);
	const Json detail{{"runId", event->run_id}, {"messages", event->messages.size()}, {"delivered", outcome.delivered}, {"failed", result.at("failed")},
		{"duplicate", outcome.duplicate}};
	log(deps, std::string(outcome.failed.empty() ? "package-updates delivery completed " : "package-updates delivery partially failed ") + detail.dump());
	return json(202, result);
}

} // namespace

bool deploy_events_need_lane(const ServerRequest& request) { return request.method == "POST" && is_deploy_path(request.path); }

std::optional<ServerResponse> handle_deploy_events(const DeployRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto& path = request.path;
	if (!is_deploy_path(path)) return std::nullopt;
	if (request.method != "POST") return error(405, "method_not_allowed");
	if (!deps.enabled || deps.runtime == nullptr) return error(503, "deploy_notices_disabled");
	try {
		const auto presented = lapilli::http::header_value(request.headers, "x-excubitor-token");
		if (!deploy::authorize_excubitor(presented, deps.runtime->dispatch_token(), deps.loopback_host, context.public_side)) {
			return error(401, "unauthorized");
		}
		const auto body = zod::read_body(request, kBodyLimit);
		if (path == kServiceDeployedPath) return service_deployed(deps, body);
		if (path == kReleasePublishedPath) return release_published(deps, body);
		return package_updates(deps, body);
	} catch (const std::exception& e) {
		log(deps, "deploy event " + std::string(path) + " failed: " + e.what());
		return error(500, "internal_error");
	}
}

} // namespace concordia::http
