// Domain: federation-join
// @implements SPEC-CC-FEDERATION-JOIN-SCREENS
#include "federation_join/screens.hpp"

#include "http/admin_guard.hpp"
#include "web_sso/policy.hpp"
#include "shared/iso_time.hpp"

#include <algorithm>

namespace concordia::federation_join {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kPage = "/joins";
constexpr std::string_view kRoot = "/v1/admin/federation-joins";

ServerResponse private_json(int status, const Json& body) {
	auto out = http::json_response(status, body);
	lapilli::http::set_header(out.headers, "cache-control", "private, no-store");
	return out;
}
Json time(std::int64_t at) { return at == 0 ? Json(nullptr) : Json(shared::format_iso_ms(at)); }
Json word(const std::string& text) { return text.empty() ? Json(nullptr) : Json(text); }

} // namespace

bool Screens::owns(std::string_view path) { return path == kPage || path == kRoot || (path.starts_with(kRoot) && path[kRoot.size()] == '/'); }

ServerResponse Screens::handle(const ServerRequest& request, const http::RequestContext& context) {
	if (context.client || context.assistant) return http::error_response(403, "human_only");
	if (context.web_identity && context.web_identity->organization_role == "cc:screen:fronts")
		return http::error_response(403, "screen_only");
	if (context.web_identity && context.web_identity->organization_role == "cc:screen:joins") {
		const auto& person = *context.web_identity;
		const auto now = options_.now_ms();
		if (!context.public_side || request.path != kPage || request.target != kPage ||
			request.upgrade || !request.query.empty() || person.expires_at <= static_cast<double>(now / 1000) ||
			person.organization_id.empty() || (!options_.organization.empty() && options_.organization != person.organization_id) ||
			!options_.is_owner || !options_.is_owner(person.user_id)) return http::error_response(403, "owner_only");
		if (request.method == "GET") return pending_page(book_.pending_view(now), bool(options_.check_join));
		if (request.method != "POST" || !options_.check_join || !http::person_on_screen(request, context) ||
			request.header("authorization") || request.header("content-type") != "application/json")
			return http::error_response(403, "owner_only");
		const auto cookie = web_sso::read_sso_cookie(request.header("cookie"));
		if (cookie.empty()) return http::error_response(403, "owner_only");
		Json body;
		try {
			body = lapilli::json::parse_strict(request.body, {{512, 12, 2}});
		} catch (...) { return http::error_response(400, "invalid_body"); }
		const auto param = [&](const char* key) {
			return body.contains(key) && body.at(key).is_string() ? body.at(key).get<std::string>() : std::string{};
		};
		const auto id = param("id"), ref = param("requestId"), code = param("code");
		const bool begin = param("action") == "begin" && body.size() == 2;
		if (!body.is_object() || id.size() != 27 || !id.starts_with("join_") ||
			(!begin && (param("action") != "approve" || body.size() != 4 || ref.size() != 32 ||
				ref.find_first_not_of("abcdef0123456789") != std::string::npos || code.empty() || code.size() > 40 ||
				code.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ23456789 -") != std::string::npos)))
			return http::error_response(400, "invalid_body");
		const auto row = book_.find(id);
		if (!row || row->state != State::pending || row->expires_at <= now || row->scope != "connect")
			return http::error_response(409, "not_pending");
		try {
			const auto grant = options_.check_join(cookie, id, ref);
			if (begin && !grant.confirmation_url.empty()) return private_json(200, Json{{"url",grant.confirmation_url}});
			const auto at = options_.now_ms();
			if (begin || grant.until_ms <= at || grant.until_ms > at + 30000 || !options_.is_owner(person.user_id))
				return http::error_response(403, "approval_required");
			const auto done = book_.approve(id, code, person.user_id, grant.until_ms);
			if (!done) return http::error_response(done.error() == "wrong_code" ? 400 : 409, done.error());
			return private_json(200, Json{{"ok",true}});
		} catch (const web_sso::CernereRejected&) {
			return http::error_response(403, "approval_required");
		} catch (...) { return http::error_response(503, "approval_unavailable"); }
	}
	if (http::is_read(request)) {
		if (auto rejected = http::viewer_rejection(request, context)) return std::move(*rejected);
		if (request.path == kRoot) return private_json(200, view(context));
		if (request.path != kPage) return http::error_response(404, "not_found");
		auto out = ServerResponse::text(200, joins_page(options_.loops_page, options_.operations_page, options_.fronts_page), "text/html; charset=utf-8");
		for (const auto& [name, value] : std::initializer_list<std::pair<const char*, std::string>>{{"cache-control", "no-store"}, {"content-security-policy", joins_policy()}, {"x-content-type-options", "nosniff"}, {"referrer-policy", "no-referrer"}})
			lapilli::http::set_header(out.headers, name, value);
		return out;
	}
	if (request.method != "POST" || request.path == kPage) return http::error_response(405, "method_not_allowed");
	const auto by = http::person_on_screen(request, context);
	if (!by) return by.error();
	if (!options_.organization.empty() && context.web_identity->organization_id != options_.organization) return http::error_response(403, "other_organization");
	if (options_.is_owner && !options_.is_owner(*by)) return http::error_response(403, "owner_only");
	const auto parts = http::path_segments(http::path_below(request.path, kRoot).value_or(""));
	const auto body = request.body.empty() ? std::optional(Json::object()) : lapilli::json::try_parse(request.body);
	if (!body || !body->is_object()) return http::error_response(400, "invalid_body");
	if (parts.size() != 2) return http::error_response(404, "not_found");
	const auto& id = parts[0];
	const auto& verb = parts[1];
	const auto note = [&](const std::string& what) {
		if (options_.log) options_.log("federation join: " + id + " " + what + " by " + *by);
	};
	if (verb == "approve") {
		const auto code = body->find("code");
		if (body->size() != 1 || code == body->end() || !code->is_string()) return http::error_response(400, "invalid_body");
		const auto done = book_.approve(id, code->get<std::string>(), *by);
		if (!done) {
			if (done.error() == "wrong_code") note("was not approved (wrong code)");
			return http::error_response(done.error() == "wrong_code" ? 400 : done.error() == "site_taken" ? 409 : 404, done.error());
		}
		note("approved (site " + done->site_id + ", scope " + done->scope + ")");
		return private_json(200, Json{{"ok", true}});
	}
	if (!body->empty()) return http::error_response(400, "invalid_body");
	if (verb == "deny") {
		if (!book_.deny(id, *by)) return http::error_response(404, "not_found_or_done");
		note("denied");
		return private_json(200, Json{{"ok", true}});
	}
	if (verb == "revoke") {
		const auto site = book_.revoke(id, *by);
		if (!site) return http::error_response(404, "not_found_or_done");
		if (!site->empty() && options_.disconnect) options_.disconnect(*site);
		note("revoked");
		return private_json(200, Json{{"ok", true}});
	}
	return http::error_response(404, "not_found");
}

Json Screens::view(const http::RequestContext& context) {
	const auto online = options_.connected_sites ? options_.connected_sites() : std::vector<std::string>{};
	const auto joins = book_.list();
	Json rows = Json::array();
	for (const auto& join : joins) {
		const bool current = join.state == State::claimed;
		const bool live = current && std::ranges::find(online, join.site_id) != online.end();
		const auto capacity = live && options_.declared_capacity ? options_.declared_capacity(join.site_id) : std::nullopt;
		//同じ名前の拠点が、いまつながる資格を持っているか。認めると、その資格は使えなくなる
		const bool replaces = join.state == State::pending && std::ranges::any_of(joins, [&](const Join& other) { return other.state == State::claimed && other.site_id == join.site_id; });
		rows.push_back({{"id", join.id}, {"siteId", join.site_id}, {"name", join.name}, {"platform", word(join.platform)}, {"version", word(join.version)}, {"scope", join.scope}, {"state", state_name(join.state)}, {"createdAt", time(join.created_at)},
			{"expiresAt", join.state == State::pending || join.state == State::approved || (current && join.connected_at == 0) ? time(join.expires_at) : Json(nullptr)}, {"decidedBy", word(join.decided_by)}, {"decidedAt", time(join.decided_at)}, {"claimedAt", time(join.claimed_at)},
			{"firstConnectedAt", time(join.connected_at)}, {"endedBy", word(join.ended_by)}, {"endedAt", time(join.ended_at)}, {"replaces", replaces}, {"taken", join.state == State::pending && book_.taken(join.site_id)}, {"connected", live},
			{"capacity", capacity ? Json(*capacity) : Json(nullptr)}});
	}
	const bool decides = context.web_identity && (!options_.is_owner || options_.is_owner(context.web_identity->user_id));
	return {{"url", options_.url}, {"decides", decides}, {"me", context.web_identity ? Json(context.web_identity->user_id) : Json(nullptr)}, {"organization", context.web_identity ? Json(context.web_identity->organization_id) : Json(nullptr)}, {"joins", rows}, {"now", time(options_.now_ms())}};
}

} // namespace concordia::federation_join
