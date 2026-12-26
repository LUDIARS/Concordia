// Domain: gen5-flow
// Gen5 の送り手の Conflux の口 (TS 版 conflux-client.ts の写し)。説明は conflux_client.hpp。
#include "gen5/conflux_client.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <set>
#include <stdexcept>

namespace concordia::gen5 {

namespace {

using lapilli::Json;

constexpr std::int64_t kTimeoutMs = 10'000;
constexpr std::size_t kMaxBody = 1'000'000;

const std::set<std::string>& loopback_hosts() {
	static const std::set<std::string> hosts{"127.0.0.1", "localhost", "[::1]"};
	return hosts;
}

std::optional<std::string> trimmed_env(const RawEnv& env, const char* name) {
	const auto value = env(name);
	if (!value) return std::nullopt;
	return lapilli::text::js_trim(*value);
}

std::string href_without_trailing_slashes(const lapilli::url::Url& url) {
	auto href = url.href();
	while (!href.empty() && href.back() == '/') href.pop_back();
	return href;
}

//TS 版 str: 空でない文字列だけ
std::optional<std::string> str(const Json& value) {
	if (!value.is_string() || value.get<std::string>().empty()) return std::nullopt;
	return value.get<std::string>();
}

std::optional<std::string> str_field(const Json& record, const char* key) {
	if (!record.is_object()) return std::nullopt;
	const auto found = record.find(key);
	return found == record.end() ? std::nullopt : str(*found);
}

//JS の真偽 (値があるか)
bool truthy(const Json& record, const char* key) {
	const auto found = record.find(key);
	if (found == record.end()) return false;
	const auto& value = *found;
	if (value.is_null()) return false;
	if (value.is_boolean()) return value.get<bool>();
	if (value.is_string()) return !value.get<std::string>().empty();
	if (value.is_number()) return value.get<double>() != 0.0;
	return true;
}

std::string error_of(int status, const Json& body) { return str_field(body, "error").value_or("HTTP " + std::to_string(status)); }

std::string component(const std::string& value) { return lapilli::url::encode_uri_component(value); }

} // namespace

std::optional<ConfluxHook> read_conflux_hook(const RawEnv& env) {
	const auto base = trimmed_env(env, "CONFLUX_URL");
	const auto token = trimmed_env(env, "CONFLUX_HOOK_TOKEN");
	if (!base || base->empty()) return std::nullopt;
	const auto url = lapilli::url::parse(*base);
	if (!url || (url->protocol != "https:" && url->protocol != "http:") || !url->username.empty() || !url->password.empty()
		|| !url->search.empty() || !url->hash.empty() || (url->protocol == "http:" && !loopback_hosts().contains(url->hostname))) {
		throw std::invalid_argument("Invalid CONFLUX_URL");
	}
	if (!token || token->empty()) return std::nullopt;
	return ConfluxHook{href_without_trailing_slashes(*url), *token};
}

std::string parse_gen5_mode(const std::optional<std::string>& value) {
	const auto raw = value ? lapilli::text::ascii_lower(lapilli::text::js_trim(*value)) : std::string();
	if (raw.empty()) return "org";
	if (raw == "solo" || raw == "org") return raw;
	throw std::invalid_argument("Invalid CONCORDIA_GEN5_MODE: solo か org を指定してください");
}

ConfluxTarget gen5_conflux_target(const RawEnv& env, const std::optional<ConfluxHook>& hook, const std::string& mode) {
	if (hook) return ConfluxTarget{hook->base, hook->token};
	if (mode == "org") throw std::invalid_argument("CONCORDIA_GEN5_MODE=org requires CONFLUX_URL and CONFLUX_HOOK_TOKEN");
	auto raw = trimmed_env(env, "CONFLUX_URL").value_or("");
	if (raw.empty()) raw = kPersonalConfluxBase;
	const auto url = lapilli::url::parse(raw);
	if (!url) throw std::invalid_argument("Invalid CONFLUX_URL");
	if (url->protocol != "http:" || !loopback_hosts().contains(url->hostname) || !url->username.empty() || !url->password.empty()
		|| !url->search.empty() || !url->hash.empty()) {
		throw std::invalid_argument("CONFLUX_URL without CONFLUX_HOOK_TOKEN must be a loopback http address (personal use)");
	}
	return ConfluxTarget{href_without_trailing_slashes(*url), std::nullopt};
}

std::vector<TideView> parse_conflux_tides(const Json& body) {
	const Json* list = nullptr;
	if (body.is_array()) list = &body;
	else if (body.is_object()) {
		if (const auto tides = body.find("tides"); tides != body.end() && tides->is_array()) list = &*tides;
		else if (const auto items = body.find("items"); items != body.end() && items->is_array()) list = &*items;
	}
	if (!list) throw std::runtime_error("Invalid Conflux tide list");
	std::vector<TideView> out;
	for (const auto& item : *list) {
		const auto slug = str_field(item, "slug");
		if (!slug) continue;
		auto state = str_field(item, "state");
		if (!state) state = str_field(item, "status");
		if (!state && (truthy(item, "closedAt") || truthy(item, "closed_at"))) state = "closed";
		out.push_back(TideView{*slug, str_field(item, "title"), state});
	}
	return out;
}

ProposeResult propose_result(int status, const Json& body) {
	if (status == 201) return {"created", std::nullopt};
	if (status == 200) return {"resent", std::nullopt};
	const auto error = error_of(status, body);
	if (status == 409 && error == "variant_capacity_reached") return {"capacity_reached", error};
	if (status == 409 && error == "tide_closed") return {"tide_closed", error};
	if (status >= 500) throw std::runtime_error("Conflux returned HTTP " + std::to_string(status));
	return {"rejected", error};
}

HttpConflux::HttpConflux(ConfluxTarget target, ConfluxFetch fetch) : target_(std::move(target)), fetch_(std::move(fetch)) {
	if (!fetch_) fetch_ = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
}

HttpConflux::Answer HttpConflux::send(const std::string& method, const std::string& path, const std::optional<Json>& payload) const {
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = target_.base + path;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = std::chrono::milliseconds(kTimeoutMs);
	request.connect_timeout = std::chrono::milliseconds(kTimeoutMs);
	request.user_agent = "concordia";
	request.headers.emplace_back("accept", "application/json");
	if (target_.token) request.headers.emplace_back("authorization", "Bearer " + *target_.token);
	if (payload) {
		request.headers.emplace_back("content-type", "application/json; charset=utf-8");
		request.body = lapilli::json::stringify(*payload);
	}
	const auto response = fetch_(request);
	Answer answer;
	answer.status = response.status;
	if (response.body.size() > kMaxBody || response.body.empty()) return answer;
	answer.body = lapilli::json::try_parse(response.body).value_or(Json(nullptr));
	return answer;
}

std::vector<TideView> HttpConflux::tides(const std::string& conflux_project) const {
	const auto answer = send("GET", "/api/projects/" + component(conflux_project) + "/tides", std::nullopt);
	if (answer.status != 200) throw std::runtime_error("Conflux returned HTTP " + std::to_string(answer.status));
	return parse_conflux_tides(answer.body);
}

ConfluxWriteResult HttpConflux::open_tide(const std::string& conflux_project, const OpenTideInput& input) const {
	Json payload = Json::object();
	payload["slug"] = input.slug;
	payload["title"] = input.title;
	payload["concept"] = input.concept_text;
	const auto answer = send("POST", "/api/projects/" + component(conflux_project) + "/tides", payload);
	if (answer.status == 200 || answer.status == 201) return {true, std::nullopt};
	const auto error = error_of(answer.status, answer.body);
	if (answer.status == 409 && error == "duplicate_tide") return {true, std::nullopt};
	return {false, error};
}

ProposeResult HttpConflux::propose(const ProposeInput& input) const {
	Json payload = Json::object();
	payload["proposalId"] = input.proposal_id;
	payload["projectCode"] = input.project_code;
	payload["title"] = input.title;
	payload["summary"] = input.summary;
	payload["evidence"] = input.evidence;
	payload["targetTide"] = input.target_tide;
	payload["origin"] = "ai";
	const auto answer = send("POST", "/api/hooks/proposals", payload);
	return propose_result(answer.status, answer.body);
}

ConfluxWriteResult HttpConflux::close_tide(const std::string& conflux_project, const std::string& slug, const std::string& reason) const {
	Json payload = Json::object();
	payload["reason"] = reason;
	payload["origin"] = "ai";
	payload["closedBy"] = "concordia";
	const auto answer = send("POST", "/api/projects/" + component(conflux_project) + "/tides/" + component(slug) + "/close", payload);
	if (answer.status >= 200 && answer.status < 300) return {true, std::nullopt};
	return {false, error_of(answer.status, answer.body)};
}

} // namespace concordia::gen5
