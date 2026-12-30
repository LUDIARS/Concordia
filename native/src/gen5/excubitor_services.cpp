// Domain: gen5-flow
#include "gen5/excubitor_services.hpp"

#include "excubitor/client.hpp"

#include <lapilli/http/client.hpp>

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
	//読み方は Excubitor の読み取り (excubitor/client) と同じ。ここで使うのは code・name・state だけ
	std::vector<ExcubitorService> out;
	for (auto& service : excubitor::parse_services(body)) {
		out.push_back(ExcubitorService{std::move(service.code), std::move(service.name), std::move(service.state)});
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
	return excubitor::excubitor_base_url(env);
}

} // namespace concordia::gen5
