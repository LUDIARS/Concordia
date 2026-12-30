// Domain: http-interface
// Revisor の書く側・Revisor の知らせ・チェックアウトの錠・サービスの版の口 (P7e)。説明は revisor_write_routes.hpp。
#include "http/revisor_write_routes.hpp"

#include "pr/notices.hpp"
#include "web_sso/policy.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/json.hpp>
#include <lapilli/process.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <chrono>
#include <filesystem>
#include <regex>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kLocalPrefix = "/v1/prs/local";
constexpr std::string_view kNoticePath = "/v1/revisor/notices";
constexpr std::string_view kLockPath = "/v1/checkouts/lock";
constexpr std::string_view kVersionsPath = "/v1/service-versions";
constexpr std::size_t kBodyLimit = 256 * 1024;
constexpr std::size_t kNoticeTextLimit = 64 * 1024;

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

std::string trim(const std::string& value) { return lapilli::text::js_trim(value); }

//c.req.json().catch(() => null) (形が違えば null)
Json body_of(const ServerRequest& request) {
	if (request.body.size() > kBodyLimit) return Json(nullptr);
	lapilli::json::JsonLimits limits;
	limits.max_bytes = kBodyLimit;
	limits.max_depth = 16;
	const auto parsed = lapilli::json::try_parse(request.body, limits);
	return parsed ? *parsed : Json(nullptr);
}

std::optional<std::string> text_field(const Json& body, const char* key) {
	if (!body.is_object() || !body.contains(key) || !body.at(key).is_string()) return std::nullopt;
	return body.at(key).get<std::string>();
}

std::optional<std::string> query_first(const ServerRequest& request, std::string_view name) {
	return lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
}

std::int64_t now_ms(const RevisorWriteRouteDeps& deps) {
	if (deps.now_ms) return deps.now_ms();
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void log(const RevisorWriteRouteDeps& deps, const std::string& message) {
	if (deps.log) deps.log(message);
}

//持ち主の SSO の要求は同じオリジンの画面からだけ (Cookie だけで動く口なので、別のサイトからの送信を断る)
bool same_origin(const ServerRequest& request) {
	const auto host = request.header("host").value_or("localhost");
	return request.header("sec-fetch-site") == std::optional<std::string>("same-origin") && request.header("origin") == "https://" + host;
}

std::optional<ServerResponse> authorize(const RevisorWriteRouteDeps& deps, const ServerRequest& request, const RequestContext& context,
	const char* unknown, const char* denied, std::optional<pr::LocalPrRequester>& requester) {
	requester = local_pr_requester(deps.mode, context);
	if (requester) {
		if (context.admin_actor != web_sso::AdminActor::Allowed && !same_origin(request)) {
			return json(403, Json{{"error", denied}, {"detail", "同じオリジンの Web 画面から送信してください。"}});
		}
		return std::nullopt;
	}
	//SSO は通ったが持ち主ではない人 (TS 版で指示者が名簿にいて持ち主でないとき)
	if (context.web_identity) {
		return json(403, Json{{"error", denied}, {"detail", "この操作は Concordia の持ち主だけが行えます。"}});
	}
	return error(403, unknown);
}

ServerResponse merge(const RevisorWriteRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& raw_id) {
	if (!deps.actions || !deps.actions->merge || !deps.actions->get_local_pr || !deps.actions->is_registered_project) {
		return error(503, "local_pr_merge_unavailable");
	}
	const auto id = trim(raw_id);
	if (id.empty()) return json(400, Json{{"error", "local_pr_id required"}});
	const auto body = body_of(request);
	auto session_id = text_field(body, "session_id");
	if (session_id) session_id = trim(*session_id);
	if (session_id && session_id->empty()) session_id.reset();
	std::optional<pr::LocalPrRequester> requester;
	if (auto rejected = authorize(deps, request, context, "merge_authorizer_unknown", "merge_not_authorized", requester)) return std::move(*rejected);
	const auto result = pr::run_local_pr_merge(*deps.actions, id, *requester, session_id);
	return json(result.status, result.body);
}

ServerResponse close(const RevisorWriteRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& raw_id) {
	if (!deps.actions || !deps.actions->close) return error(503, "local_pr_close_unavailable");
	const auto id = trim(raw_id);
	if (id.empty()) return json(400, Json{{"error", "local_pr_id required"}});
	const auto body = body_of(request);
	auto session_id = text_field(body, "session_id");
	if (session_id) session_id = trim(*session_id);
	if (session_id && session_id->empty()) session_id.reset();
	const auto reason = pr::normalize_close_reason(body.is_object() && body.contains("reason") ? body.at("reason") : Json(nullptr));
	std::optional<pr::LocalPrRequester> requester;
	if (auto rejected = authorize(deps, request, context, "close_authorizer_unknown", "close_not_authorized", requester)) return std::move(*rejected);
	const auto result = pr::run_local_pr_close(*deps.actions, id, *requester, session_id, reason);
	return json(result.status, result.body);
}

ServerResponse direct(const RevisorWriteRouteDeps& deps, const ServerRequest& request) {
	if (!deps.submit_direct) return error(503, "local_pr_submission_unavailable");
	const auto body = body_of(request);
	const auto repo_path = trim(text_field(body, "repo_path").value_or(""));
	if (repo_path.empty()) return json(400, Json{{"error", "repo_path (string) required"}});
	const auto branch = trim(text_field(body, "branch").value_or(""));
	const auto session_id = trim(text_field(body, "session_id").value_or(""));
	if (body.contains("pr_content") && !body.at("pr_content").is_string()) {
		return json(400, Json{{"error", "pr_content (string) required when provided"}});
	}
	if (body.contains("fast_lane") && !body.at("fast_lane").is_boolean()) {
		return json(400, Json{{"error", "fast_lane (boolean) required when provided"}});
	}
	const bool fast_lane = body.contains("fast_lane") && body.at("fast_lane").get<bool>();
	if (fast_lane && session_id.empty()) return json(400, Json{{"error", "session_id required for fast_lane"}});
	//fast lane はセッションが動いていることを確かめる。C++ 版はセッションを持たない (TS 版の sessions が無い構成と同じ)
	if (fast_lane) return error(503, "local_pr_fast_lane_unavailable");
	pr::DirectLocalPrRequest direct_request;
	direct_request.repo_path = repo_path;
	if (!branch.empty()) direct_request.branch = branch;
	if (!session_id.empty()) direct_request.session_id = session_id;
	if (auto content = text_field(body, "pr_content"); content && !trim(*content).empty()) direct_request.pr_content = *content;
	try {
		return json(200, pr::local_pr_submission_json(deps.submit_direct(direct_request)));
	} catch (const std::exception& failure) {
		log(deps, std::string("direct local PR submission failed: ") + failure.what());
		return error(500, "internal_error");
	}
}

//<owner>/<repo> の形の名前 (空白・制御文字・# を含まない 200 バイトまで)
bool is_reference(const std::string& value) {
	if (value.empty() || value.size() > 200) return false;
	for (const unsigned char c : value) {
		if (c <= 0x20 || c >= 0x7F || c == '#') return false;
	}
	return true;
}

bool is_pr_number(const Json& value) {
	return value.is_number_integer() && value.get<double>() > 0 && value.get<double>() <= 1e9;
}

ServerResponse notice(const RevisorWriteRouteDeps& deps, const ServerRequest& request) {
	if (request.body.size() > kBodyLimit) return error(413, "too_large");
	//鍵の合わない知らせは中身を読まない (Hub の合図と同じ)
	const auto presented = request.header("x-hub-token");
	if (!deps.notice_token || deps.notice_token->empty() || !presented || !lapilli::crypto::constant_time_equal(*presented, *deps.notice_token)) {
		return error(401, "unauthorized");
	}
	const auto body = body_of(request);
	const auto text = text_field(body, "text");
	if (!text || trim(*text).empty() || text->size() > kNoticeTextLimit) return error(400, "invalid_body");
	std::int64_t ts = now_ms(deps);
	if (body.contains("ts")) {
		const auto& raw = body.at("ts");
		if (!raw.is_number() || !(raw.get<double>() > 0) || raw.get<double>() > 1e15) return error(400, "invalid_body");
		ts = static_cast<std::int64_t>(raw.get<double>());
	}
	//種類の項目 (event)。あれば本文の言い回しに依らない。知らない種類は本文で読む (断ると、送り手がその知らせを捨てる)
	std::string event;
	std::string headline;
	if (body.contains("event")) {
		const auto name = text_field(body, "event");
		const auto repository = text_field(body, "repository");
		if (!name || !repository || !is_reference(*repository) || !body.contains("prNumber") || !is_pr_number(body.at("prNumber"))) {
			return error(400, "invalid_body");
		}
		if (*name == "merged" || *name == "bypass_merged" || *name == "failed" || *name == "action_required") {
			event = *name;
			headline = pr::revisor_terminal_headline(event, *repository, static_cast<long long>(body.at("prNumber").get<double>()));
		}
	}
	//checkout の公開。記録に残し、deploy (P7g) へ渡す
	const auto published = pr::parse_checkout_published_notice(*text);
	if (published) {
		log(deps, "revisor notice: checkout_published " + pr::checkout_published_json(published).dump());
		if (deps.on_checkout_published) deps.on_checkout_published(*text);
	}
	//受け取る側は終局の書式の 1 行目を読む。項目で来た知らせは、その書式に直して渡す
	if (deps.on_notice) deps.on_notice(event.empty() ? *text : headline, ts);
	const bool merged = event.empty() ? is_merged_notice(*text) : event == "merged" || event == "bypass_merged";
	if (merged && deps.on_merged_notice) deps.on_merged_notice();
	return json(202, Json{{"accepted", true}, {"checkout_published", pr::checkout_published_json(published)}});
}

ServerResponse lock(const RevisorWriteRouteDeps& deps, const ServerRequest& request) {
	const auto result = checkouts::checkout_lock_route(deps.lock, query_first(request, "repo_path"), query_first(request, "branch"),
		query_first(request, "repo_origin"));
	return json(result.status, result.body);
}

ServerResponse versions(const RevisorWriteRouteDeps& deps, const ServerRequest& request) {
	if (!deps.versions) return json(503, Json{{"error", "revisor_unavailable"}, {"detail", "Revisor への版照会が未設定です。"}});
	const auto query = lapilli::url::parse_query(request.query);
	const auto services = lapilli::url::query_get_all(query, "service");
	const auto result = checkouts::service_versions_route(*deps.versions, services, lapilli::url::query_get(query, "cwd"));
	return json(result.status, result.body);
}

} // namespace

std::optional<pr::LocalPrRequester> local_pr_requester(const config::ModeDecision& mode, const RequestContext& context) {
	if (context.admin_actor == web_sso::AdminActor::Allowed) return pr::LocalPrRequester{"admin-token"};
	const auto& identity = context.web_identity;
	if (!identity) return std::nullopt;
	const bool owner = mode.mode == config::Mode::solo ? mode.owner_cernere_user_id && identity->user_id == *mode.owner_cernere_user_id
													   : web_sso::role_allowed(identity->organization_role);
	if (!owner) return std::nullopt;
	return pr::LocalPrRequester{"web:" + identity->organization_id + ":" + identity->user_id};
}

checkouts::RepoContext inspect_implementation_repo(const std::string& cwd) {
	const auto fail = [](const std::string& reason) { return std::runtime_error("implementation bind: repository/" + reason); };
	const auto requested = trim(cwd);
	if (requested.empty() || !lapilli::fs::from_utf8(requested).is_absolute()) throw fail("invalid_cwd");
	const auto git = [&fail](const std::string& dir, const std::vector<std::string>& args) {
		lapilli::process::Spec spec;
		spec.argv = {"git", "-C", dir};
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.timeout = std::chrono::milliseconds(5000);
		spec.max_stdout = 64u << 10;
		spec.max_stderr = 16u << 10;
		spec.stderr_tail_only = true;
		const auto result = lapilli::process::run(spec);
		if (result.spawn_error) throw fail("git_unavailable");
		if (result.timed_out) throw fail("git_timeout");
		//origin の設定が無いときだけ config --get は 1 で終わる
		if (args.front() == "config" && result.exit_code == 1) return std::string();
		if (!result.ok()) {
			static const std::regex dubious("dubious ownership", std::regex::icase);
			static const std::regex not_repo("not a git repository", std::regex::icase);
			if (std::regex_search(result.err, dubious)) throw fail("git_ownership");
			if (std::regex_search(result.err, not_repo)) throw fail("git_not_repository");
			throw fail("git_failed");
		}
		return trim(result.out);
	};
	const auto top = git(requested, {"rev-parse", "--show-toplevel"});
	const auto repo_path = lapilli::fs::to_utf8(std::filesystem::absolute(lapilli::fs::from_utf8(top)).lexically_normal());
	const auto branch = git(repo_path, {"branch", "--show-current"});
	const auto origin = git(repo_path, {"config", "--get", "remote.origin.url"});
	if (branch.empty()) throw fail("unnamed_branch");
	return checkouts::RepoContext{repo_path, origin.empty() ? std::nullopt : std::optional<std::string>(origin)};
}

bool is_merged_notice(const std::string& text) {
	const auto line = text.substr(0, text.find('\n'));
	//審査を通さないマージ。Revisor は「Test OK」と書けないので、別の 1 行目で送る
	static const std::string bypass = "⚠️ Revisor バイパスマージ: ";
	if (line.size() > bypass.size() && line.compare(0, bypass.size(), bypass) == 0) return true;
	static const std::string head = "✅ Revisor レビュー完了: ";
	static const std::string tail = " は Test OK で自動マージされました。";
	return line.size() > head.size() + tail.size() && line.compare(0, head.size(), head) == 0 &&
		line.compare(line.size() - tail.size(), tail.size(), tail) == 0;
}

bool revisor_write_needs_lane(const ServerRequest& request) {
	const std::string_view path = request.path;
	return path.substr(0, kLocalPrefix.size()) == kLocalPrefix || path == kNoticePath || path == kLockPath || path == kVersionsPath;
}

std::optional<ServerResponse> handle_revisor_write(const RevisorWriteRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string& path = request.path;
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (path == kNoticePath) {
		if (request.method != "POST") return error(405, "method_not_allowed");
		return notice(deps, request);
	}
	if (path == kLockPath) {
		if (!read) return error(405, "method_not_allowed");
		return lock(deps, request);
	}
	if (path == kVersionsPath || path == std::string(kVersionsPath) + "/") {
		if (!read) return error(405, "method_not_allowed");
		return versions(deps, request);
	}
	//GET の /v1/prs/... は読み口 (pr_routes) が答える
	if (request.method != "POST") return std::nullopt;
	if (path == kLocalPrefix) return error(503, "local_pr_submission_unavailable");
	if (path == std::string(kLocalPrefix) + "/direct") return direct(deps, request);
	if (path.size() <= kLocalPrefix.size() + 1 || path.compare(0, kLocalPrefix.size() + 1, std::string(kLocalPrefix) + "/") != 0) return std::nullopt;
	const auto rest = path.substr(kLocalPrefix.size() + 1);
	const auto slash = rest.find('/');
	if (slash == std::string::npos) return std::nullopt;
	const auto action = rest.substr(slash + 1);
	const auto id = lapilli::url::decode_uri_component(rest.substr(0, slash)).value_or(rest.substr(0, slash));
	if (action == "merge") return merge(deps, request, context, id);
	if (action == "close") return close(deps, request, context, id);
	if (action == "fast-lane") return error(503, "local_pr_fast_lane_unavailable");
	return std::nullopt;
}

} // namespace concordia::http
