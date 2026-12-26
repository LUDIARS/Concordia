// Domain: revisor-local-pr
// Revisor の Test Workflow の読み取り (TS 版 src/pr/revisor-test-workflow-client.ts の listOpenLocalPrs・listTerminalLocalPrs・
// getProductDetail・parseLocalPrDetail と、src/pr/revisor-review-report.ts の parseReviewReport の写し、計画の決定 45、P7i)。
// 審査の掲示 (Test Forum、notify/test_forum.hpp) の候補の元。listProducts (旧 Test OK 一覧) は使う所が無いので写さない。
//   - ポートは Excubitor の "revisor" (観測値 → catalog の宣言)。照会の結果も一覧と同じ時間だけ使い回す
//   - 読み取りは loopback。workflow token は設定があるときだけ Bearer で送り、要求のたびに解決する。x-concordia-actor: concordia を付ける
//   - 一覧は 5 秒の間 1 回に畳む (同じ一覧の取得中なら同じ結果を待つ)。invalidate_reads で捨てる。1 件の詳細は畳まない
//   - 失敗の文は TS 版と同じ。届かないときの原因は Node の fetch と同じ "fetch failed"、時間切れは "timeout after <ms>ms"
//   - 寛容な読み方も TS 版と同じ (配列は JS と同じく object として読む。ci に null が混ざると TS 版と同じ TypeError の文で投げる)
#pragma once
#include "excubitor/client.hpp"
#include "pr/revisor.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::pr {

struct TestOutput {
	std::string text;
	bool truncated = false;
};

//登録チェック 1 件 (TS 版 RevisorCheckResult)
struct CheckResult {
	std::string name;
	std::string status;
	std::optional<double> exit_code;
	std::optional<double> duration_ms;
	std::optional<std::string> reason;
	std::optional<TestOutput> output;
};

//TS 版 RevisorFailedTest
struct FailedTest {
	std::string name;
	std::optional<double> exit_code;
	std::optional<std::string> reason;
	std::optional<TestOutput> output;
};

struct RiskFactor {
	std::string code;
	double points = 0;
	std::string detail;
};

struct RuntimeVerification {
	bool required = false;
	std::optional<double> score;
	std::vector<std::string> evidence;
	std::vector<RiskFactor> factors;
};

//TS 版 RevisorReviewReportEntry / RevisorReviewReport (version は 1 だけ)
struct ReviewReportEntry {
	std::string id;
	std::string kind;
	std::string label;
	std::string status;
	std::string at;
	std::string content;
};

struct ReviewReport {
	std::string attempt_id;
	std::string head_sha;
	std::vector<ReviewReportEntry> entries;
};

struct AutoMerge {
	bool merged = false;
	std::string reason;
};

//TS 版 RevisorLocalPrDetail (並びも TS 版と同じ。指紋は JSON にした形から取る)
struct LocalPrDetail {
	std::optional<ReviewReport> review_report;
	std::optional<std::string> title;
	std::optional<std::string> head_sha;
	std::optional<std::string> check_status;
	std::vector<CheckResult> checks;
	std::optional<std::vector<RiskFactor>> merge_risk_factors;
	std::optional<RuntimeVerification> runtime_verification;
	std::optional<std::string> author;
	std::optional<std::string> head_ref;
	std::optional<std::string> base_ref;
	std::optional<std::string> body;
	std::optional<std::string> decision_state;
	std::optional<std::string> decision_label;
	bool mergeable = false;
	std::vector<std::string> blockers;
	std::optional<double> risk_score;
	std::optional<double> risk_threshold;
	std::optional<std::string> risk_band_label;
	bool runtime_verification_required = false;
	std::optional<double> tests_passed;
	std::optional<double> tests_ran;
	std::vector<FailedTest> failed_tests;
	std::optional<std::string> review_error;
	std::optional<std::string> security_status;
	std::optional<AutoMerge> auto_merge;
};

//TS 版 parseReviewReport。value が nullptr (undefined) か null なら nullopt。形が違えば std::runtime_error
std::optional<ReviewReport> parse_review_report(const lapilli::Json* value);
//TS 版 parseLocalPrDetail。object (配列を含む) でなければ nullopt。審査の記録の形が違えば投げる
std::optional<LocalPrDetail> parse_local_pr_detail(const lapilli::Json* value);
//JSON.stringify(detail) と同じ鍵の並び
lapilli::Json local_pr_detail_json(const LocalPrDetail& detail);
lapilli::Json review_report_json(const ReviewReport& report);

//TS 版 RevisorOpenLocalPr
struct OpenLocalPr {
	std::string id;
	std::string repository;
	double number = 0;
	std::string title;
	std::string head_ref;
	std::string head_sha;
	std::optional<std::string> reviewed_head_sha;
	std::string repository_root_path;
	std::string check_status;
	std::optional<std::string> session_id;
	LocalPrDetail detail;
};
lapilli::Json open_local_pr_json(const OpenLocalPr& pr);

//TS 版 RevisorTerminalLocalPr
struct TerminalLocalPr {
	std::optional<std::string> pull_request_id;
	std::optional<int> review_report_version;	//1 のときだけ
	std::string repository;
	double number = 0;
	std::string status;	//merged | closed
	std::optional<std::string> merge_commit_sha;
};
lapilli::Json terminal_local_pr_json(const TerminalLocalPr& pr);

//一覧の応答を読む (TS 版 listOpenLocalPrs / listTerminalLocalPrs の後半)。形が違えば std::runtime_error
std::vector<OpenLocalPr> parse_open_local_prs(const lapilli::Json& prs_body, const lapilli::Json& repositories_body);
std::vector<TerminalLocalPr> parse_terminal_local_prs(const lapilli::Json& body);

inline constexpr std::int64_t kTestWorkflowTimeoutMs = 10000;
inline constexpr std::int64_t kTestWorkflowReadCacheTtlMs = 5000;

struct TestWorkflowClientOptions {
	//Excubitor の "revisor" (届かなければ throw、未登録は nullopt)
	std::function<std::optional<excubitor::Service>()> find;
	RevisorFetch fetch;	//空なら lapilli::http::fetch
	//workflow token (空なら送らない)。要求のたびに呼ぶ
	std::function<std::string()> token;
	std::int64_t timeout_ms = kTestWorkflowTimeoutMs;
	std::int64_t read_cache_ttl_ms = kTestWorkflowReadCacheTtlMs;
	std::function<std::int64_t()> now;	//空なら shared::now_ms
};

//審査の掲示が読む口 (テストは関数を差し替える)
struct TestWorkflowSource {
	std::function<std::vector<OpenLocalPr>()> list_open;
	std::function<std::vector<TerminalLocalPr>()> list_terminal;
	std::function<LocalPrDetail(const std::string& pull_request_id)> detail;
	std::function<void()> invalidate;
};

class TestWorkflowClient {
public:
	explicit TestWorkflowClient(TestWorkflowClientOptions options);
	~TestWorkflowClient();
	TestWorkflowClient(const TestWorkflowClient&) = delete;
	TestWorkflowClient& operator=(const TestWorkflowClient&) = delete;

	std::vector<OpenLocalPr> list_open_local_prs() const;
	std::vector<TerminalLocalPr> list_terminal_local_prs() const;
	LocalPrDetail get_product_detail(const std::string& pull_request_id) const;
	//一覧と Excubitor の照会の使い回しを捨てる (PR が変わった直後に取り直す)
	void invalidate_reads() const;
	TestWorkflowSource source() const;

private:
	lapilli::Json get_list_json(const std::string& path) const;
	lapilli::Json get_json(const std::string& path) const;
	struct Caches;
	TestWorkflowClientOptions options_;
	std::unique_ptr<Caches> caches_;
};

} // namespace concordia::pr
