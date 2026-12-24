// Domain: observability
#include "excubitor/client.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::excubitor {

using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;

namespace {

constexpr std::size_t kMaxBody = 4 * 1024 * 1024;

std::string strip_trailing_slashes(std::string value) {
	while (!value.empty() && value.back() == '/') value.pop_back();
	return value;
}

//TS 版 service-port.ts の valid: 整数で 1〜65535 (4240.0 のような整数の小数も JS では整数)
std::optional<int> valid_port(const Json& value) {
	if (value.is_number_integer()) {
		if (value.is_number_unsigned()) {
			const auto n = value.get<std::uint64_t>();
			return n >= 1 && n <= 65535 ? std::optional<int>(static_cast<int>(n)) : std::nullopt;
		}
		const auto n = value.get<std::int64_t>();
		return n >= 1 && n <= 65535 ? std::optional<int>(static_cast<int>(n)) : std::nullopt;
	}
	if (value.is_number_float()) {
		const double n = value.get<double>();
		if (!std::isfinite(n) || std::floor(n) != n || n < 1 || n > 65535) return std::nullopt;
		return static_cast<int>(n);
	}
	return std::nullopt;
}

bool is_one(const Json& value) {
	return value.is_number() && value.get<double>() == 1.0;
}

} // namespace

Service parse_service(const Json& item) {
	if (!item.is_object()) throw ExcubitorError("excubitor services: item is not an object");
	Service service;
	const auto code = item.find("code");
	if (code == item.end() || !code->is_string()) throw ExcubitorError("excubitor services: code is missing");
	service.code = code->get<std::string>();
	if (const auto name = item.find("name"); name != item.end() && name->is_string()) service.name = name->get<std::string>();
	if (const auto state = item.find("state"); state != item.end()) {
		service.state = state->is_string() ? state->get<std::string>() : state->dump();
	}
	if (const auto port = item.find("port"); port != item.end()) service.port = valid_port(*port);
	if (const auto catalog = item.find("catalog_snapshot"); catalog != item.end() && catalog->is_object()) {
		service.has_catalog = true;
		if (const auto port = catalog->find("port"); port != catalog->end()) {
			service.catalog_port_declared = true;
			service.catalog_port = valid_port(*port);
		}
		if (const auto cwd = catalog->find("cwd"); cwd != catalog->end() && cwd->is_string()) service.catalog_cwd = cwd->get<std::string>();
	}
	return service;
}

std::vector<Service> parse_services(const std::string& body) {
	const auto parsed = lapilli::json::try_parse(body);
	if (!parsed) throw ExcubitorError("excubitor services: not an object");
	return parse_services(*parsed);
}

std::vector<Service> parse_services(const Json& body) {
	if (!body.is_object()) throw ExcubitorError("excubitor services: not an object");
	const auto list = body.find("services");
	if (list == body.end() || list->is_null()) return {};
	if (!list->is_array()) throw ExcubitorError("excubitor services: services is not an array");
	std::vector<Service> out;
	out.reserve(list->size());
	for (const auto& item : *list) out.push_back(parse_service(item));
	return out;
}

ExcubitorClient::ExcubitorClient(std::string base_url, std::int64_t timeout_ms, Fetch fetch)
	: base_url_(strip_trailing_slashes(std::move(base_url))), timeout_ms_(timeout_ms), fetch_(std::move(fetch)) {
	if (!fetch_) fetch_ = [](const ClientRequest& request) { return lapilli::http::fetch(request); };
}

Json ExcubitorClient::get_json(const std::string& path, std::int64_t timeout_ms, bool* not_found) const {
	ClientRequest request;
	request.method = "GET";
	request.url = base_url_ + path;
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = std::chrono::milliseconds(timeout_ms);
	request.timeout = std::chrono::milliseconds(timeout_ms);
	request.max_body = kMaxBody;
	request.user_agent = "concordia";
	request.headers.emplace_back("content-type", "application/json");
	request.headers.emplace_back("x-concordia-actor", "concordia");
	request.headers.emplace_back("x-excubitor-actor", "concordia");
	ClientResponse response;
	try {
		response = fetch_(request);
	} catch (const lapilli::http::FetchError&) {
		//例外の文言 (接続先・理由) は載せない。呼ぶ側は「Excubitor が読めない」とだけ扱う
		throw ExcubitorError("excubitor GET " + path + " failed: unreachable");
	}
	if (response.status == 404 && not_found != nullptr) {
		*not_found = true;
		return Json();
	}
	if (response.status < 200 || response.status > 299) {
		throw ExcubitorError("excubitor GET " + path + " failed: " + std::to_string(response.status));
	}
	auto parsed = lapilli::json::try_parse(response.body);
	if (!parsed) throw ExcubitorError("excubitor GET " + path + " failed: invalid json");
	return std::move(*parsed);
}

std::vector<Service> ExcubitorClient::list_services() const {
	return parse_services(get_json("/api/v1/services", timeout_ms_, nullptr));
}

std::optional<Service> ExcubitorClient::find_service(const std::string& code, std::optional<std::int64_t> timeout_ms) const {
	bool not_found = false;
	const Json body = get_json("/api/v1/services/" + lapilli::url::encode_uri_component(code), timeout_ms.value_or(timeout_ms_), &not_found);
	if (not_found) return std::nullopt;
	return parse_service(body);
}

std::optional<LivenessSample> ExcubitorClient::last_liveness(const std::string& code, int window_min) const {
	const Json body = get_json("/api/v1/services/" + lapilli::url::encode_uri_component(code) + "/liveness?window_min=" +
		std::to_string(window_min), timeout_ms_, nullptr);
	if (!body.is_object()) throw ExcubitorError("excubitor liveness: not an object");
	const auto series = body.find("series");
	if (series == body.end() || series->is_null()) return std::nullopt;
	if (!series->is_array()) throw ExcubitorError("excubitor liveness: series is not an array");
	if (series->empty()) return std::nullopt;
	const Json& last = series->back();
	if (!last.is_object()) throw ExcubitorError("excubitor liveness: entry is not an object");
	const auto ok = last.find("ok");
	LivenessSample sample;
	sample.ok = ok != last.end() && is_one(*ok);
	if (const auto at = last.find("t"); at != last.end() && at->is_number_integer()) sample.at_ms = at->get<std::int64_t>();
	return sample;
}

std::optional<bool> ExcubitorClient::is_alive(const std::string& code, int window_min) const {
	const auto last = last_liveness(code, window_min);
	return last ? std::optional<bool>(last->ok) : std::nullopt;
}

std::optional<std::string> ExcubitorClient::topology_value(const std::string& key, std::int64_t timeout_ms) const {
	const Json body = get_json("/api/v1/topology", timeout_ms, nullptr);
	const auto env = body.is_object() ? body.find("env") : body.end();
	if (!body.is_object() || env == body.end() || !env->is_object()) throw ExcubitorError("excubitor topology: env is missing");
	const auto value = env->find(key);
	if (value == env->end() || !value->is_string()) return std::nullopt;
	return value->get<std::string>();
}

const char* service_action_name(ServiceAction action) {
	switch (action) {
	case ServiceAction::start: return "start";
	case ServiceAction::stop: return "stop";
	case ServiceAction::restart: return "restart";
	}
	return "start";
}

namespace {

std::string string_or_empty(const Json& object, const char* key) {
	const auto it = object.find(key);
	return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::optional<std::string> nonempty_string(const Json& object, const char* key) {
	auto value = string_or_empty(object, key);
	if (value.empty()) return std::nullopt;
	return value;
}

} // namespace

std::vector<Project> parse_projects(const Json& body) {
	std::vector<Project> out;
	if (!body.is_object()) return out;
	const auto list = body.find("projects");
	if (list == body.end() || !list->is_array()) return out;
	for (const auto& raw : *list) {
		if (!raw.is_object()) continue;
		Project project;
		project.project_code = string_or_empty(raw, "project_code");
		if (project.project_code.empty()) continue;
		project.project_name = string_or_empty(raw, "project_name");
		if (project.project_name.empty()) project.project_name = project.project_code;
		if (const auto components = raw.find("components"); components != raw.end() && components->is_array()) {
			for (const auto& item : *components) {
				if (!item.is_object()) continue;
				ProjectComponent component;
				component.code = string_or_empty(item, "code");
				if (component.code.empty()) continue;
				component.name = string_or_empty(item, "name");
				if (component.name.empty()) component.name = component.code;
				component.project_code = string_or_empty(item, "project_code");
				if (component.project_code.empty()) component.project_code = component.code;
				component.component = nonempty_string(item, "component");
				component.runtime = nonempty_string(item, "runtime");
				component.state = nonempty_string(item, "state");
				const auto flag = [&item](const char* key) {
					const auto it = item.find(key);
					return it != item.end() && it->is_boolean() && it->get<bool>();
				};
				component.disabled = flag("disabled");
				component.monitor_only = flag("monitor_only");
				project.components.push_back(std::move(component));
			}
		}
		out.push_back(std::move(project));
	}
	return out;
}

ClientResponse ExcubitorClient::send(const std::string& method, const std::string& path, const std::optional<Json>& body, const std::string& actor,
	std::int64_t timeout_ms) const {
	ClientRequest request;
	request.method = method;
	request.url = base_url_ + path;
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = std::chrono::milliseconds(std::min(timeout_ms, kDefaultTimeoutMs));
	request.timeout = std::chrono::milliseconds(timeout_ms);
	request.max_body = kMaxBody;
	request.user_agent = "concordia";
	request.headers.emplace_back("content-type", "application/json");
	request.headers.emplace_back("x-concordia-actor", actor);
	request.headers.emplace_back("x-excubitor-actor", actor);
	if (body) request.body = lapilli::json::stringify(*body);
	return fetch_(request);
}

ControlResult ExcubitorClient::control(const std::string& code, ServiceAction action, const std::string& actor, std::int64_t timeout_ms) const {
	const std::string path = "/api/v1/services/" + lapilli::url::encode_uri_component(code) + "/control";
	ClientResponse response;
	try {
		response = send("POST", path, Json{{"action", service_action_name(action)}}, actor, timeout_ms);
	} catch (const lapilli::http::FetchError&) {
		throw ExcubitorError("excubitor POST " + path + " failed: unreachable");
	}
	if (response.status == 404) throw ExcubitorError("excubitor: not found (" + path + ")");
	const auto parsed = lapilli::json::try_parse(response.body);
	const bool http_ok = response.status >= 200 && response.status <= 299;
	//Excubitor は、頼まれた事ができなかったときも 502 (監督役につながらなければ 503) に結果を載せて返す
	const bool reported = (response.status == 502 || response.status == 503) && parsed && parsed->is_object() &&
		parsed->contains("ok") && parsed->at("ok") == false;
	if (!http_ok && !reported) {
		//TS 版と同じく本文の先頭 300 文字を付ける (確認のエラー文言に出る)
		throw ExcubitorError("excubitor POST " + path + " failed: " + std::to_string(response.status) + " " +
			lapilli::text::js_slice(response.body, 0, 300));
	}
	if (!parsed) throw ExcubitorError("excubitor POST " + path + " failed: invalid json");
	ControlResult result;
	result.body = parsed->is_object() ? *parsed : Json::object();
	if (const auto ok = result.body.find("ok"); ok != result.body.end() && ok->is_boolean()) result.ok = ok->get<bool>();
	const auto text = [&result](const char* key) {
		const auto it = result.body.find(key);
		return it != result.body.end() && it->is_string() ? std::optional<std::string>(it->get<std::string>()) : std::nullopt;
	};
	result.stderr_text = text("stderr");
	//監督役につながらないときは stderr が無く、理由は message か error にある
	if (!result.ok && result.stderr_text.value_or("").empty()) {
		for (const char* key : {"message", "error"}) {
			const auto reason = text(key);
			if (!reason || reason->empty()) continue;
			result.stderr_text = reason;
			break;
		}
	}
	return result;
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

} // namespace concordia::excubitor
