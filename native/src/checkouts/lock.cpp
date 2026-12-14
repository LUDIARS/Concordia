// チェックアウトの錠の判断と、サービスの版の照会 (P7e)。説明は lock.hpp。
#include "checkouts/lock.hpp"

#include "pr/normalize.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <chrono>
#include <regex>
#include <set>

namespace concordia::checkouts {

using lapilli::json::Json;

namespace {

std::string trim(const std::string& text) { return lapilli::text::js_trim(text); }
std::string lower(const std::string& text) { return lapilli::text::ascii_lower(text); }

Json opt_json(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

bool has_credentials(const std::string& value) {
	static const std::regex scheme(R"(^([a-zA-Z][A-Za-z0-9_+.-]*)://([^/]*))");
	std::smatch match;
	if (std::regex_search(value, match, scheme)) return match[2].str().find('@') != std::string::npos;
	//scp の形 user@host:path。password の埋め込み (user:pass@host:path) は断る
	static const std::regex scp(R"(^([^@/]+)@[A-Za-z0-9_.-]+:)");
	if (std::regex_search(value, match, scp)) return match[1].str().find(':') != std::string::npos;
	return value.find('@') != std::string::npos;
}

std::optional<std::string> conflict_repo_key(const LockSession& session, const std::vector<std::string>& roots) {
	const auto declared = session.target_project ? trim(*session.target_project) : std::string();
	if (!declared.empty()) return normalize_repo_key(declared);
	if (!session.repo_path.empty()) {
		const auto key = normalize_repo_key(session.repo_path);
		for (const auto& root : roots) {
			if (!root.empty() && normalize_repo_key(root) == key) return std::nullopt;
		}
	}
	return normalize_repo_key(session.repo_path);
}

std::string session_origin_key(const LockSession& session) {
	return session.repo_origin && !session.repo_origin->empty() ? lower(shared::normalize_repo_origin(*session.repo_origin)) : std::string();
}

bool belongs_to_repo_loosely(const LockSession& session, const std::string& target_key, const std::string& origin_key) {
	if (!origin_key.empty() && session_origin_key(session) == origin_key) return true;
	if (normalize_repo_key(session.repo_path) == target_key) return true;
	const auto declared = session.target_project ? trim(*session.target_project) : std::string();
	return !declared.empty() && normalize_repo_key(declared) == target_key;
}

std::string short_ref(const std::string& ref) {
	auto out = trim(ref);
	if (out.rfind("refs/heads/", 0) == 0) out = out.substr(11);
	return out;
}

Json session_holder(const LockSession& session) {
	return Json{{"kind", "session"}, {"session_id", session.id}, {"task", opt_json(session.current_task)}, {"branch", opt_json(session.branch)},
		{"repo_path", session.repo_path}, {"since", session.started_at}};
}

Json claim_holder(const TestClaim& claim, const LockSession* session) {
	std::optional<std::string> branch = claim.branch ? claim.branch : session ? session->branch : std::nullopt;
	return Json{{"kind", "testing_claim"}, {"session_id", claim.session_id}, {"task", session ? opt_json(session->current_task) : Json(nullptr)},
		{"branch", opt_json(branch)}, {"repo_path", session ? Json(session->repo_path) : Json(nullptr)}, {"service", claim.service},
		{"note", claim.note}, {"since", claim.started_at}};
}

void log(const CheckoutLockDeps& deps, const char* level, const std::string& message) {
	if (deps.log) deps.log(level, message);
}

} // namespace

std::string normalize_repo_key(const std::string& value) {
	auto out = value;
	std::replace(out.begin(), out.end(), '\\', '/');
	while (!out.empty() && out.back() == '/') out.pop_back();
	return lower(out);
}

OriginCheck check_repo_origin(const std::optional<std::string>& raw) {
	const auto value = raw ? trim(*raw) : std::string();
	if (value.empty()) return {false, "", "empty"};
	if (has_credentials(value)) return {false, "", "credentials_present"};
	const auto normalized = shared::normalize_repo_origin(value);
	if (!pr::is_owner_repo(normalized)) return {false, "", "not_canonical"};
	return {true, normalized, ""};
}

std::string repo_name_of(const std::string& origin) {
	const auto slash = origin.rfind('/');
	auto tail = slash == std::string::npos ? origin : origin.substr(slash + 1);
	if (tail.size() >= 4 && lower(tail.substr(tail.size() - 4)) == ".git") tail.resize(tail.size() - 4);
	return lower(tail);
}

std::string repo_dir_name_of(const std::string& repo_path) {
	const auto key = normalize_repo_key(repo_path);
	const auto slash = key.rfind('/');
	return slash == std::string::npos ? key : key.substr(slash + 1);
}

Json evaluate_checkout_lock(const CheckoutLockQuery& query, const std::vector<LockSession>& sessions, const std::vector<TestClaim>& claims,
	const std::vector<std::string>& workspace_roots) {
	std::vector<const LockSession*> active;
	for (const auto& session : sessions) {
		if (session.status == "active") active.push_back(&session);
	}
	const auto target_key = normalize_repo_key(query.repo_path);
	const auto origin_key = lower(shared::normalize_repo_origin(query.repo_origin));
	std::vector<const LockSession*> repo_sessions;
	for (const auto* session : active) {
		const auto key = conflict_repo_key(*session, workspace_roots);
		if (key && *key == target_key) repo_sessions.push_back(session);
	}
	std::vector<const LockSession*> branch_sessions;
	for (const auto* session : active) {
		if (std::find(repo_sessions.begin(), repo_sessions.end(), session) != repo_sessions.end()) continue;
		if (session->branch && !session->branch->empty() && short_ref(*session->branch) == short_ref(query.branch) &&
			belongs_to_repo_loosely(*session, target_key, origin_key)) {
			branch_sessions.push_back(session);
		}
	}
	const auto session_of = [&active](const std::string& id) -> const LockSession* {
		const LockSession* found = nullptr;
		for (const auto* session : active) {
			if (session->id == id) found = session;	//Map と同じく後の行が勝つ
		}
		return found;
	};
	std::vector<const TestClaim*> repo_claims;
	for (const auto& claim : claims) {
		const auto* session = session_of(claim.session_id);
		bool targets = session && belongs_to_repo_loosely(*session, target_key, origin_key);
		if (!targets) {
			const auto service = lower(trim(claim.service));
			if (!service.empty()) {
				//空の repo 名と突き合わせて誤って一致させない
				for (const auto& name : {repo_name_of(query.repo_origin), repo_dir_name_of(query.repo_path)}) {
					if (!name.empty() && name == service) targets = true;
				}
			}
		}
		if (targets) repo_claims.push_back(&claim);
	}
	const auto add_claims = [&](Json& holders) {
		for (const auto* claim : repo_claims) holders.push_back(claim_holder(*claim, session_of(claim->session_id)));
	};
	const auto add_sessions = [](Json& holders, const std::vector<const LockSession*>& list) {
		for (const auto* session : list) holders.push_back(session_holder(*session));
	};
	if (!repo_sessions.empty()) {
		Json holders = Json::array();
		add_sessions(holders, repo_sessions);
		add_claims(holders);
		add_sessions(holders, branch_sessions);
		return Json{{"allowed", false}, {"reason", "session_active"}, {"holders", holders}};
	}
	if (!repo_claims.empty()) {
		Json holders = Json::array();
		add_claims(holders);
		add_sessions(holders, branch_sessions);
		return Json{{"allowed", false}, {"reason", "testing_claim_active"}, {"holders", holders}};
	}
	if (!branch_sessions.empty()) {
		Json holders = Json::array();
		add_sessions(holders, branch_sessions);
		return Json{{"allowed", false}, {"reason", "branch_in_use"}, {"holders", holders}};
	}
	return Json{{"allowed", true}};
}

std::optional<std::vector<TestClaim>> list_active_claims(lapilli::sqlite::Database& db, std::int64_t now_sec) {
	if (db.table_columns("service_test_claims").empty()) return std::nullopt;
	std::vector<TestClaim> out;
	auto statement = db.prepare(R"SQL(SELECT id, service, session_id, branch, note, started_at FROM service_test_claims
         WHERE released_at IS NULL AND started_at > ? ORDER BY started_at DESC)SQL");
	statement.bind_all(now_sec - kTestClaimTtlSec);
	statement.for_each([&out](const lapilli::sqlite::Statement& s) {
		out.push_back({s.column_int64(0), s.column_text(1), s.column_text(2), s.column_optional<std::string>(3),
			s.column_optional<std::string>(4).value_or(""), s.column_int64(5)});
	});
	return out;
}

RouteResult checkout_lock_route(const CheckoutLockDeps& deps, const std::optional<std::string>& repo_path_raw,
	const std::optional<std::string>& branch_raw, const std::optional<std::string>& repo_origin) {
	const auto repo_path = repo_path_raw ? trim(*repo_path_raw) : std::string();
	const auto branch = branch_raw ? trim(*branch_raw) : std::string();
	if (repo_path.empty() || branch.empty()) {
		return {400, Json{{"allowed", false}, {"error", "invalid_query"}, {"detail", "repo_path と branch は必須です。"}}};
	}
	const auto origin = check_repo_origin(repo_origin);
	if (!origin.ok) {
		//原文は出さない (資格情報が混じっているかもしれない)。理由の識別子だけ返す
		log(deps, "warn", "checkout lock query rejected: repo_origin " + origin.reason);
		return {400, Json{{"allowed", false}, {"error", "invalid_repo_origin"}, {"reason", origin.reason}}};
	}
	const auto now = deps.now_sec ? deps.now_sec()
								  : std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	std::optional<std::vector<TestClaim>> claims;
	try {
		if (deps.claims) claims = deps.claims(now);
	} catch (const std::exception& error) {
		//判断の材料が取れなければ許さない (Revisor は 5xx を allowed:false として扱う)
		log(deps, "error", std::string("checkout lock evaluation failed: ") + error.what());
		return {500, Json{{"allowed", false}, {"error", "internal_error"}}};
	}
	if (!claims) {
		log(deps, "warn", "checkout lock unavailable: testing claims repo is not wired");
		return {503, Json{{"allowed", false}, {"error", "claims_unavailable"}}};
	}
	try {
		auto result = evaluate_checkout_lock({origin.origin, repo_path, branch}, deps.sessions ? deps.sessions() : std::vector<LockSession>{},
			*claims, deps.workspace_roots ? deps.workspace_roots() : std::vector<std::string>{});
		if (!result.at("allowed").get<bool>()) {
			log(deps, "info", "checkout lock denied origin=" + origin.origin + " branch=" + branch + " reason=" +
				result.at("reason").get<std::string>() + " holders=" + std::to_string(result.at("holders").size()));
		}
		return {200, result};
	} catch (const std::exception& error) {
		log(deps, "error", std::string("checkout lock evaluation failed: ") + error.what());
		return {500, Json{{"allowed", false}, {"error", "internal_error"}}};
	}
}

std::vector<std::string> expand_selectors(const ProjectLookup& projects, const std::vector<std::string>& selectors) {
	std::vector<std::string> out;
	std::set<std::string> seen;
	for (const auto& selector : selectors) {
		std::size_t start = 0;
		while (start <= selector.size()) {
			auto end = selector.find(',', start);
			if (end == std::string::npos) end = selector.size();
			auto part = trim(selector.substr(start, end - start));
			start = end + 1;
			if (part.empty()) continue;
			if (projects.find_by_code) {
				if (const auto row = projects.find_by_code(part)) part = row->project;
			}
			if (part.empty() || !seen.insert(part).second) continue;
			out.push_back(part);
		}
	}
	return out;
}

std::string resolve_current_project(const ProjectLookup& projects, const std::string& repo_path, const std::optional<std::string>& repo_origin) {
	if (repo_origin && !repo_origin->empty() && projects.find_by_repo_origin) {
		if (const auto row = projects.find_by_repo_origin(*repo_origin)) return row->project;
	}
	const auto key = normalize_repo_key(repo_path);
	for (const auto& row : projects.list ? projects.list() : std::vector<ProjectLookupRow>{}) {
		if (normalize_repo_key(row.repo_path) == key) return row.project;
	}
	throw UnknownProjectError(repo_path + " is not a registered project; name the services explicitly.");
}

Json parse_service_versions(const Json& versions) {
	const auto text = [](const Json& source, const char* key) {
		return source.contains(key) && source[key].is_string() ? source[key] : Json(nullptr);
	};
	const auto integer = [](const Json& source, const char* key) {
		if (!source.contains(key) || !source[key].is_number()) return Json(nullptr);
		const auto value = source[key].get<double>();
		return value == static_cast<double>(static_cast<std::int64_t>(value)) ? Json(static_cast<std::int64_t>(value)) : Json(nullptr);
	};
	Json out = Json::array();
	for (const auto& item : versions) {
		if (!item.is_object()) continue;
		const auto requested = text(item, "requested");
		if (!requested.is_string() || requested.get<std::string>().empty()) continue;
		Json services = Json::array();
		if (item.contains("services") && item["services"].is_array()) {
			for (const auto& row : item["services"]) {
				if (!row.is_object()) continue;
				const auto code = text(row, "service");
				if (!code.is_string() || code.get<std::string>().empty()) continue;
				const auto running_source = row.contains("running") && row["running"].is_object() ? row["running"] : Json::object();
				Json drift = Json::array();
				if (row.contains("drift") && row["drift"].is_array()) {
					for (const auto& kind : row["drift"]) {
						if (kind.is_string()) drift.push_back(kind);
					}
				}
				services.push_back(Json{{"service", code}, {"name", text(row, "name")}, {"repository", text(row, "repository")},
					{"port", integer(row, "port")}, {"version", text(row, "version")},
					{"running", Json{{"reachable", running_source.contains("reachable") && running_source["reachable"].is_boolean() &&
											running_source["reachable"].get<bool>()},
									{"version", text(running_source, "version")}, {"error", text(running_source, "error")}}},
					{"packageVersion", text(row, "packageVersion")}, {"releaseVersion", text(row, "releaseVersion")},
					{"releaseStatus", text(row, "releaseStatus")}, {"latestReleaseTag", text(row, "latestReleaseTag")},
					{"unreleasedCommits", integer(row, "unreleasedCommits")}, {"drift", drift}});
			}
		}
		const bool found = item.contains("found") && item["found"].is_boolean() && item["found"].get<bool>();
		out.push_back(Json{{"requested", requested}, {"found", found}, {"services", services}});
	}
	return out;
}

Json fetch_service_versions(const pr::RevisorFetch& fetch, const std::string& base_url, const std::vector<std::string>& services,
	std::int64_t timeout_ms) {
	if (services.empty()) throw std::runtime_error("At least one service must be named");
	lapilli::url::QueryList query;
	for (const auto& name : services) query.emplace_back("service", name);
	lapilli::http::ClientRequest request;
	request.method = "GET";
	request.url = base_url + "/v1/service-versions?" + lapilli::url::serialize_query(query);
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = std::chrono::milliseconds(timeout_ms);
	request.connect_timeout = std::chrono::milliseconds(timeout_ms);
	request.user_agent = "concordia";
	lapilli::http::set_header(request.headers, "x-concordia-actor", "concordia");
	lapilli::http::ClientResponse response;
	try {
		response = fetch ? fetch(request) : lapilli::http::fetch(request);
	} catch (const lapilli::http::FetchError& error) {
		if (error.kind() == lapilli::http::FetchErrorKind::timeout) throw std::runtime_error("The operation was aborted due to timeout");
		throw std::runtime_error("fetch failed");
	}
	const auto parsed = lapilli::json::try_parse(response.body);
	const Json body = parsed ? *parsed : Json(nullptr);
	if (!response.ok()) {
		const auto detail = body.is_object() && body.contains("error") && body["error"].is_string() ? ": " + body["error"].get<std::string>() : "";
		throw std::runtime_error("Revisor service versions failed (" + std::to_string(response.status) + ")" + detail);
	}
	if (!body.is_object() || !body.contains("versions") || !body["versions"].is_array()) {
		throw std::runtime_error("Revisor returned an invalid service version listing");
	}
	return parse_service_versions(body["versions"]);
}

RouteResult service_versions_route(const ServiceVersionsDeps& deps, const std::vector<std::string>& service_params,
	const std::optional<std::string>& cwd_raw) {
	if (!deps.versions) return {503, Json{{"error", "revisor_unavailable"}, {"detail", "Revisor への版照会が未設定です。"}}};
	std::vector<std::string> explicit_services;
	for (const auto& value : service_params) {
		auto trimmed = trim(value);
		if (!trimmed.empty()) explicit_services.push_back(std::move(trimmed));
	}
	std::vector<std::string> services;
	std::string scope;
	if (!explicit_services.empty()) {
		services = expand_selectors(deps.projects, explicit_services);
		scope = "explicit";
	} else {
		//明示が無いときだけ現在地を見る。cwd が無ければ全サービスへ広げずに止める
		const auto cwd = cwd_raw ? trim(*cwd_raw) : std::string();
		if (cwd.empty()) {
			return {400, Json{{"error", "service_or_cwd_required"}, {"detail", "service を指定するか、 現在の作業ディレクトリを cwd で渡してください。"}}};
		}
		try {
			if (!deps.inspect_repo) throw std::runtime_error("implementation bind: repository/invalid_cwd");
			const auto context = deps.inspect_repo(cwd);
			services = {resolve_current_project(deps.projects, context.repo_path, context.repo_origin)};
		} catch (const UnknownProjectError& error) {
			return {400, Json{{"error", "project_not_registered"}, {"detail", error.what()}}};
		} catch (const std::exception& error) {
			return {400, Json{{"error", "invalid_cwd"}, {"detail", error.what()}}};
		}
		scope = "current_project";
	}
	try {
		return {200, Json{{"scope", scope}, {"requested", services}, {"versions", deps.versions(services)}}};
	} catch (const std::exception& error) {
		if (deps.warn) deps.warn(std::string("service version lookup failed: ") + error.what());
		return {502, Json{{"error", "revisor_request_failed"}, {"detail", error.what()}}};
	}
}

} // namespace concordia::checkouts
