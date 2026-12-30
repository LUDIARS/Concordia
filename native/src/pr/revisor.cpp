// Domain: revisor-local-pr
// Revisor の local PR の読み取り (TS 版 revisor-client.ts の読み取り・revisor-http.ts・revisor-listing-overlay.ts・
// revisor-endpoint.ts の一部の写し)。説明は revisor.hpp。
#include "pr/revisor.hpp"

#include "excubitor/service_port.hpp"

#include <lapilli/js_math.hpp>

#include <set>

namespace concordia::pr {

using lapilli::json::Json;

namespace {

constexpr const char* kListingLabel = "Revisor local PR listing";

std::string text_or(const Json& pr, const char* key, const std::string& fallback = "") {
	const auto found = pr.find(key);
	return found != pr.end() && found->is_string() ? found->get<std::string>() : fallback;
}

std::optional<std::string> optional_text(const Json& pr, const char* key) {
	const auto found = pr.find(key);
	if (found == pr.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

std::vector<std::string> string_list(const Json& pr, const char* key) {
	std::vector<std::string> out;
	const auto found = pr.find(key);
	if (found == pr.end() || !found->is_array()) return out;
	for (const auto& item : *found) {
		if (item.is_string()) out.push_back(item.get<std::string>());
	}
	return out;
}

Json opt_json(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

Json number_json(double number) {
	if (lapilli::js_math::js_is_safe_integer(number)) return Json(static_cast<std::int64_t>(number));
	return Json(number);
}

std::vector<LocalPr> to_local_prs(const std::vector<Json>& rows) {
	std::vector<LocalPr> out;
	for (const auto& row : rows) {
		if (auto pr = to_local_pr(row)) out.push_back(std::move(*pr));
	}
	return out;
}

} // namespace

std::optional<LocalPr> to_local_pr(const Json& item) {
	if (!item.is_object()) return std::nullopt;
	const auto id = item.find("id");
	const auto number = item.find("number");
	const auto repository = item.find("repository");
	if (id == item.end() || !id->is_string() || number == item.end() || !number->is_number() || repository == item.end() ||
		!repository->is_string()) {
		return std::nullopt;
	}
	LocalPr pr;
	pr.id = id->get<std::string>();
	pr.number = number->get<double>();
	pr.repository = repository->get<std::string>();
	pr.title = text_or(item, "title");
	pr.author = text_or(item, "author");
	pr.status = text_or(item, "status", "unknown");
	pr.check_status = text_or(item, "checkStatus", "unknown");
	const auto draft = item.find("draft");
	pr.draft = draft != item.end() && draft->is_boolean() && draft->get<bool>();
	pr.head_ref = text_or(item, "headRef");
	pr.base_ref = text_or(item, "baseRef");
	pr.head_sha = text_or(item, "headSha");
	pr.merge_commit_sha = optional_text(item, "mergeCommitSha");
	pr.reviewed_head_sha = optional_text(item, "reviewedHeadSha");
	pr.reviewer = optional_text(item, "reviewer");
	pr.labels = string_list(item, "labels");
	pr.reasons = string_list(item, "reasons");
	pr.advisories = string_list(item, "advisories");
	pr.human_question = optional_text(item, "humanQuestion");
	pr.created_at = text_or(item, "createdAt");
	pr.updated_at = text_or(item, "updatedAt");
	pr.session_id = optional_text(item, "sessionId");
	pr.review_lane = text_or(item, "reviewLane") == "fast" ? "fast" : "standard";
	return pr;
}

Json local_pr_json(const LocalPr& pr) {
	Json out = Json::object();
	out["id"] = pr.id;
	out["number"] = number_json(pr.number);
	out["repository"] = pr.repository;
	out["title"] = pr.title;
	out["author"] = pr.author;
	out["status"] = pr.status;
	out["checkStatus"] = pr.check_status;
	out["draft"] = pr.draft;
	out["headRef"] = pr.head_ref;
	out["baseRef"] = pr.base_ref;
	out["headSha"] = pr.head_sha;
	if (pr.merge_commit_sha) out["mergeCommitSha"] = *pr.merge_commit_sha;
	out["reviewedHeadSha"] = opt_json(pr.reviewed_head_sha);
	out["reviewer"] = opt_json(pr.reviewer);
	out["labels"] = pr.labels;
	out["reasons"] = pr.reasons;
	out["advisories"] = pr.advisories;
	out["humanQuestion"] = opt_json(pr.human_question);
	out["createdAt"] = pr.created_at;
	out["updatedAt"] = pr.updated_at;
	out["sessionId"] = opt_json(pr.session_id);
	out["reviewLane"] = pr.review_lane;
	return out;
}

Json local_prs_json(const std::vector<LocalPr>& prs) {
	Json out = Json::array();
	for (const auto& pr : prs) out.push_back(local_pr_json(pr));
	return out;
}

std::vector<LocalPr> overlay_open_details(const std::optional<std::vector<LocalPr>>& summaries, const std::vector<LocalPr>& open) {
	if (!summaries) return open;
	//同じ id が open に 2 回あれば、Map と同じく後の行が勝つ
	std::map<std::string, const LocalPr*> detailed;
	for (const auto& pr : open) detailed[pr.id] = &pr;
	std::vector<LocalPr> out;
	std::set<std::string> listed;
	for (const auto& pr : *summaries) {
		const auto found = detailed.find(pr.id);
		out.push_back(found != detailed.end() ? *found->second : pr);
		listed.insert(pr.id);
	}
	for (const auto& pr : open) {
		if (!listed.count(pr.id)) out.push_back(pr);
	}
	return out;
}

std::optional<std::string> revisor_failure_reason(const std::exception& error) {
	if (const auto* request = dynamic_cast<const RevisorRequestError*>(&error)) return request->reason();
	return std::nullopt;
}

std::vector<Json> fetch_listing(const RevisorFetch& fetch, const std::string& url, std::int64_t timeout_ms, const std::string& label) {
	lapilli::http::ClientRequest request;
	request.method = "GET";
	request.url = url;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = std::chrono::milliseconds(timeout_ms);
	request.connect_timeout = std::chrono::milliseconds(timeout_ms);
	request.user_agent = "concordia";
	request.max_body = 64u << 20;
	lapilli::http::set_header(request.headers, "x-concordia-actor", "concordia");
	lapilli::http::ClientResponse response;
	try {
		response = fetch ? fetch(request) : lapilli::http::fetch(request);
	} catch (const lapilli::http::FetchError& error) {
		if (error.kind() == lapilli::http::FetchErrorKind::timeout) {
			throw RevisorRequestError(label + " timed out after " + std::to_string(timeout_ms) + "ms", "timeout");
		}
		throw RevisorRequestError(label + " request failed: fetch failed", "unreachable");
	} catch (const std::exception&) {
		throw RevisorRequestError(label + " request failed: fetch failed", "unreachable");
	}
	auto parsed = lapilli::json::try_parse(response.body);
	const Json body = parsed ? std::move(*parsed) : Json(nullptr);
	if (!response.ok()) {
		std::string detail;
		if (body.is_object()) {
			const auto error = body.find("error");
			if (error != body.end() && error->is_string()) detail = ": " + error->get<std::string>();
		}
		throw RevisorRequestError(label + " failed (" + std::to_string(response.status) + ")" + detail, "http_error", response.status);
	}
	if (body.is_object()) {
		const auto rows = body.find("pullRequests");
		if (rows != body.end() && rows->is_array()) return std::vector<Json>(rows->begin(), rows->end());
	}
	throw RevisorRequestError("Revisor returned an invalid local PR listing", "invalid_response");
}

RevisorReader::RevisorReader(RevisorReaderOptions options) : options_(std::move(options)) {}

int RevisorReader::resolve_port() const {
	const auto port = excubitor::resolve_service_port(options_.find ? options_.find() : std::nullopt);
	if (!port) throw std::runtime_error("Excubitor service \"revisor\" has no valid port");
	return *port;
}

std::string RevisorReader::base_url() const { return "http://127.0.0.1:" + std::to_string(resolve_port()); }

std::vector<LocalPr> RevisorReader::list_local_prs() const {
	const std::string base = base_url() + "/v1/local-prs";
	//要約は同時に読み始める。失敗は「要約なし」(open だけを返す)。open が失敗しても要約の読み取りの終わりは待つ
	auto summary = std::async(std::launch::async, [fetch = options_.fetch, url = base + "?view=summary&state=all",
													  timeout = options_.summary_timeout_ms]() -> std::optional<std::vector<Json>> {
		try {
			return fetch_listing(fetch, url, timeout, kListingLabel);
		} catch (const std::exception&) {
			return std::nullopt;
		}
	});
	const auto open = to_local_prs(fetch_listing(options_.fetch, base + "?state=open", options_.timeout_ms, kListingLabel));
	const auto summaries = summary.get();
	return overlay_open_details(summaries ? std::optional<std::vector<LocalPr>>(to_local_prs(*summaries)) : std::nullopt, open);
}

std::vector<LocalPr> RevisorReader::list_open_local_prs() const {
	return to_local_prs(fetch_listing(options_.fetch, base_url() + "/v1/local-prs?state=open", options_.summary_timeout_ms, kListingLabel));
}

RevisorLocalPrReader RevisorReader::reader() const {
	RevisorLocalPrReader out;
	out.list_local_prs = [this] { return list_local_prs(); };
	out.base_url = [this] { return base_url(); };
	return out;
}

bool is_revisor_health(const Json& body) {
	if (!body.is_object()) return false;
	const auto ok = body.find("ok");
	const auto service = body.find("service");
	return service != body.end() && service->is_string() && service->get<std::string>() == "revisor" && ok != body.end() &&
		ok->is_boolean() && ok->get<bool>();
}

std::string revisor_endpoint_unresolved_message(const std::string& lookup_state, std::size_t candidates) {
	return "Revisor endpoint could not be resolved (" + lookup_state + "; " + std::to_string(candidates) +
		" fallback candidate(s) did not answer as Revisor). The request was not sent to Revisor";
}

} // namespace concordia::pr
