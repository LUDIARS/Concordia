// チェックアウトの錠の判断と、サービスの版の照会 (P7e)。TS 版の次の写し:
//   - src/checkouts/origin-identity.ts・lock-evaluator.ts・src/control/conflict-scope.ts の repo キー
//   - src/api/checkouts.ts の GET /v1/checkouts/lock の手順と応答の本文
//   - src/service-versions/service-selectors.ts・revisor-versions-client.ts・src/api/service-versions.ts
// C++ 版にはセッションが無いので、錠の持ち主はテストの宣言 (service_test_claims。P7f までは TS 版の表を読むだけ) に限る。
// 表が読めないときは TS 版の「宣言の口が無い」と同じく 503 (allowed:false) にして、判断の材料が無いまま許さない (決定 41)。
#pragma once
#include "pr/revisor.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::checkouts {

// ---- origin (origin-identity.ts) ----

struct OriginCheck {
	bool ok = false;
	std::string origin;	//ok のとき owner/repo
	std::string reason;	//empty | credentials_present | not_canonical
};

OriginCheck check_repo_origin(const std::optional<std::string>& raw);
std::string repo_name_of(const std::string& origin);
std::string repo_dir_name_of(const std::string& repo_path);
//control/conflict-scope.ts
std::string normalize_repo_key(const std::string& value);

// ---- 錠の判断 (lock-evaluator.ts) ----

//TS 版 SessionRow のうち判断に使う列 (C++ 版は渡す行を持たないが、判断は TS 版のまま写す)
struct LockSession {
	std::string id;
	std::string status;
	std::string repo_path;
	std::optional<std::string> repo_origin;
	std::optional<std::string> target_project;
	std::optional<std::string> branch;
	std::optional<std::string> current_task;
	std::int64_t started_at = 0;
};

struct TestClaim {
	std::int64_t id = 0;
	std::string service;
	std::string session_id;
	std::optional<std::string> branch;
	std::string note;
	std::int64_t started_at = 0;
};

struct CheckoutLockQuery {
	std::string repo_origin;
	std::string repo_path;
	std::string branch;
};

//{allowed:true} か {allowed:false, reason, holders}
lapilli::Json evaluate_checkout_lock(const CheckoutLockQuery& query, const std::vector<LockSession>& sessions,
	const std::vector<TestClaim>& claims, const std::vector<std::string>& workspace_roots);

inline constexpr std::int64_t kTestClaimTtlSec = 60 * 60;

//service_test_claims の生きている宣言 (TS 版 listActive)。表が無ければ nullopt (読めない)
std::optional<std::vector<TestClaim>> list_active_claims(lapilli::sqlite::Database& db, std::int64_t now_sec);

struct CheckoutLockDeps {
	//読めなければ nullopt か throw
	std::function<std::optional<std::vector<TestClaim>>(std::int64_t now_sec)> claims;
	std::function<std::vector<LockSession>()> sessions;
	std::function<std::vector<std::string>()> workspace_roots;
	std::function<void(const std::string& level, const std::string& message)> log;
	std::function<std::int64_t()> now_sec;
};

struct RouteResult {
	int status = 200;
	lapilli::Json body;
};

//GET /v1/checkouts/lock (repo_path・branch・repo_origin は query の値)
RouteResult checkout_lock_route(const CheckoutLockDeps& deps, const std::optional<std::string>& repo_path,
	const std::optional<std::string>& branch, const std::optional<std::string>& repo_origin);

// ---- サービスの版 (service-selectors.ts・revisor-versions-client.ts・api/service-versions.ts) ----

struct ProjectLookupRow {
	std::string code;
	std::string project;
	std::string repo_path;
	std::optional<std::string> repo_origin;
};

struct ProjectLookup {
	std::function<std::vector<ProjectLookupRow>()> list;
	std::function<std::optional<ProjectLookupRow>(const std::string&)> find_by_code;
	std::function<std::optional<ProjectLookupRow>(const std::string&)> find_by_repo_origin;
};

class UnknownProjectError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

std::vector<std::string> expand_selectors(const ProjectLookup& projects, const std::vector<std::string>& selectors);
std::string resolve_current_project(const ProjectLookup& projects, const std::string& repo_path, const std::optional<std::string>& repo_origin);

//Revisor の答えの行を TS 版の形に写す (requested の無い行は捨てる)
lapilli::Json parse_service_versions(const lapilli::Json& versions);

inline constexpr std::int64_t kServiceVersionsTimeoutMs = 15000;

//GET <base>/v1/service-versions?service=... 。失敗は std::runtime_error (TS 版と同じ文)
lapilli::Json fetch_service_versions(const pr::RevisorFetch& fetch, const std::string& base_url, const std::vector<std::string>& services,
	std::int64_t timeout_ms = kServiceVersionsTimeoutMs);

struct RepoContext {
	std::string repo_path;
	std::optional<std::string> repo_origin;
};

struct ServiceVersionsDeps {
	ProjectLookup projects;
	//空なら 503 revisor_unavailable
	std::function<lapilli::Json(const std::vector<std::string>&)> versions;
	std::function<RepoContext(const std::string& cwd)> inspect_repo;
	std::function<void(const std::string&)> warn;
};

RouteResult service_versions_route(const ServiceVersionsDeps& deps, const std::vector<std::string>& service_params,
	const std::optional<std::string>& cwd);

} // namespace concordia::checkouts
