// Domain: taskflow
// Actio への認証つきの HTTP (TS 版 actio-transport.ts の写し)。説明は transport.hpp。
#include "actio/transport.hpp"

#include "actio/acting_for.hpp"
#include "actio/failure.hpp"
#include "excubitor/service_port.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <chrono>
#include <thread>

namespace concordia::actio {

namespace {

using lapilli::Json;

std::int64_t wall_now() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

double steady_ms() {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string port_text(const std::optional<int>& port) { return port ? std::to_string(*port) : std::string("none"); }

//GET /api/teams の { teams: [{ id, role }] } (zod の LocalTeams)。形が違えば nullopt
std::optional<std::vector<std::pair<std::string, std::string>>> parse_teams(const Json& body) {
	if (!body.is_object()) return std::nullopt;
	const auto teams = body.find("teams");
	if (teams == body.end() || !teams->is_array()) return std::nullopt;
	std::vector<std::pair<std::string, std::string>> out;
	for (const auto& team : *teams) {
		if (!team.is_object()) return std::nullopt;
		const auto id = team.find("id");
		const auto role = team.find("role");
		if (id == team.end() || !id->is_string() || role == team.end() || !role->is_string()) return std::nullopt;
		out.emplace_back(id->get<std::string>(), role->get<std::string>());
	}
	return out;
}

} // namespace

Transport::Transport(TransportOptions options) : options_(std::move(options)) {
	if (!options_.fetch) options_.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
	if (!options_.sleep) {
		options_.sleep = [](std::int64_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
	}
}

std::int64_t Transport::now() const { return options_.now ? options_.now() : wall_now(); }

void Transport::warn(const std::string& message) const {
	if (options_.warn) options_.warn(message);
}

ActioError Transport::scope_failure(const char* stage, const std::string& message) {
	warn(std::string("Actio response verification failed: stage=") + stage + " reason=" + describe_failure(message).code);
	return ActioError(message);
}

Json Transport::request(const Binding& access, const std::string& method, const std::string& path, const std::optional<Json>& body) {
	if (access.service()) return read_as_service(access, method, path);
	const bool local = access.local();
	if (local && (access.owner_id != "actio-local" || access.subsidiary_id || access.token_env)) {
		throw ActioError("Invalid Actio authentication binding");
	}
	std::optional<std::string> token;
	if (access.token_env && !access.token_env->empty() && options_.token) {
		if (const auto value = options_.token(*access.token_env)) {
			auto trimmed = lapilli::text::js_trim(*value);
			if (!trimmed.empty()) token = std::move(trimmed);
		}
	}
	if (!local && !token) throw ActioError("Actio task credential is required");
	//人の代わりに話せるのはローカルの持ち主だけ (Actio はこのヘッダを loopback からしか信じない)
	const auto extra = local && method != "GET" ? acting_for_headers() : lapilli::http::Headers{};
	if (local && extra.empty()) {
		if (auto link = current_link()) {
			const Route route{std::move(link), {}, std::nullopt};
			verify_owner(route, access);
			if (auto answer = send("resource", route, method, path, body, extra)) return std::move(*answer);
		}
	}
	const Route route{nullptr, "http://127.0.0.1:" + std::to_string(resolve_port()), std::move(token)};
	verify_owner(route, access);
	return send("resource", route, method, path, body, extra).value();
}

Json Transport::read_as_service(const Binding& access, const std::string& method, const std::string& path) {
	if (access.owner_id != kServiceOwner || access.subsidiary_id || access.token_env || !access.team_id) {
		throw ActioError("Invalid Actio authentication binding");
	}
	//公開モードの Actio はサービスの書き込みを受けない。送らずに、書けないと分かる失敗にする
	if (method != "GET") throw ActioError(kServiceReadOnly);
	auto link = current_link();
	if (!link) throw ActioError(kServiceLinkRequired);
	const Route route{std::move(link), {}, std::nullopt};
	auto answer = send("resource", route, method, path, std::nullopt, {});
	if (!answer) throw ActioError(kServiceLinkRequired);
	return std::move(*answer);
}

std::shared_ptr<Link> Transport::current_link() {
	const std::lock_guard lock(mutex_);
	return link_;
}

void Transport::use_link(std::shared_ptr<Link> link) {
	const std::lock_guard lock(mutex_);
	link_ = std::move(link);
}

void Transport::verify_owner(const Route& route, const Binding& access) {
	const bool local = access.local();
	//Actio は無効なトークンを匿名として扱うことがあるので、作成も含めて毎回、本当の持ち主を確かめる
	const auto identity = send("identity", route, "GET", "/api/auth/me", std::nullopt, {}).value();
	const auto id = identity.is_object() ? identity.find("id") : identity.end();
	if (!identity.is_object() || id == identity.end() || !id->is_string() || id->get<std::string>() != access.owner_id) {
		throw scope_failure("identity", "Actio task identity mismatch");
	}
	const auto mode = identity.find("localMode");
	const bool local_identity = mode != identity.end() && mode->is_boolean() && mode->get<bool>();
	const auto loopback = identity.find("access");
	const bool loopback_access = loopback != identity.end() && loopback->is_string() && loopback->get<std::string>() == "loopback";
	if (local ? !local_identity || !loopback_access : local_identity) {
		throw scope_failure("identity", "Actio task authentication mode mismatch");
	}
	if (local && access.team_id) {
		const auto teams = parse_teams(send("team", route, "GET", "/api/teams", std::nullopt, {}).value());
		if (!teams) throw scope_failure("team", "Invalid Actio team list response");
		if (std::none_of(teams->begin(), teams->end(), [&](const auto& team) { return team.first == *access.team_id && team.second == "leader"; })) {
			throw scope_failure("team", "Actio task team access mismatch");
		}
	}
}

std::optional<int> Transport::recent_port() {
	std::lock_guard lock(mutex_);
	if (!last_port_) return std::nullopt;
	if (now() - last_port_->at <= kLastPortTtlMs) return last_port_->port;
	return std::nullopt;
}

int Transport::resolve_port() {
	std::optional<excubitor::Service> service;
	try {
		service = options_.find(options_.timeout_ms);
	} catch (const std::exception&) {
		//Excubitor に届かない (遅い・止まっている) のは Actio が止まった証拠ではない。直近のポートで凌ぐ
		const auto fallback = recent_port();
		warn("Actio endpoint lookup failed: reason=actio_service_lookup_failed fallback_port=" + port_text(fallback));
		if (fallback) return *fallback;
		throw ActioError(kLookupFailed);
	}
	//再起動の前の観測値が残ることがあるので、catalog の宣言があればそちらが正本 (宣言自身が正しい値であること)
	const std::optional<int> port = service && service->catalog_port_declared ? service->catalog_port
																			  : excubitor::resolve_service_port(service);
	if (!service || service->state != "running" || !port) {
		//Excubitor の状態は遅れたり揺れたりする (2026-11-17)。Actio 自身の liveness で決め、catalog の状態は記録だけ
		std::vector<int> candidates;
		if (port) candidates.push_back(*port);
		if (const auto recent = recent_port(); recent && std::find(candidates.begin(), candidates.end(), *recent) == candidates.end()) {
			candidates.push_back(*recent);
		}
		std::optional<int> live;
		for (const int candidate : candidates) {
			if (is_live(candidate)) {
				live = candidate;
				break;
			}
		}
		const std::string state = service ? (service->state.empty() ? std::string("undefined") : service->state) : std::string("missing");
		const std::string head = "actio-transport: catalog state=" + state + " port=" + port_text(port) + "; ";
		if (live) {
			if (options_.log) options_.log(head + "/api/health/live answered on " + std::to_string(*live) + ", using it");
			const auto at = now();
			std::lock_guard lock(mutex_);
			last_port_ = LastPort{*live, at};
			return *live;
		}
		if (options_.log) options_.log(head + "no live Actio endpoint");
		{
			std::lock_guard lock(mutex_);
			last_port_.reset();
		}
		throw ActioError(kServiceUnavailable);
	}
	const auto at = now();
	std::lock_guard lock(mutex_);
	last_port_ = LastPort{*port, at};
	return *port;
}

bool Transport::is_live(int port) {
	lapilli::http::ClientRequest request;
	request.method = "GET";
	request.url = "http://127.0.0.1:" + std::to_string(port) + "/api/health/live";
	request.redirect = lapilli::http::RedirectMode::error;
	const auto timeout = std::chrono::milliseconds(std::min(options_.timeout_ms, kLivenessTimeoutMs));
	request.timeout = timeout;
	request.connect_timeout = timeout;
	request.user_agent = "concordia";
	try {
		const auto response = options_.fetch(request);
		if (!response.ok()) return false;
		const auto body = lapilli::json::parse(response.body);
		if (!body.is_object()) return false;
		const auto service = body.find("service");
		return service != body.end() && service->is_string() && service->get<std::string>() == "actio";
	} catch (const std::exception&) {
		return false;
	}
}

std::optional<Transport::Received> Transport::exchange(const Route& route, const std::string& method, const std::string& path, const std::optional<Json>& body,
	const lapilli::http::Headers& extra, std::chrono::milliseconds timeout) const {
	Received out;
	if (route.link) {
		auto reply = route.link->call(method, path, body, timeout);
		if (!reply) return std::nullopt;
		out.status = reply->status;
		out.body = std::move(reply->body);
		return out;
	}
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = route.base + path;
	request.redirect = lapilli::http::RedirectMode::error;
	request.timeout = timeout;
	request.connect_timeout = timeout;
	request.user_agent = "concordia";
	request.headers = extra;
	if (route.token) lapilli::http::set_header(request.headers, "authorization", "Bearer " + *route.token);
	lapilli::http::set_header(request.headers, "content-type", "application/json");
	if (body) request.body = lapilli::json::stringify(*body);
	const auto response = options_.fetch(request);
	out.status = response.status;
	if (response.ok()) out.body = lapilli::json::try_parse(response.body);
	return out;
}

std::optional<Json> Transport::send(const char* stage, const Route& route, const std::string& method, const std::string& path, const std::optional<Json>& body,
	const lapilli::http::Headers& extra) {
	const double deadline = steady_ms() + static_cast<double>(options_.timeout_ms);
	//1 回目が詰まっても読み取りの持ち時間を残す
	const std::int64_t first_timeout = method == "GET" && options_.timeout_ms > 300 ? (options_.timeout_ms + 1) / 2 : options_.timeout_ms;
	for (int attempt = 1;; ++attempt) {
		const std::int64_t timeout = attempt == 1 ? first_timeout
												  : std::max<std::int64_t>(0, static_cast<std::int64_t>(deadline - steady_ms()));
		if (timeout == 0) throw ActioError(kReadTimedOut);
		std::optional<int> status;
		std::string failure;
		std::string cause = "none";
		try {
			auto received = exchange(route, method, path, body, extra, std::chrono::milliseconds(timeout));
			if (!received) return std::nullopt;
			status = received->status;
			if (received->status < 200 || received->status >= 300) failure = rejected_message(received->status);
			else {
				if (received->body) return std::move(*received->body);
				failure = classify_request_failure(method, false, true);
				cause = "invalid_json";
			}
		} catch (const lapilli::http::FetchError& e) {
			cause = lapilli::http::kind_name(e.kind());
			failure = classify_request_failure(method, e.kind() == lapilli::http::FetchErrorKind::timeout, false);
		} catch (const std::exception&) {
			cause = "error";
			failure = classify_request_failure(method, false, false);
		}
		const auto reason = describe_failure(failure).code;
		const auto delay = read_retry_delay(method, reason, attempt, deadline - steady_ms(), status);
		warn(std::string(route.link ? "Actio link request failed: stage=" : "Actio HTTP request failed: stage=") + stage + " method=" + method + " attempt=" + std::to_string(attempt)
			+ " reason=" + reason + " http_status=" + (status ? std::to_string(*status) : std::string("none")) + " cause_code=" + cause
			+ " retry_delay_ms=" + (delay ? std::to_string(*delay) : std::string("none")));
		if (!delay) throw ActioError(failure);
		options_.sleep(*delay);
	}
}

} // namespace concordia::actio
