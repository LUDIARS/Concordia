// Domain: http-interface
// /v1/prs と /v1/admin/revisor/config の読み口 (TS 版 api/prs.ts・api/revisor-admin.ts の GET の写し)。説明は pr_routes.hpp。
#include "http/pr_routes.hpp"

#include "pr/local_listing.hpp"
#include "pr/queue.hpp"
#include "pr/revisor_config.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cmath>
#include <exception>
#include <string>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kPrefix = "/v1/prs";
constexpr std::string_view kAdminPrefix = "/v1/admin/revisor";
const std::vector<std::string> kValidStates = {"draft", "open", "merged", "closed"};

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse ok(const Json& body) { return ServerResponse::json(200, lapilli::json::stringify(body)); }

//c.req.query(name) の trim (無ければ空)
std::string query_trimmed(const ServerRequest& request, std::string_view name) {
	const auto value = lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
	return value ? lapilli::text::js_trim(*value) : std::string();
}

bool under(std::string_view path, std::string_view prefix) {
	return path.substr(0, prefix.size()) == prefix && (path.size() == prefix.size() || path[prefix.size()] == '/');
}

std::int64_t now_of(const PrRouteDeps& deps) {
	if (deps.now_sec) return deps.now_sec();
	return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

ServerResponse list_items(const PrRouteDeps& deps, const ServerRequest& request) {
	pr::ListOptions options;
	const auto state = query_trimmed(request, "state");
	if (!state.empty()) {
		std::size_t start = 0;
		while (start <= state.size()) {
			const auto comma = state.find(',', start);
			const auto part = lapilli::text::js_trim(state.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
			if (std::find(kValidStates.begin(), kValidStates.end(), part) != kValidStates.end()) options.states.push_back(part);
			if (comma == std::string::npos) break;
			start = comma + 1;
		}
	}
	if (auto repo = query_trimmed(request, "repo"); !repo.empty()) options.repo_origin = std::move(repo);
	if (auto author = query_trimmed(request, "author"); !author.empty()) options.author_session_id = std::move(author);
	//Number(limit ?? "") が有限で 0 より大きければ切り下げる (前後の空白は Number が落とす)
	const auto raw_limit = lapilli::url::query_get(lapilli::url::parse_query(request.query), "limit");
	const double limit = lapilli::js_math::js_to_number(raw_limit.value_or(""));
	if (std::isfinite(limit) && limit > 0) options.limit = static_cast<std::int64_t>(std::min(std::floor(limit), 1e15));
	Json body = Json::object();
	body["items"] = pr::records_json(deps.repo->list(options));
	return ok(body);
}

ServerResponse revisor_listing(const PrRouteDeps& deps) {
	Json body = Json::object();
	if (!deps.revisor) {
		body["configured"] = false;
		body["base_url"] = nullptr;
		body["pull_requests"] = Json::array();
		body["error"] = nullptr;
		body["error_reason"] = nullptr;
		return ok(body);
	}
	try {
		const auto prs = deps.revisor->list_local_prs();
		const auto base = deps.revisor->base_url();
		body["configured"] = true;
		body["base_url"] = base;
		body["pull_requests"] = pr::local_prs_json(prs);
		body["error"] = nullptr;
		body["error_reason"] = nullptr;
	} catch (const std::exception& failure) {
		//Revisor が落ちていても PR の画面は開けるべきなので 200 で理由を返す
		body["configured"] = true;
		body["base_url"] = nullptr;
		body["pull_requests"] = Json::array();
		body["error"] = failure.what();
		const auto reason = pr::revisor_failure_reason(failure);
		body["error_reason"] = reason ? Json(*reason) : Json(nullptr);
		if (deps.warn) deps.warn("revisor local PR listing failed: " + (reason ? *reason : std::string("unclassified")));
	}
	return ok(body);
}

ServerResponse revisor_digest(const PrRouteDeps& deps, const ServerRequest& request) {
	const auto repository = query_trimmed(request, "repository");
	//ローカルのパスを受けると、伏せた題名と推測したパスを結び付けられるので owner/repo だけを受ける
	if (!repository.empty() && !pr::is_valid_repository_filter(repository)) return error(400, "repository_invalid");
	pr::LocalPrListOptions options;
	if (!repository.empty()) options.repository = repository;
	const auto digest = pr::build_local_pr_digest(deps.revisor ? deps.revisor->list_local_prs : std::function<std::vector<pr::LocalPr>()>(),
		options);
	Json body = Json::object();
	body["markdown"] = digest.markdown;
	body["open_count"] = digest.open_count;
	body["error"] = digest.error ? Json(*digest.error) : Json(nullptr);
	return ok(body);
}

std::optional<ServerResponse> handle_admin(const PrRouteDeps& deps, const ServerRequest& request) {
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (request.path != std::string(kAdminPrefix) + "/config") return error(404, "not_found");
	if (!read) return error(405, "method_not_allowed");
	if (!deps.revisor_config) return error(503, "revisor_config_unavailable");
	try {
		const auto resolution = pr::resolve_revisor_workflow_token(deps.revisor_config->get(pr::kRevisorWorkflowTokenKey), deps.secret_box);
		//C++ 版は鍵を作らない。暗号化した値を戻せないまま「未設定」と答えない
		if (resolution.key_unavailable) return error(503, "secret_key_unavailable");
		return ok(pr::revisor_config_status_json(resolution));
	} catch (const std::exception&) {
		return error(500, "revisor_config_unreadable");
	}
}

} // namespace

bool pr_route_needs_lane(const ServerRequest& request) {
	return request.path == "/v1/prs/revisor" || request.path == "/v1/prs/revisor/digest";
}

std::optional<ServerResponse> handle_prs(const PrRouteDeps& deps, const ServerRequest& request, const RequestContext&) {
	const std::string_view path = request.path;
	if (under(path, kAdminPrefix)) return handle_admin(deps, request);
	if (!under(path, kPrefix)) return std::nullopt;
	const std::string_view rest = path.substr(kPrefix.size());
	const bool known = rest.empty() || rest == "/" || rest == "/digest" || rest == "/list" || rest == "/revisor" || rest == "/revisor/digest";
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (!read) return error(405, "method_not_allowed");
	if (!known) return error(404, "not_found");
	if (rest == "/revisor") return revisor_listing(deps);
	if (rest == "/revisor/digest") return revisor_digest(deps, request);
	if (deps.repo == nullptr) return error(503, "pr_records_unavailable");
	try {
		if (rest == "/digest") {
			Json body = Json::object();
			body["markdown"] = pr::render_queue_markdown(pr::build_queue(*deps.repo, now_of(deps)));
			return ok(body);
		}
		if (rest == "/list") return list_items(deps, request);
		const auto queue = pr::build_queue(*deps.repo, now_of(deps));
		return ok(pr::queue_json(pr::filter_queue(queue, query_trimmed(request, "repo"), query_trimmed(request, "author"))));
	} catch (const std::exception& failure) {
		if (deps.warn) deps.warn(std::string("pr records read failed: ") + failure.what());
		return error(500, "pr_records_unreadable");
	}
}

} // namespace concordia::http
