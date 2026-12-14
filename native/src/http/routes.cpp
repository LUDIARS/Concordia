#include "http/routes.hpp"

#include "app/health.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::http {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

constexpr std::size_t kNotifyBodyLimit = 1024;

} // namespace

hub::Viewer anonymous_viewer(const ServerRequest&) {
	return hub::Viewer{};
}

Routes::Routes(RouteDeps deps) : deps_(std::move(deps)) {
	if (!deps_.viewer) deps_.viewer = anonymous_viewer;
}

ServerResponse Routes::handle(const ServerRequest& request) const {
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (request.path == "/v1/health") {
		if (!read) return error(405, "method_not_allowed");
		return ServerResponse::json(200, lapilli::json::stringify(app::health_json(deps_.mode, deps_.hub_services)));
	}
	if (request.path == "/v1/hub/services") {
		if (!read) return error(405, "method_not_allowed");
		const hub::Viewer viewer = deps_.viewer(request);
		return ServerResponse::json(200, lapilli::json::stringify(deps_.board->snapshot(viewer, deps_.clock())));
	}
	if (request.path == "/v1/hub/notify") {
		if (request.method != "POST") return error(405, "method_not_allowed");
		return notify(request);
	}
	return error(404, "not_found");
}

ServerResponse Routes::notify(const ServerRequest& request) const {
	if (request.body.size() > kNotifyBodyLimit) return error(413, "too_large");
	lapilli::json::JsonLimits limits;
	limits.max_bytes = kNotifyBodyLimit;
	limits.max_depth = 4;
	const auto parsed = lapilli::json::try_parse(request.body, limits);
	if (!parsed || !parsed->is_object()) return error(400, "invalid_body");
	const auto service = parsed->find("service");
	if (service == parsed->end() || !service->is_string()) return error(400, "invalid_body");
	const std::string code = service->get<std::string>();
	//鍵の合わない合図は、サービスがあるかどうかも明かさない
	const auto token = deps_.notify_tokens.find(code);
	const auto presented = request.header("x-hub-token");
	if (token == deps_.notify_tokens.end() || !presented || !lapilli::crypto::constant_time_equal(*presented, token->second)) {
		return error(401, "unauthorized");
	}
	switch (deps_.throttle->offer(code, deps_.clock())) {
	case hub::NotifyDecision::unknown_service:
		return error(401, "unauthorized");
	case hub::NotifyDecision::throttled:
		return error(429, "throttled");
	case hub::NotifyDecision::accepted:
		break;
	}
	//中身は使わない。読み直すきっかけにだけする (hub-status §5、受入条件 5)
	if (deps_.refresh) deps_.refresh(code);
	return ServerResponse::json(202, "{\"accepted\":true}");
}

} // namespace concordia::http
