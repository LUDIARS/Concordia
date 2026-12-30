// Domain: revisor-local-pr
// Revisor の local PR の書く側と、それを支える読み取り (P7e)。説明は revisor_write.hpp。
#include "pr/revisor_write.hpp"

#include "pr/revisor_work.hpp"
#include "shared/iso_time.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <chrono>

namespace concordia::pr {

using lapilli::json::Json;

namespace {

const char* const kDetail[] = {
	"対象の local PR は既にマージ済みです。",
	"対象の local PR は open ではないため、マージできません。",
	"head が main と競合しています。rebase して出し直してください。",
	"審査ゲートを通過していないため、マージできません。",
	"Revisor がマージを認可しませんでした (workflow token を確認してください)。",
	"Revisor に到達できませんでした。",
	"Revisor の応答を待ち切れませんでした。Revisor 側は処理を継続している可能性があります。",
	"Revisor がマージを拒否しました。Concordia の管理者に確認してください。",
	"対象の local PR か、そのリポジトリの登録が Revisor にありません。",
	"審査の後に中身か main が変わったため、マージしていません。審査の結果を待って、もう一度マージしてください。",
	"Revisor がこの local PR の審査かマージを進めています。終わってから、もう一度操作してください。",
	"マージ前の安全の確認を通っていないため、マージしていません。Revisor の画面で所見を確認してください。",
	"GitHub の main に反映できませんでした。Revisor の画面で状態を確認してください。",
};

MergeFailure failure(MergeFailureReason reason, bool refused = false) { return {reason, kDetail[static_cast<int>(reason)], refused}; }

//Revisor の native/src/common/failure_code.hpp の値。文が変わっても分類は変わらない
struct CodeReason {
	const char* code;
	MergeFailureReason reason;
};
constexpr CodeReason kCodeReasons[] = {
	{"REVISOR_PR_ALREADY_MERGED", MergeFailureReason::already_merged},
	{"REVISOR_PR_NOT_OPEN", MergeFailureReason::not_open},
	{"REVISOR_MERGE_CONFLICT", MergeFailureReason::conflict},
	{"REVISOR_GATE_NOT_PASSED", MergeFailureReason::gate_not_passed},
	{"REVISOR_FORBIDDEN", MergeFailureReason::unauthorized},
	{"REVISOR_REPOSITORY_NOT_FOUND", MergeFailureReason::not_found},
	{"REVISOR_LOCAL_PR_NOT_FOUND", MergeFailureReason::not_found},
	{"REVISOR_STALE_REVIEW", MergeFailureReason::review_outdated},
	{"REVISOR_REVIEW_IN_PROGRESS", MergeFailureReason::in_progress},
	{"REVISOR_MERGE_IN_PROGRESS", MergeFailureReason::in_progress},
	{"REVISOR_SECURITY_BLOCKED", MergeFailureReason::security_blocked},
	{"REVISOR_SCAN_FAILED", MergeFailureReason::security_blocked},
	{"REVISOR_BASE_MOVED", MergeFailureReason::publish_failed},
	{"REVISOR_PUSH_REJECTED", MergeFailureReason::publish_failed},
	{kRevisorNotReceived, MergeFailureReason::unreachable},
	{kRevisorRefused, MergeFailureReason::unknown},
};

bool contains(const std::string& text, const char* needle) { return text.find(needle) != std::string::npos; }

std::optional<MergeFailureReason> reason_from_text(const std::string& text) {
	const auto lower = lapilli::text::ascii_lower(text);
	if (contains(lower, "already merged") || contains(lower, "has already been merged")) return MergeFailureReason::already_merged;
	if (contains(lower, "conflict")) return MergeFailureReason::conflict;
	if (contains(lower, "rebase")) return MergeFailureReason::conflict;
	if (contains(lower, "not open") || contains(lower, "closed")) return MergeFailureReason::not_open;
	if (contains(lower, "test_ok") || contains(lower, "gate") || contains(lower, "check status") || contains(lower, "required check") ||
		contains(lower, "checks have not")) {
		return MergeFailureReason::gate_not_passed;
	}
	return std::nullopt;
}

std::string repository_key(const std::string& repository) { return lapilli::text::ascii_lower(shared::normalize_repo_origin(repository)); }

std::optional<std::string> opt_string(const Json& row, const char* key) {
	const auto found = row.find(key);
	if (found == row.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

Json number_json(double number) {
	if (lapilli::js_math::js_is_safe_integer(number)) return Json(static_cast<std::int64_t>(number));
	return Json(number);
}

std::int64_t system_now_ms() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

lapilli::http::ClientRequest base_request(const std::string& method, const std::string& url, std::int64_t timeout_ms) {
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = url;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = std::chrono::milliseconds(timeout_ms);
	request.connect_timeout = std::chrono::milliseconds(timeout_ms);
	request.user_agent = "concordia";
	request.max_body = 64u << 20;
	lapilli::http::set_header(request.headers, "x-concordia-actor", "concordia");
	return request;
}

lapilli::http::ClientResponse send(const RevisorFetch& fetch, const lapilli::http::ClientRequest& request) {
	return fetch ? fetch(request) : lapilli::http::fetch(request);
}

//TS 版 requestRevisorJson (allow_not_found の 404 は nullopt)
std::optional<Json> request_revisor_json(const RevisorFetch& fetch, lapilli::http::ClientRequest request, const std::string& label,
	std::int64_t timeout_ms, bool allow_not_found) {
	lapilli::http::ClientResponse response;
	try {
		response = send(fetch, request);
	} catch (const lapilli::http::FetchError& error) {
		if (error.kind() == lapilli::http::FetchErrorKind::timeout) {
			throw RevisorRequestError(label + " timed out after " + std::to_string(timeout_ms) + "ms", "timeout");
		}
		throw RevisorRequestError(label + " request failed: fetch failed", "unreachable");
	} catch (const std::exception&) {
		throw RevisorRequestError(label + " request failed: fetch failed", "unreachable");
	}
	if (allow_not_found && response.status == 404) return std::nullopt;
	auto parsed = lapilli::json::try_parse(response.body);
	Json body = parsed ? std::move(*parsed) : Json(nullptr);
	if (!response.ok()) {
		std::string detail;
		if (body.is_object()) {
			const auto error = body.find("error");
			if (error != body.end() && error->is_string()) detail = ": " + error->get<std::string>();
		}
		throw RevisorRequestError(label + " failed (" + std::to_string(response.status) + ")" + detail, "http_error", response.status);
	}
	return body;
}

std::vector<LocalPrSummary> to_summary_list(const std::optional<Json>& body) {
	if (!body || !body->is_object()) throw RevisorRequestError("Revisor returned an invalid local PR listing", "invalid_response");
	const auto rows = body->find("pullRequests");
	if (rows == body->end() || !rows->is_array()) {
		throw RevisorRequestError("Revisor returned an invalid local PR listing", "invalid_response");
	}
	std::vector<LocalPrSummary> out;
	for (const auto& row : *rows) {
		if (auto pr = as_local_pr_summary(row)) out.push_back(std::move(*pr));
	}
	return out;
}

std::optional<LocalPrSummary> pull_request_of(const std::optional<Json>& body) {
	if (!body || !body->is_object()) return std::nullopt;
	const auto found = body->find("pullRequest");
	if (found == body->end()) return std::nullopt;
	return as_local_pr_summary(*found);
}

} // namespace

const char* merge_failure_reason_name(MergeFailureReason reason) {
	switch (reason) {
	case MergeFailureReason::already_merged: return "already_merged";
	case MergeFailureReason::not_open: return "not_open";
	case MergeFailureReason::conflict: return "conflict";
	case MergeFailureReason::gate_not_passed: return "gate_not_passed";
	case MergeFailureReason::unauthorized: return "unauthorized";
	case MergeFailureReason::unreachable: return "unreachable";
	case MergeFailureReason::timeout: return "timeout";
	case MergeFailureReason::unknown: return "unknown";
	case MergeFailureReason::not_found: return "not_found";
	case MergeFailureReason::review_outdated: return "review_outdated";
	case MergeFailureReason::in_progress: return "in_progress";
	case MergeFailureReason::security_blocked: return "security_blocked";
	case MergeFailureReason::publish_failed: return "publish_failed";
	}
	return "unknown";
}

std::optional<MergeFailureReason> reason_from_code(const RevisorMergeError& error) {
	//code は Revisor が断った答え (4xx) の契約。5xx の本文は、間の別のものが作ったかもしれないので読まない
	if (!error.code() || !error.status() || *error.status() < 400 || *error.status() > 499) return std::nullopt;
	for (const auto& entry : kCodeReasons) {
		if (*error.code() == entry.code) return entry.reason;
	}
	return std::nullopt;
}

MergeFailure classify_merge_failure(const std::exception* error) {
	const auto* merge = dynamic_cast<const RevisorMergeError*>(error);
	if (!merge) return failure(MergeFailureReason::unknown);
	if (merge->timed_out()) return failure(MergeFailureReason::timeout);
	if (!merge->status()) return failure(MergeFailureReason::unreachable);
	//push の失敗は、GitHub に届いた後で答えだけを失ったこともある。断られたとは言い切らない
	if (const auto reason = reason_from_code(*merge)) return failure(*reason, *reason != MergeFailureReason::publish_failed);
	if (*merge->status() == 401 || *merge->status() == 403) return failure(MergeFailureReason::unauthorized, true);
	//状態競合の説明は Revisor の 409 の契約でだけ信用する (5xx の任意の文に "already merged" があっても成功に取らない)
	if (*merge->status() == 409) {
		if (const auto reason = reason_from_text(merge->revisor_error().value_or(""))) return failure(*reason, true);
	}
	return failure(MergeFailureReason::unknown);
}

std::optional<RepositoryRegistration> as_repository(const Json& value) {
	if (!value.is_object()) return std::nullopt;
	const auto repository = opt_string(value, "repository");
	const auto root = opt_string(value, "rootPath");
	if (!repository || !root) return std::nullopt;
	return RepositoryRegistration{*repository, *root, opt_string(value, "baseRef").value_or("main")};
}

std::optional<LocalPrSummary> as_local_pr_summary(const Json& value) {
	if (!value.is_object()) return std::nullopt;
	const auto id = opt_string(value, "id");
	const auto repository = opt_string(value, "repository");
	if (!id || !repository) return std::nullopt;
	LocalPrSummary pr;
	pr.id = *id;
	const auto number = value.find("number");
	pr.number = number != value.end() && number->is_number() ? number->get<double>() : 0;
	pr.repository = *repository;
	pr.head_ref = opt_string(value, "headRef").value_or("");
	pr.status = opt_string(value, "status").value_or("");
	pr.check_status = opt_string(value, "checkStatus").value_or("");
	pr.head_sha = opt_string(value, "headSha");
	pr.base_sha = opt_string(value, "baseSha");
	pr.session_id = opt_string(value, "sessionId");
	pr.review_lane = opt_string(value, "reviewLane").value_or("") == "fast" ? "fast" : "standard";
	pr.title = opt_string(value, "title");
	pr.body = opt_string(value, "body");
	return pr;
}

Json local_pr_summary_json(const LocalPrSummary& pr) {
	Json out = Json::object();
	out["id"] = pr.id;
	out["number"] = number_json(pr.number);
	out["repository"] = pr.repository;
	out["headRef"] = pr.head_ref;
	out["status"] = pr.status;
	out["checkStatus"] = pr.check_status;
	if (pr.head_sha) out["headSha"] = *pr.head_sha;
	if (pr.base_sha) out["baseSha"] = *pr.base_sha;
	out["sessionId"] = pr.session_id ? Json(*pr.session_id) : Json(nullptr);
	out["reviewLane"] = pr.review_lane;
	if (pr.title) out["title"] = *pr.title;
	if (pr.body) out["body"] = *pr.body;
	return out;
}

std::optional<RepositoryRegistration> find_registration(const std::optional<std::string>& repository,
	const std::vector<RepositoryRegistration>& registrations) {
	const auto key = repository ? repository_key(*repository) : std::string();
	if (key.empty()) return std::nullopt;
	for (const auto& row : registrations) {
		if (repository_key(row.repository) == key) return row;
	}
	return std::nullopt;
}

std::vector<LocalPrSummary> list_open_local_prs_for_repository(const std::optional<std::string>& repository,
	const std::vector<LocalPrSummary>& pull_requests) {
	const auto key = repository ? repository_key(*repository) : std::string();
	std::vector<LocalPrSummary> out;
	if (key.empty()) return out;
	for (const auto& pr : pull_requests) {
		if (pr.status == "open" && repository_key(pr.repository) == key) out.push_back(pr);
	}
	return out;
}

std::optional<LocalPrSummary> find_open_local_pr_for_branch(const std::optional<std::string>& repository,
	const std::optional<std::string>& branch, const std::vector<LocalPrSummary>& pull_requests) {
	const auto head = branch ? std::string(lapilli::text::js_trim(*branch)) : std::string();
	if (head.empty()) return std::nullopt;
	for (const auto& pr : list_open_local_prs_for_repository(repository, pull_requests)) {
		if (pr.head_ref == head) return pr;
	}
	return std::nullopt;
}

std::vector<LocalPrSummary> select_repository_open_candidates(const std::string& repository, const std::vector<LocalPrSummary>& summaries) {
	if (lapilli::text::js_trim(repository).empty()) return {};
	return list_open_local_prs_for_repository(repository, summaries);
}

std::vector<LocalPrSummary> list_repository_open_prs(const std::function<std::vector<LocalPrSummary>()>& list_open_summaries,
	const std::function<std::optional<LocalPrSummary>(const std::string&)>& get_detail, const std::string& repository) {
	const auto candidates = select_repository_open_candidates(repository, list_open_summaries());
	//TS 版は Promise.all (1 件でも失敗すれば全体が失敗)。順に読んで同じ結果にする
	std::vector<LocalPrSummary> out;
	for (const auto& candidate : candidates) {
		auto detail = get_detail(candidate.id);
		if (detail && detail->status == "open") out.push_back(std::move(*detail));
	}
	return out;
}

bool is_settled_local_pr_status(const std::string& status) { return status == "merged" || status == "closed"; }

SettledLocalPrCache::SettledLocalPrCache(std::function<std::int64_t()> now, std::int64_t ttl_ms, std::size_t max_entries)
	: now_(now ? std::move(now) : std::function<std::int64_t()>(system_now_ms)), ttl_ms_(ttl_ms), max_entries_(max_entries) {}

std::size_t SettledLocalPrCache::size() const {
	std::lock_guard lock(mutex_);
	return entries_.size();
}

std::optional<LocalPr> SettledLocalPrCache::get(const std::string& id, const std::function<std::optional<LocalPr>(const std::string&)>& load) {
	std::shared_future<std::optional<LocalPr>> running;
	std::shared_ptr<std::promise<std::optional<LocalPr>>> mine;
	{
		std::lock_guard lock(mutex_);
		if (const auto found = entries_.find(id); found != entries_.end()) {
			if (now_() - found->second.stored_at < ttl_ms_) return found->second.pr;
			entries_.erase(found);
			order_.remove(id);
		}
		if (const auto found = in_flight_.find(id); found != in_flight_.end()) {
			running = found->second;
		} else {
			mine = std::make_shared<std::promise<std::optional<LocalPr>>>();
			running = mine->get_future().share();
			in_flight_[id] = running;
		}
	}
	if (!mine) return running.get();
	try {
		auto pr = load(id);
		{
			std::lock_guard lock(mutex_);
			if (pr && pr->id == id && is_settled_local_pr_status(pr->status)) {
				order_.remove(id);
				order_.push_back(id);
				entries_[id] = Entry{*pr, now_()};
				while (entries_.size() > max_entries_ && !order_.empty()) {
					entries_.erase(order_.front());
					order_.pop_front();
				}
			}
			in_flight_.erase(id);
		}
		mine->set_value(pr);
		return pr;
	} catch (...) {
		{
			std::lock_guard lock(mutex_);
			in_flight_.erase(id);
		}
		mine->set_exception(std::current_exception());
		throw;
	}
}

std::optional<LocalPr> match_local_pr_by_branch(const std::vector<LocalPr>& rows, const std::string& repository, const std::string& branch) {
	const auto key = repository_key(repository);
	if (key.empty() || branch.empty()) return std::nullopt;
	for (const auto& pr : rows) {
		if (repository_key(pr.repository) == key && pr.head_ref == branch) return pr;
	}
	return std::nullopt;
}

std::vector<LocalPr> select_settled_candidates(const std::vector<LocalPr>& summaries, const std::string& repository, std::size_t limit) {
	const auto key = repository_key(repository);
	std::vector<LocalPr> out;
	if (key.empty()) return out;
	for (const auto& pr : summaries) {
		if (pr.status != "open" && repository_key(pr.repository) == key) out.push_back(pr);
	}
	//ISO 8601 は文字列の比較で時刻順になる。新しい順 (同じ時刻は元の順を保つ)
	std::stable_sort(out.begin(), out.end(), [](const LocalPr& a, const LocalPr& b) { return b.updated_at < a.updated_at; });
	if (out.size() > limit) out.resize(limit);
	return out;
}

std::optional<LocalPr> find_local_pr_by_branch(const BranchLookupSource& source, const std::string& repository, const std::string& branch) {
	if (auto open = match_local_pr_by_branch(source.list_open_local_prs(), repository, branch)) return open;
	for (const auto& candidate : select_settled_candidates(source.list_local_pr_summaries(), repository)) {
		const auto detail = source.get_local_pr_detail(candidate.id);
		if (!detail) continue;
		if (auto matched = match_local_pr_by_branch({*detail}, repository, branch)) return matched;
	}
	return std::nullopt;
}

std::optional<LocalPr> find_local_pr_by_session(const BranchLookupSource& source, const std::string& repository, const std::string& session_id) {
	const auto key = repository_key(repository);
	if (key.empty() || session_id.empty()) return std::nullopt;
	const auto mine = [&](const LocalPr& pr) { return repository_key(pr.repository) == key && pr.session_id == session_id; };
	for (const auto& pr : source.list_open_local_prs()) {
		if (mine(pr)) return pr;
	}
	for (const auto& candidate : select_settled_candidates(source.list_local_pr_summaries(), repository)) {
		const auto detail = source.get_local_pr_detail(candidate.id);
		if (detail && mine(*detail)) return detail;
	}
	return std::nullopt;
}

RevisorWriter::RevisorWriter(RevisorWriterOptions options) : options_(std::move(options)), settled_(options_.now) {
	if (!options_.now) options_.now = system_now_ms;
}

void RevisorWriter::merge_local_pr(const std::string& id) const {
	if (options_.work == nullptr) return mutate(id, "merge", "merge", std::nullopt);
	//どの head をマージするかまで頼む。押した後に中身が変わっていたら、Revisor が断る
	std::optional<LocalPr> target;
	try {
		target = get_local_pr_detail(id);
	} catch (const std::exception&) {
		throw RevisorMergeError("Revisor local PR could not be read before the merge", 408, std::nullopt, false, kRevisorNotReceived);
	}
	if (!target) throw RevisorMergeError("Revisor local PR was not found", 404, std::nullopt, false, "REVISOR_LOCAL_PR_NOT_FOUND");
	options_.work->merge(id, target->head_sha);
}

void RevisorWriter::close_local_pr(const std::string& id, const std::optional<std::string>& reason) const {
	std::optional<Json> body;
	if (reason && !reason->empty()) body = Json{{"reason", *reason}};
	mutate(id, "close", "close", body);
}

void RevisorWriter::promote_local_pr(const std::string& id, const std::string& session_id) const {
	mutate(id, "fast-lane", "fast-lane promotion", Json{{"session_id", session_id}});
}

void RevisorWriter::mutate(const std::string& id, const std::string& action, const std::string& label, const std::optional<Json>& body) const {
	//token は要求ごとに読む (設定画面で入れた workflow token が再起動なしで効く)
	const auto token = options_.token ? lapilli::text::js_trim(options_.token()) : std::string();
	if (token.empty()) throw RevisorMergeError("Revisor " + label + " token is required (workflow token unset)", 401);
	int port = 0;
	try {
		if (!options_.resolve_port) throw std::runtime_error("Revisor local PR " + label + " is unreachable");
		port = options_.resolve_port();
	} catch (const std::exception& error) {
		throw RevisorMergeError(error.what());
	}
	const auto deadline = action == "merge" ? options_.merge_timeout_ms : options_.timeout_ms;
	auto request = base_request("POST",
		"http://127.0.0.1:" + std::to_string(port) + "/v1/local-prs/" + lapilli::url::encode_uri_component(id) + "/" + action, deadline);
	lapilli::http::set_header(request.headers, "authorization", "Bearer " + token);
	if (body) {
		lapilli::http::set_header(request.headers, "content-type", "application/json");
		request.body = body->dump();
	}
	lapilli::http::ClientResponse response;
	try {
		response = send(options_.fetch, request);
	} catch (const lapilli::http::FetchError& error) {
		if (error.kind() == lapilli::http::FetchErrorKind::timeout) {
			throw RevisorMergeError("Revisor local PR " + label + " timed out after " + std::to_string(deadline) + "ms", std::nullopt,
				std::nullopt, true);
		}
		throw RevisorMergeError("Revisor local PR " + label + " request failed before a response was received");
	} catch (const std::exception&) {
		throw RevisorMergeError("Revisor local PR " + label + " request failed before a response was received");
	}
	if (!response.ok()) {
		std::optional<std::string> revisor_error;
		std::optional<std::string> code;
		if (const auto parsed = lapilli::json::try_parse(response.body); parsed && parsed->is_object()) {
			revisor_error = opt_string(*parsed, "error");
			code = opt_string(*parsed, "code");
		}
		throw RevisorMergeError("Revisor local PR " + label + " failed (" + std::to_string(response.status) + ")", response.status,
			revisor_error, false, code);
	}
}

std::optional<LocalPrTarget> RevisorWriter::get_local_pr(const std::string& id) const {
	if (!options_.resolve_port) throw std::runtime_error("Excubitor service \"revisor\" has no valid port");
	const int port = options_.resolve_port();
	const auto request = base_request("GET", "http://127.0.0.1:" + std::to_string(port) + "/v1/local-prs/" +
		lapilli::url::encode_uri_component(id), options_.timeout_ms);
	const auto response = send(options_.fetch, request);
	if (response.status == 404) return std::nullopt;
	if (!response.ok()) throw std::runtime_error("Revisor target PR lookup failed (" + std::to_string(response.status) + ")");
	const auto parsed = lapilli::json::try_parse(response.body);
	if (!parsed) throw std::runtime_error("Revisor returned an invalid target PR");
	const auto value = parsed->is_object() && parsed->contains("pullRequest") ? (*parsed)["pullRequest"] : Json(nullptr);
	if (!value.is_object()) throw std::runtime_error("Revisor returned an invalid target PR");
	const auto pr_id = opt_string(value, "id");
	const auto repository = opt_string(value, "repository");
	const auto status = opt_string(value, "status");
	if (!pr_id || *pr_id != id || !repository || repository->empty() || !status || status->empty()) {
		throw std::runtime_error("Revisor returned an invalid target PR");
	}
	return LocalPrTarget{id, *repository, *status};
}

BranchLookupSource RevisorWriter::lookup_source() const {
	if (!options_.resolve_port) throw std::runtime_error("Excubitor service \"revisor\" has no valid port");
	const int port = options_.resolve_port();
	const std::string base = "http://127.0.0.1:" + std::to_string(port) + "/v1/local-prs";
	BranchLookupSource source;
	const auto listing = [this, base](const std::string& query, std::int64_t timeout) {
		std::vector<LocalPr> out;
		for (const auto& row : fetch_listing(options_.fetch, base + query, timeout, "Revisor local PR listing")) {
			if (auto pr = to_local_pr(row)) out.push_back(std::move(*pr));
		}
		return out;
	};
	source.list_open_local_prs = [listing, this] { return listing("?state=open", options_.timeout_ms); };
	source.list_local_pr_summaries = [listing, this] { return listing("?view=summary&state=all", options_.summary_timeout_ms); };
	//単一取得は 1 件で大きい。決着済みは変わらないので覚えた写しを返す (CC-RV-SETTLED-CACHE-01)
	source.get_local_pr_detail = [this, base](const std::string& id) {
		return settled_.get(id, [this, base](const std::string& key) -> std::optional<LocalPr> {
			const auto body = request_revisor_json(options_.fetch,
				base_request("GET", base + "/" + lapilli::url::encode_uri_component(key), options_.timeout_ms), "Revisor local PR lookup",
				options_.timeout_ms, true);
			if (!body) return std::nullopt;
			std::optional<LocalPr> row;
			if (body->is_object() && body->contains("pullRequest")) row = to_local_pr((*body)["pullRequest"]);
			if (!row) throw RevisorRequestError("Revisor returned an invalid local PR", "invalid_response");
			return row;
		});
	};
	return source;
}

std::optional<LocalPr> RevisorWriter::get_local_pr_detail(const std::string& id) const { return lookup_source().get_local_pr_detail(id); }

std::vector<LocalPr> RevisorWriter::list_open_local_prs() const { return lookup_source().list_open_local_prs(); }

std::vector<LocalPr> RevisorWriter::list_local_pr_summaries() const { return lookup_source().list_local_pr_summaries(); }

std::vector<LocalPr> RevisorWriter::list_merged_local_pr_facts_since(std::int64_t since_ms) const {
	if (!options_.resolve_port) throw std::runtime_error("Excubitor service \"revisor\" has no valid port");
	const std::string url = "http://127.0.0.1:" + std::to_string(options_.resolve_port()) + "/v1/local-prs?view=summary&state=merged";
	std::vector<LocalPr> out;
	for (const auto& row : fetch_listing(options_.fetch, url, options_.summary_timeout_ms, "Revisor local PR listing")) {
		auto pr = to_local_pr(row);
		if (!pr || pr->status != "merged") continue;
		const auto at = shared::parse_iso_ms(pr->updated_at);
		if (at && *at >= since_ms) out.push_back(std::move(*pr));
	}
	return out;
}

std::optional<LocalPr> RevisorWriter::find_local_pr_by_branch(const std::string& repository, const std::string& branch) const {
	return pr::find_local_pr_by_branch(lookup_source(), repository, branch);
}

std::optional<LocalPr> RevisorWriter::find_local_pr_by_session(const std::string& repository, const std::string& session_id) const {
	return pr::find_local_pr_by_session(lookup_source(), repository, session_id);
}

std::optional<Json> RevisorWriter::submission_request(const std::string& path, const std::string& method, const std::optional<std::string>& body,
	bool allow_not_found) const {
	const auto& resolve = options_.resolve_submission_port ? options_.resolve_submission_port : options_.resolve_port;
	if (!resolve) throw RevisorRequestError("Revisor endpoint could not be resolved", "lookup_failed");
	const int port = resolve();
	const auto token = options_.token ? lapilli::text::js_trim(options_.token()) : std::string();
	auto request = base_request(method, "http://127.0.0.1:" + std::to_string(port) + path, options_.submission_timeout_ms);
	if (!token.empty()) lapilli::http::set_header(request.headers, "authorization", "Bearer " + token);
	if (body) {
		lapilli::http::set_header(request.headers, "content-type", "application/json");
		request.body = *body;
	}
	return request_revisor_json(options_.fetch, request, "Revisor " + path, options_.submission_timeout_ms, allow_not_found);
}

std::vector<RepositoryRegistration> RevisorWriter::list_repositories() const {
	const auto body = submission_request("/v1/repositories", "GET", std::nullopt, false);
	if (!body || !body->is_object() || !body->contains("repositories") || !(*body)["repositories"].is_array()) {
		throw RevisorRequestError("Revisor returned an invalid repository listing", "invalid_response");
	}
	std::vector<RepositoryRegistration> out;
	for (const auto& row : (*body)["repositories"]) {
		if (auto registration = as_repository(row)) out.push_back(std::move(*registration));
	}
	return out;
}

std::vector<LocalPrSummary> RevisorWriter::list_local_pull_requests(const std::optional<std::string>& repository) const {
	if (repository && !repository->empty()) {
		//提出の照合: open の要約から対象リポジトリの PR を選び、その分だけ詳細を読む
		return list_repository_open_prs(
			[this] { return to_summary_list(submission_request("/v1/local-prs?view=summary&state=open", "GET", std::nullopt, false)); },
			[this](const std::string& id) -> std::optional<LocalPrSummary> {
				const auto body = submission_request("/v1/local-prs/" + lapilli::url::encode_uri_component(id), "GET", std::nullopt, true);
				if (!body) return std::nullopt;
				auto pr = pull_request_of(body);
				if (!pr) throw RevisorRequestError("Revisor returned an invalid local PR", "invalid_response");
				return pr;
			},
			*repository);
	}
	return to_summary_list(submission_request("/v1/local-prs?state=open", "GET", std::nullopt, false));
}

LocalPrSummary RevisorWriter::submit_local_pull_request(const SubmitLocalPrInput& input) const {
	if (options_.work != nullptr) return options_.work->submit(input);
	Json body = Json::object();
	body["repository"] = input.repository;
	body["title"] = input.title;
	body["body"] = input.body;
	body["author"] = input.author;
	if (input.session_id && !input.session_id->empty()) body["session_id"] = *input.session_id;
	body["head_ref"] = input.head_ref;
	if (input.base_ref && !input.base_ref->empty()) body["base_ref"] = *input.base_ref;
	if (input.fast_lane) body["fast_lane"] = true;
	auto pr = pull_request_of(submission_request("/v1/local-prs", "POST", body.dump(), false));
	if (!pr) throw std::runtime_error("Revisor returned an invalid local PR");
	return *pr;
}

LocalPrSummary RevisorWriter::retry_local_pull_request(const std::string& id, const std::optional<std::string>& session_id) const {
	if (options_.work != nullptr) {
		options_.work->review(id, session_id);
		auto taken = pull_request_of(submission_request("/v1/local-prs/" + lapilli::url::encode_uri_component(id), "GET", std::nullopt, false));
		if (!taken) throw std::runtime_error("Revisor returned an invalid retried local PR");
		return *taken;
	}
	std::optional<std::string> body;
	if (session_id && !session_id->empty()) body = Json{{"session_id", *session_id}}.dump();
	auto pr = pull_request_of(submission_request("/v1/local-prs/" + lapilli::url::encode_uri_component(id) + "/retry", "POST", body, false));
	if (!pr) throw std::runtime_error("Revisor returned an invalid retried local PR");
	return *pr;
}

LocalPrSummary RevisorWriter::promote_local_pull_request(const std::string& id, const std::string& session_id) const {
	auto pr = pull_request_of(submission_request("/v1/local-prs/" + lapilli::url::encode_uri_component(id) + "/fast-lane", "POST",
		Json{{"session_id", session_id}}.dump(), false));
	if (!pr) throw std::runtime_error("Revisor returned an invalid promoted local PR");
	return *pr;
}

LocalPrGateway RevisorWriter::gateway() const {
	LocalPrGateway out;
	out.list_repositories = [this] { return list_repositories(); };
	out.list_local_pull_requests = [this](const std::optional<std::string>& repository) { return list_local_pull_requests(repository); };
	out.submit = [this](const SubmitLocalPrInput& input) { return submit_local_pull_request(input); };
	out.retry = [this](const std::string& id, const std::optional<std::string>& session_id) { return retry_local_pull_request(id, session_id); };
	out.promote = [this](const std::string& id, const std::string& session_id) { return promote_local_pull_request(id, session_id); };
	return out;
}

std::string revisor_unresolved_message_from(const std::string& message) {
	//excubitor::EndpointUnresolved の文 ("revisor endpoint ... as revisor) ... sent to revisor") を TS 版の言い方に直す
	std::string out = message;
	const auto replace = [&out](const std::string& from, const std::string& to) {
		for (auto at = out.find(from); at != std::string::npos; at = out.find(from, at + to.size())) out.replace(at, from.size(), to);
	};
	if (out.rfind("revisor endpoint", 0) == 0) out.replace(0, 7, "Revisor");
	replace("did not answer as revisor)", "did not answer as Revisor)");
	replace("was not sent to revisor", "was not sent to Revisor");
	return out;
}

} // namespace concordia::pr
