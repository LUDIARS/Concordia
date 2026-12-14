#include "gen5/excubitor_services.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <stdexcept>

namespace concordia::gen5 {

namespace {

constexpr std::size_t kMaxBody = 4 * 1024 * 1024;

std::optional<std::string> fetch_body(const std::string& url, std::int64_t timeout_ms) {
	lapilli::http::ClientRequest request;
	request.method = "GET";
	request.url = url;
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = std::chrono::milliseconds(timeout_ms);
	request.timeout = std::chrono::milliseconds(timeout_ms);
	request.max_body = kMaxBody;
	request.user_agent = "concordia";
	request.headers.emplace_back("accept", "application/json");
	//Excubitor の audit_log に誰が読んだかを残す (TS 版と同じ)
	request.headers.emplace_back("x-concordia-actor", "concordia");
	const auto response = lapilli::http::try_fetch(request, nullptr);
	if (!response || response->status != 200) return std::nullopt;
	return response->body;
}

std::string strip_trailing_slashes(std::string value) {
	while (!value.empty() && value.back() == '/') value.pop_back();
	return value;
}

} // namespace

std::vector<ExcubitorService> parse_excubitor_services(const std::string& body) {
	const auto parsed = lapilli::json::try_parse(body);
	if (!parsed || !parsed->is_object()) throw std::runtime_error("excubitor services: not an object");
	const auto list = parsed->find("services");
	//TS: body.services ?? [] 。無い・null は空
	if (list == parsed->end() || list->is_null()) return {};
	if (!list->is_array()) throw std::runtime_error("excubitor services: services is not an array");
	std::vector<ExcubitorService> out;
	for (const auto& item : *list) {
		if (!item.is_object()) throw std::runtime_error("excubitor services: item is not an object");
		ExcubitorService service;
		const auto code = item.find("code");
		if (code == item.end() || !code->is_string()) throw std::runtime_error("excubitor services: code is missing");
		service.code = code->get<std::string>();
		const auto name = item.find("name");
		if (name != item.end() && name->is_string()) service.name = name->get<std::string>();
		//TS: String(service.state)。文字列以外は JSON の書き方のまま (写す先は unknown になる)
		const auto state = item.find("state");
		if (state != item.end()) service.state = state->is_string() ? state->get<std::string>() : state->dump();
		out.push_back(std::move(service));
	}
	return out;
}

ExcubitorServices::ExcubitorServices(std::string base_url, std::int64_t timeout_ms, HttpGet http)
	: base_url_(strip_trailing_slashes(std::move(base_url))), timeout_ms_(timeout_ms), http_(std::move(http)) {
	if (!http_.get) http_.get = fetch_body;
}

std::vector<ExcubitorService> ExcubitorServices::services() const {
	const auto body = http_.get(base_url_ + "/api/v1/services", timeout_ms_);
	if (!body) throw std::runtime_error("excubitor services: unreachable");
	return parse_excubitor_services(*body);
}

std::string excubitor_base_url(const std::function<std::optional<std::string>(const char*)>& env) {
	for (const char* name : {"CONCORDIA_EXCUBITOR_URL", "EXCUBITOR_URL"}) {
		const auto value = env(name);
		if (!value) continue;
		const std::string trimmed = lapilli::text::js_trim(*value);
		if (!trimmed.empty()) return strip_trailing_slashes(trimmed);
	}
	return "http://127.0.0.1:17332";
}

} // namespace concordia::gen5
