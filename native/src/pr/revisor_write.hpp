// Domain: revisor-local-pr
// Revisor の local PR の書く側と、それを支える読み取り (P7e)。TS 版の次の写し:
//   - src/pr/revisor-client.ts のマージ・取り下げ・昇格 (mutateLocalPr)・対象の 1 件 (getLocalPr)・単一取得 (getLocalPrDetail)・
//     マージ済みの要約 (listMergedLocalPrFactsSince)・ブランチ / セッションからの照合
//   - src/pr/revisor-merge-outcome.ts (マージの失敗の分け方と返してよい文)
//   - src/pr/revisor-local-pr-client.ts・revisor-local-pr-types.ts (提出の口: 登録の一覧・open の照合・提出・再審査・昇格)
//   - src/pr/revisor-branch-lookup.ts・revisor-repository-open-prs.ts・settled-local-pr-cache.ts
// 変更系 (merge / close / fast-lane / 提出) は revisor_config の workflow token を要求ごとに読んで Bearer で送る。読み取りには送らない。
// token はログにも例外の本文にも出さない。Revisor の場所は Excubitor の "revisor" (決定 37・40)。
#pragma once
#include "pr/revisor.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::pr {

// ---- マージの失敗の分け方 (revisor-merge-outcome.ts) ----

//呼び出し側の次の行動が変わる単位
//unknown の後ろは C++ 版だけの分け方。Revisor が応答に code を付けたときだけ返す
enum class MergeFailureReason {
	already_merged, not_open, conflict, gate_not_passed, unauthorized, unreachable, timeout, unknown,
	not_found, review_outdated, in_progress, security_blocked, publish_failed
};

const char* merge_failure_reason_name(MergeFailureReason reason);

struct MergeFailure {
	MergeFailureReason reason = MergeFailureReason::unknown;
	std::string detail;	//返してよい定型文 (パス・URL を含まない)
	//Revisor がマージせずに断ったか、頼みが届いていないと言い切れる。false なら、済んでいるかを読み直して確かめる
	bool refused = false;
};

//マージ経路の失敗。分類に要る素材 (status・Revisor の error の原文・打ち切りか・応答の code) を持つ。what() は開発者向けで応答には使わない
class RevisorMergeError : public std::runtime_error {
public:
	RevisorMergeError(const std::string& message, std::optional<int> status = std::nullopt, std::optional<std::string> revisor_error = std::nullopt,
		bool timed_out = false, std::optional<std::string> code = std::nullopt)
		: std::runtime_error(message), status_(status), revisor_error_(std::move(revisor_error)), code_(std::move(code)), timed_out_(timed_out) {}
	[[nodiscard]] std::optional<int> status() const noexcept { return status_; }
	[[nodiscard]] const std::optional<std::string>& revisor_error() const noexcept { return revisor_error_; }
	//Revisor の失敗の種類 (REVISOR_…)。Node 版の Revisor は付けない
	[[nodiscard]] const std::optional<std::string>& code() const noexcept { return code_; }
	[[nodiscard]] bool timed_out() const noexcept { return timed_out_; }

private:
	std::optional<int> status_;
	std::optional<std::string> revisor_error_;
	std::optional<std::string> code_;
	bool timed_out_ = false;
};

//Concordia が自分で付ける code。Revisor へ頼みが届いていない (この後に始まることも無い)。status は 408 を添える
inline constexpr const char* kRevisorNotReceived = "CONCORDIA_NOT_RECEIVED";
//同じく、Revisor が何もせずに断った。理由の名前は分からない
inline constexpr const char* kRevisorRefused = "CONCORDIA_REFUSED";

//応答の code を先に見て、無ければ TS 版と同じく 409 の文を読む。RevisorMergeError 以外 (nullptr を含む) は unknown
MergeFailure classify_merge_failure(const std::exception* error);
//応答の code だけから読む理由。code が無い・知らない値なら nullopt (マージにも取り下げにも使う)
std::optional<MergeFailureReason> reason_from_code(const RevisorMergeError& error);

// ---- 提出の口の型 (revisor-local-pr-types.ts・revisor-local-pr-client.ts) ----

struct RepositoryRegistration {
	std::string repository;
	std::string root_path;
	std::string base_ref = "main";
};

//TS 版 RevisorLocalPrSummary (asLocalPr の写した形)
struct LocalPrSummary {
	std::string id;
	double number = 0;
	std::string repository;
	std::string head_ref;
	std::string status;
	std::string check_status;
	std::optional<std::string> head_sha;
	std::optional<std::string> base_sha;
	std::optional<std::string> session_id;
	std::string review_lane = "standard";
	std::optional<std::string> title;
	std::optional<std::string> body;
};

std::optional<RepositoryRegistration> as_repository(const lapilli::Json& value);
std::optional<LocalPrSummary> as_local_pr_summary(const lapilli::Json& value);
lapilli::Json local_pr_summary_json(const LocalPrSummary& pr);

struct SourceLink {
	std::string kind;
	std::string url;
};

struct SubmitLocalPrInput {
	std::string repository;
	std::string title;
	std::string body;
	std::string author;
	std::optional<std::string> session_id;
	std::string head_ref;
	std::optional<std::string> base_ref;
	bool fast_lane = false;
};

//提出の口 (TS 版 RevisorLocalPrGateway)。テストは関数を差し替える
struct LocalPrGateway {
	std::function<std::vector<RepositoryRegistration>()> list_repositories;
	//repository を渡すとそのリポジトリの open だけを詳細付きで返す
	std::function<std::vector<LocalPrSummary>(const std::optional<std::string>& repository)> list_local_pull_requests;
	std::function<LocalPrSummary(const SubmitLocalPrInput&)> submit;
	std::function<LocalPrSummary(const std::string& id, const std::optional<std::string>& session_id)> retry;
	std::function<LocalPrSummary(const std::string& id, const std::string& session_id)> promote;
};

//要約から提出先リポジトリの open な PR を選ぶ (CC-RV-OPEN-LIST-01)
std::vector<LocalPrSummary> select_repository_open_candidates(const std::string& repository, const std::vector<LocalPrSummary>& summaries);
std::vector<LocalPrSummary> list_repository_open_prs(const std::function<std::vector<LocalPrSummary>()>& list_open_summaries,
	const std::function<std::optional<LocalPrSummary>(const std::string&)>& get_detail, const std::string& repository);

//local-pr-lookup.ts
std::optional<RepositoryRegistration> find_registration(const std::optional<std::string>& repository,
	const std::vector<RepositoryRegistration>& registrations);
std::vector<LocalPrSummary> list_open_local_prs_for_repository(const std::optional<std::string>& repository,
	const std::vector<LocalPrSummary>& pull_requests);
std::optional<LocalPrSummary> find_open_local_pr_for_branch(const std::optional<std::string>& repository,
	const std::optional<std::string>& branch, const std::vector<LocalPrSummary>& pull_requests);

// ---- 決着済みの単一取得の覚え (settled-local-pr-cache.ts、CC-RV-SETTLED-CACHE-01) ----

inline constexpr std::int64_t kSettledCacheTtlMs = 30 * 60000;
inline constexpr std::size_t kSettledCacheMaxEntries = 500;

bool is_settled_local_pr_status(const std::string& status);

//Thread-safety: thread-safe (覚えた値と取得中の印は mutex_ の中)。再入: load は鍵の外で呼ぶが、load から同じ id の get を呼ばない (自分の結果を待つ)。now は鍵の中で呼ぶ
class SettledLocalPrCache {
public:
	explicit SettledLocalPrCache(std::function<std::int64_t()> now, std::int64_t ttl_ms = kSettledCacheTtlMs,
		std::size_t max_entries = kSettledCacheMaxEntries);
	//覚えていれば写しを返し、無ければ load で読む。load の失敗はそのまま投げる (同じ id の同時の読みは 1 本にまとめる)
	std::optional<LocalPr> get(const std::string& id, const std::function<std::optional<LocalPr>(const std::string&)>& load);
	std::size_t size() const;

private:
	struct Entry {
		LocalPr pr;
		std::int64_t stored_at = 0;
	};
	std::function<std::int64_t()> now_;
	std::int64_t ttl_ms_;
	std::size_t max_entries_;
	mutable std::mutex mutex_;
	std::list<std::string> order_;	//古い順
	std::map<std::string, Entry> entries_;
	std::map<std::string, std::shared_future<std::optional<LocalPr>>> in_flight_;
};

// ---- ブランチ / セッションからの照合 (revisor-branch-lookup.ts、CC-RV-LIST-SCOPE-01) ----

inline constexpr std::size_t kSettledLookupLimit = 10;

struct BranchLookupSource {
	std::function<std::vector<LocalPr>()> list_open_local_prs;
	std::function<std::vector<LocalPr>()> list_local_pr_summaries;
	std::function<std::optional<LocalPr>(const std::string& id)> get_local_pr_detail;
};

std::optional<LocalPr> match_local_pr_by_branch(const std::vector<LocalPr>& rows, const std::string& repository, const std::string& branch);
std::vector<LocalPr> select_settled_candidates(const std::vector<LocalPr>& summaries, const std::string& repository,
	std::size_t limit = kSettledLookupLimit);
//失敗はそのまま投げる (読めないことを「PR 無し」にしない)
std::optional<LocalPr> find_local_pr_by_branch(const BranchLookupSource& source, const std::string& repository, const std::string& branch);
std::optional<LocalPr> find_local_pr_by_session(const BranchLookupSource& source, const std::string& repository, const std::string& session_id);

// ---- 書く側のクライアント ----

//対象の 1 件 (CC-RV-TARGET-01)
struct LocalPrTarget {
	std::string id;
	std::string repository;
	std::string status;
};

inline constexpr std::int64_t kRevisorMergeTimeoutMs = 180000;
inline constexpr std::int64_t kRevisorSubmissionTimeoutMs = 15000;

class RevisorWork;	//revisor_work.hpp

struct RevisorWriterOptions {
	//マージ・取り下げ・単一取得のポート (TS 版 RevisorClient.resolvePort。Excubitor の観測値 → catalog)。失敗は throw
	std::function<int()> resolve_port;
	//提出の口のポート (TS 版 RevisorEndpointResolver。解決できなければ RevisorRequestError lookup_failed)。空なら resolve_port
	std::function<int()> resolve_submission_port;
	//workflow token (要求ごとに読む。空なら未設定)
	std::function<std::string()> token;
	RevisorFetch fetch;	//空なら lapilli::http::fetch
	std::function<std::int64_t()> now;
	std::int64_t timeout_ms = kRevisorTimeoutMs;
	std::int64_t merge_timeout_ms = kRevisorMergeTimeoutMs;
	std::int64_t submission_timeout_ms = kRevisorSubmissionTimeoutMs;
	std::int64_t summary_timeout_ms = kRevisorSummaryTimeoutMs;
	//マージ・提出・審査のやり直しを、サービス間の通信で頼む口。空なら HTTP の口。RevisorWriter より長く生かす
	RevisorWork* work = nullptr;
};

class RevisorWriter {
public:
	explicit RevisorWriter(RevisorWriterOptions options);

	//変更系。失敗は RevisorMergeError (token 無しは status 401、届かなければ status 無し、打ち切りは timed_out)。work があれば、マージは RevisorWorkContinues も投げる
	void merge_local_pr(const std::string& id) const;
	void close_local_pr(const std::string& id, const std::optional<std::string>& reason) const;
	void promote_local_pr(const std::string& id, const std::string& session_id) const;

	//対象の 1 件。404 は nullopt、それ以外の失敗は throw
	std::optional<LocalPrTarget> get_local_pr(const std::string& id) const;
	//単一取得 (決着済みは覚えた写し)。404 は nullopt、失敗は RevisorRequestError
	std::optional<LocalPr> get_local_pr_detail(const std::string& id) const;
	std::vector<LocalPr> list_open_local_prs() const;
	std::vector<LocalPr> list_local_pr_summaries() const;
	//マージ済みの要約で、updatedAt が since_ms 以降のもの
	std::vector<LocalPr> list_merged_local_pr_facts_since(std::int64_t since_ms) const;
	std::optional<LocalPr> find_local_pr_by_branch(const std::string& repository, const std::string& branch) const;
	std::optional<LocalPr> find_local_pr_by_session(const std::string& repository, const std::string& session_id) const;

	//提出の口 (revisor-local-pr-client.ts)
	std::vector<RepositoryRegistration> list_repositories() const;
	std::vector<LocalPrSummary> list_local_pull_requests(const std::optional<std::string>& repository) const;
	LocalPrSummary submit_local_pull_request(const SubmitLocalPrInput& input) const;
	LocalPrSummary retry_local_pull_request(const std::string& id, const std::optional<std::string>& session_id) const;
	LocalPrSummary promote_local_pull_request(const std::string& id, const std::string& session_id) const;
	LocalPrGateway gateway() const;

private:
	void mutate(const std::string& id, const std::string& action, const std::string& label, const std::optional<lapilli::Json>& body) const;
	//提出の口の要求 1 回 (requestRevisorJson)。allow_not_found の 404 は nullopt
	std::optional<lapilli::Json> submission_request(const std::string& path, const std::string& method, const std::optional<std::string>& body,
		bool allow_not_found) const;
	BranchLookupSource lookup_source() const;

	RevisorWriterOptions options_;
	mutable SettledLocalPrCache settled_;
};

//excubitor::EndpointUnresolved の文を TS 版 RevisorEndpointResolver の文 (lookup_failed) に直す
std::string revisor_unresolved_message_from(const std::string& message);

} // namespace concordia::pr
