// Domain: revisor-local-pr
// Revisor の Test Workflow の読み取り (P7i)。説明は test_workflow.hpp。
#include "pr/test_workflow.hpp"

#include "excubitor/service_port.hpp"
#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <cmath>
#include <future>
#include <map>
#include <stdexcept>

namespace concordia::pr {

namespace {

using lapilli::Json;

constexpr const char* kOpenPath = "/v1/local-prs?state=open";
constexpr const char* kTerminalPath = "/v1/local-prs?view=summary";
constexpr const char* kRepositoriesPath = "/v1/repositories";
constexpr const char* kServiceKey = "service:revisor";

//JS の obj.key (object でなければ・鍵が無ければ undefined = nullptr)。配列の名前つきの鍵は JSON には無いので undefined
const Json* member(const Json* value, const char* key) {
	if (!value || !value->is_object()) return nullptr;
	const auto found = value->find(key);
	return found == value->end() ? nullptr : &*found;
}

//!value || typeof value !== "object" の逆 (null は外れ、配列は入る)
bool is_objectish(const Json* value) { return value && (value->is_object() || value->is_array()); }

bool is_string(const Json* value) { return value && value->is_string(); }

//TS 版 nonEmptyString (JS の trim)
bool non_empty_string(const Json* value) { return is_string(value) && !lapilli::text::js_trim(value->get<std::string>()).empty(); }

//TS 版 asStringOrNull
std::optional<std::string> string_or_null(const Json* value) {
	if (!non_empty_string(value)) return std::nullopt;
	return value->get<std::string>();
}

//TS 版 asNumberOrNull (JSON の数は有限)
std::optional<double> number_or_null(const Json* value) {
	if (!value || !value->is_number()) return std::nullopt;
	const double number = value->get<double>();
	if (!std::isfinite(number)) return std::nullopt;
	return number;
}

bool is_integer(const Json* value) {
	if (!value || !value->is_number()) return false;
	const double number = value->get<double>();
	return std::isfinite(number) && std::floor(number) == number;
}

bool is_true(const Json* value) { return value && value->is_boolean() && value->get<bool>(); }

bool equals_string(const Json* value, std::string_view text) { return is_string(value) && value->get<std::string>() == text; }

//Date.parse が数を返すか (Revisor は toISOString の形で書く。時差つき ISO・日付だけ・時差なしの ISO を受ける)
bool date_parses(const std::string& text) {
	if (shared::parse_iso_ms(text)) return true;
	const auto digits = [&text](std::size_t from, std::size_t count) {
		if (from + count > text.size()) return false;
		for (std::size_t i = from; i < from + count; ++i) {
			if (text[i] < '0' || text[i] > '9') return false;
		}
		return true;
	};
	if (text.size() == 4 && digits(0, 4)) return true;
	if (text.size() == 7 && digits(0, 4) && text[4] == '-' && digits(5, 2)) return true;
	if (text.size() < 10 || !digits(0, 4) || text[4] != '-' || !digits(5, 2) || text[7] != '-' || !digits(8, 2)) return false;
	const int month = shared::require_integer<int>(text.substr(5, 2));
	const int day = shared::require_integer<int>(text.substr(8, 2));
	if (month < 1 || month > 12 || day < 1 || day > 31) return false;
	if (text.size() == 10) return true;
	//時差なし: YYYY-MM-DDTHH:MM(:SS(.f+)?)?
	if (text[10] != 'T' || !digits(11, 2) || text.size() < 16 || text[13] != ':' || !digits(14, 2)) return false;
	if (shared::require_integer<int>(text.substr(11, 2)) > 24 || shared::require_integer<int>(text.substr(14, 2)) > 59) return false;
	if (text.size() == 16) return true;
	if (text[16] != ':' || !digits(17, 2) || shared::require_integer<int>(text.substr(17, 2)) > 59) return false;
	if (text.size() == 19) return true;
	if (text[19] != '.' || text.size() == 20) return false;
	return digits(20, text.size() - 20);
}

std::optional<TestOutput> output_of(const Json* entry) {
	const Json* output = member(entry, "output");
	if (!is_objectish(output)) return std::nullopt;
	const Json* text = member(output, "text");
	if (!is_string(text)) return std::nullopt;
	return TestOutput{text->get<std::string>(), is_true(member(output, "truncated"))};
}

//TS 版 parseRiskFactors (factors 配列が無ければ nullopt)
std::optional<std::vector<RiskFactor>> parse_risk_factors(const Json* value) {
	if (!is_objectish(value)) return std::nullopt;
	const Json* factors = member(value, "factors");
	if (!factors || !factors->is_array()) return std::nullopt;
	std::vector<RiskFactor> out;
	for (const auto& item : *factors) {
		if (!is_objectish(&item)) continue;
		const auto points = number_or_null(member(&item, "points"));
		const auto detail = string_or_null(member(&item, "detail"));
		if (!points || !detail) continue;
		out.push_back(RiskFactor{string_or_null(member(&item, "code")).value_or(""), *points, *detail});
	}
	return out;
}

Json opt(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }
Json opt(const std::optional<double>& value) { return value ? Json(*value) : Json(nullptr); }

Json output_json(const std::optional<TestOutput>& output) {
	if (!output) return nullptr;
	Json out = Json::object();
	out["text"] = output->text;
	out["truncated"] = output->truncated;
	return out;
}

Json factors_json(const std::vector<RiskFactor>& factors) {
	Json out = Json::array();
	for (const auto& factor : factors) {
		Json item = Json::object();
		item["code"] = factor.code;
		item["points"] = factor.points;
		item["detail"] = factor.detail;
		out.push_back(std::move(item));
	}
	return out;
}

std::optional<OpenLocalPr> parse_open_local_pr(const Json& row, const std::map<std::string, std::string>& root_paths) {
	if (!is_objectish(&row)) return std::nullopt;
	if (!equals_string(member(&row, "status"), "open")) return std::nullopt;
	const Json* repository = member(&row, "repository");
	std::optional<std::string> root_path;
	if (is_string(repository)) {
		const auto found = root_paths.find(repository->get<std::string>());
		if (found != root_paths.end()) root_path = found->second;
	}
	const Json* number = member(&row, "number");
	if (!non_empty_string(member(&row, "id")) || !non_empty_string(repository) || !is_integer(number) || !is_string(member(&row, "title")) ||
		!non_empty_string(member(&row, "headRef")) || !non_empty_string(member(&row, "headSha")) || !non_empty_string(member(&row, "checkStatus")) ||
		!root_path || root_path->empty()) {
		return std::nullopt;
	}
	auto detail = parse_local_pr_detail(&row);
	if (!detail) return std::nullopt;
	OpenLocalPr pr;
	pr.id = member(&row, "id")->get<std::string>();
	pr.repository = repository->get<std::string>();
	pr.number = number->get<double>();
	pr.title = member(&row, "title")->get<std::string>();
	pr.head_ref = member(&row, "headRef")->get<std::string>();
	pr.head_sha = member(&row, "headSha")->get<std::string>();
	if (non_empty_string(member(&row, "reviewedHeadSha"))) pr.reviewed_head_sha = member(&row, "reviewedHeadSha")->get<std::string>();
	pr.repository_root_path = *root_path;
	pr.check_status = member(&row, "checkStatus")->get<std::string>();
	if (non_empty_string(member(&row, "sessionId"))) pr.session_id = member(&row, "sessionId")->get<std::string>();
	pr.detail = std::move(*detail);
	return pr;
}

bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

//TS 版 asGitObjectIdOrNull (trim して 40 か 64 桁の 16 進)
std::optional<std::string> git_object_id(const Json* value) {
	if (!is_string(value)) return std::nullopt;
	const auto trimmed = lapilli::text::js_trim(value->get<std::string>());
	if (trimmed.size() != 40 && trimmed.size() != 64) return std::nullopt;
	for (const char c : trimmed) {
		if (!is_hex(c)) return std::nullopt;
	}
	return trimmed;
}

std::optional<TerminalLocalPr> parse_terminal_local_pr(const Json& row) {
	if (!is_objectish(&row)) return std::nullopt;
	const Json* number = member(&row, "number");
	const Json* status = member(&row, "status");
	if (!non_empty_string(member(&row, "repository")) || !is_integer(number) || number->get<double>() <= 0 ||
		!(equals_string(status, "merged") || equals_string(status, "closed"))) {
		return std::nullopt;
	}
	TerminalLocalPr pr;
	if (non_empty_string(member(&row, "id"))) pr.pull_request_id = member(&row, "id")->get<std::string>();
	const Json* version = member(&row, "reviewReportVersion");
	if (version && version->is_number() && version->get<double>() == 1) pr.review_report_version = 1;
	pr.repository = member(&row, "repository")->get<std::string>();
	pr.number = number->get<double>();
	pr.status = status->get<std::string>();
	pr.merge_commit_sha = git_object_id(member(&row, "mergeCommitSha"));
	return pr;
}

std::runtime_error invalid_list() { return std::runtime_error("Revisor returned an invalid local PR list response"); }

} // namespace

std::optional<ReviewReport> parse_review_report(const Json* value) {
	if (!value || value->is_null()) return std::nullopt;
	if (!value->is_object() && !value->is_array()) throw std::runtime_error("Invalid Revisor review report");
	const Json* version = member(value, "version");
	const Json* attempt = member(value, "attemptId");
	const Json* head = member(value, "headSha");
	const Json* entries = member(value, "entries");
	if (!version || !version->is_number() || version->get<double>() != 1 || !is_string(attempt) || attempt->get<std::string>().empty() ||
		!is_string(head) || head->get<std::string>().empty() || !entries || !entries->is_array()) {
		throw std::runtime_error("Invalid Revisor review report envelope");
	}
	ReviewReport report;
	report.attempt_id = attempt->get<std::string>();
	report.head_sha = head->get<std::string>();
	for (const auto& raw : *entries) {
		//!raw (null・false・0・"") と object でないもの
		if (!raw.is_object() && !raw.is_array()) throw std::runtime_error("Invalid Revisor review entry");
		const Json* id = member(&raw, "id");
		const Json* kind = member(&raw, "kind");
		const Json* label = member(&raw, "label");
		const Json* status = member(&raw, "status");
		const Json* at = member(&raw, "at");
		const Json* content = member(&raw, "content");
		if (!is_string(id) || id->get<std::string>().empty() || !is_string(kind) || !is_string(label) || !is_string(status) || !is_string(at) ||
			!date_parses(at->get<std::string>()) || !is_string(content)) {
			throw std::runtime_error("Invalid Revisor review entry fields");
		}
		report.entries.push_back(ReviewReportEntry{id->get<std::string>(), kind->get<std::string>(), label->get<std::string>(),
			status->get<std::string>(), at->get<std::string>(), content->get<std::string>()});
	}
	return report;
}

std::optional<LocalPrDetail> parse_local_pr_detail(const Json* value) {
	if (!is_objectish(value)) return std::nullopt;
	const Json* pr = value;
	const Json* decision_raw = member(pr, "decision");
	const Json* decision = is_objectish(decision_raw) ? decision_raw : nullptr;
	const Json* ci_raw = member(pr, "ci");
	const Json* ci = ci_raw && ci_raw->is_array() ? ci_raw : nullptr;
	LocalPrDetail detail;
	double skipped = 0;
	if (ci) {
		for (const auto& entry : *ci) {
			//TS 版は entry.status を読むので、null の要素で TypeError になる
			if (entry.is_null()) throw std::runtime_error("Cannot read properties of null (reading 'status')");
			if (equals_string(member(&entry, "status"), "skipped")) skipped += 1;
		}
		for (const auto& entry : *ci) {
			if (!equals_string(member(&entry, "status"), "failed") || !non_empty_string(member(&entry, "name"))) continue;
			detail.failed_tests.push_back(FailedTest{member(&entry, "name")->get<std::string>(), number_or_null(member(&entry, "exitCode")),
				string_or_null(member(&entry, "reason")), output_of(&entry)});
		}
	}
	const Json* security = member(pr, "security");
	const Json* auto_merge = member(pr, "autoMerge");
	const Json* runtime = member(pr, "runtimeVerification");
	detail.review_report = parse_review_report(member(pr, "reviewReport"));
	detail.title = string_or_null(member(pr, "title"));
	detail.head_sha = string_or_null(member(pr, "headSha"));
	detail.check_status = string_or_null(member(pr, "checkStatus"));
	if (ci) {
		for (const auto& entry : *ci) {
			CheckResult check;
			check.name = string_or_null(member(&entry, "name")).value_or("名称未取得");
			check.status = string_or_null(member(&entry, "status")).value_or("unknown");
			check.exit_code = number_or_null(member(&entry, "exitCode"));
			check.duration_ms = number_or_null(member(&entry, "durationMs"));
			check.reason = string_or_null(member(&entry, "reason"));
			check.output = output_of(&entry);
			detail.checks.push_back(std::move(check));
		}
	}
	detail.merge_risk_factors = parse_risk_factors(member(pr, "mergeRisk"));
	if (is_objectish(runtime)) {
		const Json* required = member(runtime, "required");
		if (required && required->is_boolean()) {
			RuntimeVerification verification;
			verification.required = required->get<bool>();
			verification.score = number_or_null(member(runtime, "score"));
			const Json* evidence = member(runtime, "evidence");
			if (evidence && evidence->is_array()) {
				for (const auto& item : *evidence) {
					if (item.is_string()) verification.evidence.push_back(item.get<std::string>());
				}
			}
			verification.factors = parse_risk_factors(runtime).value_or(std::vector<RiskFactor>{});
			detail.runtime_verification = std::move(verification);
		}
	}
	detail.author = string_or_null(member(pr, "author"));
	detail.head_ref = string_or_null(member(pr, "headRef"));
	detail.base_ref = string_or_null(member(pr, "baseRef"));
	detail.body = string_or_null(member(pr, "body"));
	detail.decision_state = string_or_null(member(decision, "state"));
	detail.decision_label = string_or_null(member(decision, "label"));
	detail.mergeable = is_true(member(decision, "mergeable"));
	const Json* blockers = member(decision, "blockers");
	if (blockers && blockers->is_array()) {
		for (const auto& item : *blockers) {
			if (item.is_string()) detail.blockers.push_back(item.get<std::string>());
		}
	}
	detail.risk_score = number_or_null(member(decision, "riskScore"));
	detail.risk_threshold = number_or_null(member(decision, "riskThreshold"));
	detail.risk_band_label = string_or_null(member(decision, "riskBandLabel"));
	detail.runtime_verification_required = is_true(member(decision, "runtimeVerificationRequired"));
	if (ci) {
		double passed = 0;
		for (const auto& entry : *ci) {
			if (equals_string(member(&entry, "status"), "passed")) passed += 1;
		}
		detail.tests_passed = passed;
		detail.tests_ran = static_cast<double>(ci->size()) - skipped;
	}
	detail.review_error = string_or_null(member(pr, "error"));
	detail.security_status = is_objectish(security) ? string_or_null(member(security, "status")) : std::nullopt;
	if (is_objectish(auto_merge)) {
		const Json* merged = member(auto_merge, "merged");
		if (merged && merged->is_boolean()) detail.auto_merge = AutoMerge{merged->get<bool>(), string_or_null(member(auto_merge, "reason")).value_or("")};
	}
	return detail;
}

Json review_report_json(const ReviewReport& report) {
	Json out = Json::object();
	out["version"] = 1;
	out["attemptId"] = report.attempt_id;
	out["headSha"] = report.head_sha;
	Json entries = Json::array();
	for (const auto& entry : report.entries) {
		Json item = Json::object();
		item["id"] = entry.id;
		item["kind"] = entry.kind;
		item["label"] = entry.label;
		item["status"] = entry.status;
		item["at"] = entry.at;
		item["content"] = entry.content;
		entries.push_back(std::move(item));
	}
	out["entries"] = std::move(entries);
	return out;
}

Json local_pr_detail_json(const LocalPrDetail& detail) {
	Json out = Json::object();
	out["reviewReport"] = detail.review_report ? review_report_json(*detail.review_report) : Json(nullptr);
	out["title"] = opt(detail.title);
	out["headSha"] = opt(detail.head_sha);
	out["checkStatus"] = opt(detail.check_status);
	Json checks = Json::array();
	for (const auto& check : detail.checks) {
		Json item = Json::object();
		item["name"] = check.name;
		item["status"] = check.status;
		item["exitCode"] = opt(check.exit_code);
		item["durationMs"] = opt(check.duration_ms);
		item["reason"] = opt(check.reason);
		item["output"] = output_json(check.output);
		checks.push_back(std::move(item));
	}
	out["checks"] = std::move(checks);
	out["mergeRiskFactors"] = detail.merge_risk_factors ? factors_json(*detail.merge_risk_factors) : Json(nullptr);
	if (detail.runtime_verification) {
		Json runtime = Json::object();
		runtime["required"] = detail.runtime_verification->required;
		runtime["score"] = opt(detail.runtime_verification->score);
		runtime["evidence"] = detail.runtime_verification->evidence;
		runtime["factors"] = factors_json(detail.runtime_verification->factors);
		out["runtimeVerification"] = std::move(runtime);
	} else {
		out["runtimeVerification"] = nullptr;
	}
	out["author"] = opt(detail.author);
	out["headRef"] = opt(detail.head_ref);
	out["baseRef"] = opt(detail.base_ref);
	out["body"] = opt(detail.body);
	out["decisionState"] = opt(detail.decision_state);
	out["decisionLabel"] = opt(detail.decision_label);
	out["mergeable"] = detail.mergeable;
	out["blockers"] = detail.blockers;
	out["riskScore"] = opt(detail.risk_score);
	out["riskThreshold"] = opt(detail.risk_threshold);
	out["riskBandLabel"] = opt(detail.risk_band_label);
	out["runtimeVerificationRequired"] = detail.runtime_verification_required;
	out["testsPassed"] = opt(detail.tests_passed);
	out["testsRan"] = opt(detail.tests_ran);
	Json failed = Json::array();
	for (const auto& test : detail.failed_tests) {
		Json item = Json::object();
		item["name"] = test.name;
		item["exitCode"] = opt(test.exit_code);
		item["reason"] = opt(test.reason);
		item["output"] = output_json(test.output);
		failed.push_back(std::move(item));
	}
	out["failedTests"] = std::move(failed);
	out["reviewError"] = opt(detail.review_error);
	out["securityStatus"] = opt(detail.security_status);
	if (detail.auto_merge) {
		Json merge = Json::object();
		merge["merged"] = detail.auto_merge->merged;
		merge["reason"] = detail.auto_merge->reason;
		out["autoMerge"] = std::move(merge);
	} else {
		out["autoMerge"] = nullptr;
	}
	return out;
}

Json open_local_pr_json(const OpenLocalPr& pr) {
	Json out = Json::object();
	out["id"] = pr.id;
	out["repository"] = pr.repository;
	out["number"] = pr.number;
	out["title"] = pr.title;
	out["headRef"] = pr.head_ref;
	out["headSha"] = pr.head_sha;
	out["reviewedHeadSha"] = opt(pr.reviewed_head_sha);
	out["repositoryRootPath"] = pr.repository_root_path;
	out["checkStatus"] = pr.check_status;
	out["sessionId"] = opt(pr.session_id);
	out["detail"] = local_pr_detail_json(pr.detail);
	return out;
}

Json terminal_local_pr_json(const TerminalLocalPr& pr) {
	Json out = Json::object();
	if (pr.pull_request_id) out["pullRequestId"] = *pr.pull_request_id;
	if (pr.review_report_version) out["reviewReportVersion"] = *pr.review_report_version;
	out["repository"] = pr.repository;
	out["number"] = pr.number;
	out["status"] = pr.status;
	out["mergeCommitSha"] = opt(pr.merge_commit_sha);
	return out;
}

std::vector<OpenLocalPr> parse_open_local_prs(const Json& prs_body, const Json& repositories_body) {
	const Json* rows = member(&prs_body, "pullRequests");
	const Json* repositories = member(&repositories_body, "repositories");
	if (!rows || !rows->is_array() || !repositories || !repositories->is_array()) throw invalid_list();
	std::map<std::string, std::string> root_paths;
	for (const auto& value : *repositories) {
		if (!is_objectish(&value)) continue;
		const Json* repository = member(&value, "repository");
		const Json* root = member(&value, "rootPath");
		if (non_empty_string(repository) && non_empty_string(root)) root_paths[repository->get<std::string>()] = root->get<std::string>();
	}
	std::vector<OpenLocalPr> open;
	for (const auto& row : *rows) {
		if (auto parsed = parse_open_local_pr(row, root_paths)) open.push_back(std::move(*parsed));
	}
	return open;
}

std::vector<TerminalLocalPr> parse_terminal_local_prs(const Json& body) {
	const Json* rows = member(&body, "pullRequests");
	if (!rows || !rows->is_array()) throw invalid_list();
	std::vector<TerminalLocalPr> terminal;
	for (const auto& row : *rows) {
		if (auto parsed = parse_terminal_local_pr(row)) terminal.push_back(std::move(*parsed));
	}
	return terminal;
}

struct TestWorkflowClient::Caches {
	Caches(std::int64_t ttl, const std::function<std::int64_t()>& now) : reads(ttl, now), services(ttl, now) {}
	SharedReadCache<Json> reads;
	SharedReadCache<std::optional<excubitor::Service>> services;
};

TestWorkflowClient::TestWorkflowClient(TestWorkflowClientOptions options) : options_(std::move(options)) {
	if (!options_.now) options_.now = shared::now_ms;
	caches_ = std::make_unique<Caches>(options_.read_cache_ttl_ms, options_.now);
}

TestWorkflowClient::~TestWorkflowClient() = default;

void TestWorkflowClient::invalidate_reads() const {
	caches_->reads.invalidate();
	caches_->services.invalidate();
}

Json TestWorkflowClient::get_list_json(const std::string& path) const {
	return caches_->reads.get(path, [this, &path] { return get_json(path); });
}

Json TestWorkflowClient::get_json(const std::string& path) const {
	std::optional<excubitor::Service> service;
	try {
		service = caches_->services.get(kServiceKey, [this]() -> std::optional<excubitor::Service> {
			if (!options_.find) return std::nullopt;
			return options_.find();
		});
	} catch (const std::exception& error) {
		throw std::runtime_error(std::string("Excubitor catalog lookup failed for \"revisor\": ") + error.what());
	}
	const auto port = excubitor::resolve_service_port(service);
	if (!port) throw std::runtime_error("Excubitor service \"revisor\" has no valid port");
	const std::string token = options_.token ? options_.token() : std::string();
	const std::string target = "127.0.0.1:" + std::to_string(*port) + path;
	lapilli::http::ClientRequest request;
	request.method = "GET";
	request.url = "http://" + target;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = std::chrono::milliseconds(options_.timeout_ms);
	request.connect_timeout = std::chrono::milliseconds(options_.timeout_ms);
	request.user_agent = "concordia";
	request.max_body = 64u << 20;
	if (!token.empty()) lapilli::http::set_header(request.headers, "authorization", "Bearer " + token);
	lapilli::http::set_header(request.headers, "x-concordia-actor", "concordia");
	lapilli::http::ClientResponse response;
	try {
		response = options_.fetch ? options_.fetch(request) : lapilli::http::fetch(request);
	} catch (const lapilli::http::FetchError& error) {
		const std::string reason =
			error.kind() == lapilli::http::FetchErrorKind::timeout ? "timeout after " + std::to_string(options_.timeout_ms) + "ms" : "fetch failed";
		throw std::runtime_error("Revisor request to " + target + " failed: " + reason);
	} catch (const std::exception&) {
		throw std::runtime_error("Revisor request to " + target + " failed: fetch failed");
	}
	auto parsed = lapilli::json::try_parse(response.body);
	Json body = parsed ? std::move(*parsed) : Json(nullptr);
	if (!response.ok()) {
		std::string detail;
		const Json* error = member(&body, "error");
		if (is_string(error)) detail = ": " + error->get<std::string>();
		throw std::runtime_error("Revisor test workflow request failed (" + std::to_string(response.status) + ")" + detail);
	}
	return body;
}

std::vector<OpenLocalPr> TestWorkflowClient::list_open_local_prs() const {
	//TS 版と同じく 2 つを同時に読む (どちらかが落ちても両方の要求は出る。投げるのは一覧の方を先に見る)
	auto repositories = std::async(std::launch::async, [this] { return get_list_json(kRepositoriesPath); });
	std::optional<Json> prs;
	std::exception_ptr prs_error;
	try {
		prs = get_list_json(kOpenPath);
	} catch (...) {
		prs_error = std::current_exception();
	}
	std::optional<Json> repos;
	std::exception_ptr repos_error;
	try {
		repos = repositories.get();
	} catch (...) {
		repos_error = std::current_exception();
	}
	if (prs_error) std::rethrow_exception(prs_error);
	if (repos_error) std::rethrow_exception(repos_error);
	return parse_open_local_prs(*prs, *repos);
}

std::vector<TerminalLocalPr> TestWorkflowClient::list_terminal_local_prs() const { return parse_terminal_local_prs(get_list_json(kTerminalPath)); }

LocalPrDetail TestWorkflowClient::get_product_detail(const std::string& pull_request_id) const {
	const Json body = get_json(std::string("/v1/local-prs/") + lapilli::url::encode_uri_component(pull_request_id));
	auto detail = parse_local_pr_detail(member(&body, "pullRequest"));
	if (!detail) throw std::runtime_error("Revisor returned an invalid local PR detail response");
	return std::move(*detail);
}

TestWorkflowSource TestWorkflowClient::source() const {
	TestWorkflowSource out;
	out.list_open = [this] { return list_open_local_prs(); };
	out.list_terminal = [this] { return list_terminal_local_prs(); };
	out.detail = [this](const std::string& id) { return get_product_detail(id); };
	out.invalidate = [this] { invalidate_reads(); };
	return out;
}

} // namespace concordia::pr
