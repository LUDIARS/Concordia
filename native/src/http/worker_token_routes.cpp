// Domain: http-interface
// @spec ワーカーが公開の 443 から管制へつなぐ道 / 3. トークン
#include "http/worker_token_routes.hpp"

#include "http/admin_guard.hpp"
#include "web_sso/admin_actor.hpp"
#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace concordia::http {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kRoot = "/v1/admin/worker-tokens";

ServerResponse private_json(int status, const Json& body) {
	auto response = json_response(status, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

//Cernere でログインした組織の管理者 (役割は入口が確かめた後)。Cookie だけで動くので、同じオリジンの画面からの送信だけを、その人の操作とする
std::expected<std::string, ServerResponse> signed_in(const ServerRequest& request, const RequestContext& context) {
	if (context.client || context.assistant) return std::unexpected(error_response(403, "human_only"));
	if (!context.public_side || !context.web_identity) return std::unexpected(error_response(403, "cernere_login_required"));
	const auto host = request.header("host").value_or("");
	if (request.header("sec-fetch-site") != std::optional<std::string>("same-origin") || request.header("origin") != std::optional("https://" + host)) return std::unexpected(error_response(403, "same_origin_only"));
	return context.web_identity->user_id;
}

//頼みの中身。画面から直に送る物も、端末からの物も、この形にそろえてから行う
struct Ask {
	std::string action;
	std::string worker;
	std::set<std::string> sites;
	int days = 0;
	worker_gate::Trust trust;	//出す時だけ

	[[nodiscard]] Json json() const {
		Json out{{"action", action}, {"worker", worker}};
		if (action == "issue") out["sites"] = std::vector<std::string>(sites.begin(), sites.end());
		if (action != "revoke") out["days"] = days;
		if (trust.thinking) out["thinking"] = true;
		if (trust.reviews) out["reviews"] = true;
		if (!trust.loop_site.empty()) out["loopSite"] = trust.loop_site;
		return out;
	}
};

std::optional<Ask> read_ask(const std::string& action, const Json& body) {
	if (action != "issue" && action != "rotate" && action != "revoke") return std::nullopt;
	//任せる物は、出す時だけ書ける。書かなければ任せない
	worker_gate::Trust trust;
	std::size_t chosen = 0;
	for (const auto& [name, chosen_one] : {std::pair{"thinking", &trust.thinking}, std::pair{"reviews", &trust.reviews}}) {
		if (action != "issue" || !body.contains(name)) continue;
		if (!body.at(name).is_boolean()) return std::nullopt;
		*chosen_one = body.at(name).get<bool>();
		++chosen;
	}
	if (action == "issue" && body.contains("loopSite")) {
		if (!body.at("loopSite").is_string() || body.at("loopSite").get<std::string>().empty()) return std::nullopt;
		trust.loop_site = body.at("loopSite").get<std::string>();
		++chosen;
	}
	if (body.size() != (action == "issue" ? 3U + chosen : action == "rotate" ? 2U : 1U) || !body.contains("worker") || !body.at("worker").is_string()) return std::nullopt;
	Ask out{.action = action, .worker = body.at("worker").get<std::string>(), .sites = {}, .days = 0, .trust = std::move(trust)};
	if (action == "issue") {
		if (!body.contains("sites") || !body.at("sites").is_array()) return std::nullopt;
		for (const auto& site : body.at("sites")) {
			if (!site.is_string() || !out.sites.insert(site.get<std::string>()).second) return std::nullopt;
		}
	}
	if (action != "revoke") {
		const auto days = body.find("days");
		if (days == body.end() || !days->is_number_integer()) return std::nullopt;
		out.days = static_cast<int>(std::clamp<std::int64_t>(days->get<std::int64_t>(), 0, 100'000));
	}
	return out;
}

//行う。できなければ理由の語
std::expected<Json, std::string> carry_out(const WorkerTokenRouteDeps& deps, const Ask& ask, const std::string& by) {
	if (ask.action == "revoke") {
		if (!deps.revoke(ask.worker, by)) return std::unexpected("worker_not_found");
		return Json{{"worker", ask.worker}};
	}
	const auto issued = ask.action == "issue" ? deps.issue(ask.worker, ask.sites, ask.days, by, ask.trust) : deps.rotate(ask.worker, ask.days, by);
	if (!issued) return std::unexpected(issued.error());
	return Json{{"worker", ask.worker}, {"token", issued->token}, {"expiresAt", issued->expires_at}};
}

ServerResponse direct(const WorkerTokenRouteDeps& deps, const std::optional<Ask>& ask, const std::string& by) {
	if (!ask) return error_response(400, "invalid_body");
	auto done = carry_out(deps, *ask, by);
	if (!done) return error_response(done.error().starts_with("invalid_") ? 400 : done.error() == "worker_not_found" ? 404 : 409, done.error());
	(*done)["ok"] = true;
	return private_json(200, *done);
}

//端末からの頼み。parts は requests の下
ServerResponse handle_requests(const WorkerTokenRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::vector<std::string>& parts, const Json& body) {
	if (parts.empty() || (parts.size() == 1 && parts[0] == "collect" && request.method == "POST")) {
		if (request.method != "POST") return error_response(405, "method_not_allowed");
		if (auto rejected = admin_rejection(request, context)) return std::move(*rejected);
		if (!parts.empty()) {
			const auto told = body.size() == 1 && body.contains("key") && body.at("key").is_string() ? deps.collect(body.at("key").get<std::string>()) : std::nullopt;
			return told ? private_json(200, *told) : error_response(404, "request_not_found");
		}
		auto rest = body;
		const auto action = body.contains("action") && body.at("action").is_string() ? body.at("action").get<std::string>() : std::string();
		rest.erase("action");
		const auto ask = read_ask(action, rest);
		if (!ask) return error_response(400, "invalid_body");
		const auto opened = deps.open_request(ask->json());
		return opened ? private_json(200, Json{{"ok", true}, {"code", opened->code}, {"key", opened->key}, {"expiresAt", opened->expires_at}}) : error_response(429, "too_many_requests");
	}
	if (is_read(request)) {
		if (!context.web_identity) return error_response(403, "cernere_login_required");
		const auto ask = parts.size() == 1 ? deps.request_of(parts[0]) : std::nullopt;
		return ask ? private_json(200, *ask) : error_response(404, "request_not_found");
	}
	const auto by = signed_in(request, context);
	if (!by) return by.error();
	if (parts.size() != 2 || (parts[1] != "approve" && parts[1] != "decline")) return error_response(404, "not_found");
	Json outcome;
	const bool known = deps.decide(parts[0], [&](const Json& said) {
		Json out{{"state", "declined"}};
		if (parts[1] == "approve") {
			auto rest = said;
			rest.erase("action");
			auto done = carry_out(deps, *read_ask(said.at("action").get<std::string>(), rest), *by);
			out = done ? *done : Json{{"error", done.error()}};
			out["state"] = done ? "approved" : "failed";
		}
		//許した人の画面には、トークンを出さない。受け取るのは頼んだ端末だけ
		outcome = out;
		outcome.erase("token");
		return out;
	});
	return known ? private_json(200, outcome) : error_response(404, "request_not_found");
}

} // namespace

std::optional<ServerResponse> handle_worker_tokens(const WorkerTokenRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kRoot);
	if (!rest) return std::nullopt;
	if (!deps.list) return error_response(503, "worker_gate_disabled");
	auto parts = path_segments(*rest);
	const auto body = is_read(request) ? std::optional(Json::object()) : request.body.empty() ? std::optional(Json::object()) : lapilli::json::try_parse(request.body);
	if (!body || !body->is_object()) return error_response(400, "invalid_body");
	if (parts.size() == 2 && parts[0] == "control" && deps.local_enrollment) {
		const auto denied = [] { return error_response(403, "local_control_only"); };
		if (request.method != "POST" || !request.query.empty() || context.public_side || context.client || context.assistant || context.web_identity ||
			context.admin_actor != web_sso::AdminActor::Allowed || (request.remote_address != "127.0.0.1" && request.remote_address != "::1")) return denied();
		if (request.path != std::string(kRoot) + "/control/" + parts[1]) return denied();
		int admins = 0, hosts = 0;
		for (const auto& field : request.headers) {
			const auto name = lapilli::text::ascii_lower(field.first);
			if (name == "host") ++hosts;
			if (name == "via" || name == "x-real-ip") return denied();
			if (name == web_sso::kAdminTokenHeader) ++admins;
			if (name == "origin" || name == "authorization" || name == "cookie" || name == "forwarded" ||
				name.starts_with("x-forwarded-") || name.starts_with("cf-") || name.starts_with("sec-fetch-")) return denied();
		}
		if (hosts != 1 || admins != 1 || body->size() != 1) return denied();
		const std::string prefix = "concordia_worker_ctl_";
		const std::string by = "local-control:admin";
		if (parts[1] == "issue" && body->contains("site") && body->at("site").is_string()) {
			const auto worker = prefix + lapilli::crypto::random_hex(12);
			return direct(deps, read_ask("issue", Json{{"worker", worker}, {"sites", Json::array({body->at("site")})}, {"days", 1}}), by);
		}
		if (!body->contains("worker") || !body->at("worker").is_string() || !body->at("worker").get<std::string>().starts_with(prefix)) return denied();
		if (parts[1] == "revoke") return direct(deps, read_ask("revoke", *body), by);
		if (parts[1] == "rotate") {
			auto named = *body;
			named["days"] = 1;
			return direct(deps, read_ask("rotate", named), by);
		}
		return denied();
	}
	if (!parts.empty() && parts[0] == "requests") {
		parts.erase(parts.begin());
		return handle_requests(deps, request, context, parts, *body);
	}
	if (is_read(request)) {
		if (auto rejected = viewer_rejection(request, context)) return rejected;
		return parts.empty() ? private_json(200, Json{{"ok", true}, {"workers", deps.list()}}) : error_response(404, "not_found");
	}
	if (request.method != "POST") return error_response(405, "method_not_allowed");
	const auto by = signed_in(request, context);
	if (!by) return by.error();
	if (parts.empty()) return direct(deps, read_ask("issue", *body), *by);
	if (parts.size() == 1 && parts[0] == "revoke-issued-by") {
		const auto issuer = body->size() == 1 && body->contains("issuedBy") && body->at("issuedBy").is_string() ? body->at("issuedBy").get<std::string>() : std::string();
		if (issuer.empty()) return error_response(400, "invalid_body");
		return private_json(200, Json{{"ok", true}, {"workers", deps.revoke_issued_by(issuer, *by)}});
	}
	if (parts.size() != 2 || (parts[1] != "rotate" && parts[1] != "revoke") || body->contains("worker")) return error_response(404, "not_found");
	auto named = *body;
	named["worker"] = parts[0];
	return direct(deps, read_ask(parts[1], named), *by);
}

} // namespace concordia::http
