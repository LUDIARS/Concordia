// Domain: http-interface
// @spec 出来事の一覧 / 5. 口
#include "http/event_feed_routes.hpp"

#include "http/admin_guard.hpp"
#include "nexus/visibility.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::http {

using event_feed::Origin;
using event_feed::Reach;
using event_feed::Source;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::string_view kPath = "/v1/event-feed";
constexpr std::int64_t kDefaultLimit = 50;
constexpr std::int64_t kMaxLimit = 200;

//"*:read" は、読む物の全部 (interfaces::Client::allows と同じ)
bool granted(const RequestContext& context, std::string_view grant) {
	return std::ranges::any_of(context.client_grants, [&](const std::string& each) { return each == grant || each == "*:read"; });
}

Source source_for(const EventFeedRouteDeps& deps, const event_feed::OriginRule& rule, const RequestContext& context, bool manager, const std::optional<std::vector<std::string>>& sites) {
	if (!deps.running.contains(rule.origin)) return Source::off;
	if (context.client && !granted(context, rule.grant)) return Source::not_granted;
	if (rule.reach == Reach::managers && !manager) return Source::not_yours;
	if (rule.reach == Reach::own_site && sites && sites->empty()) return Source::not_yours;
	return Source::on;
}

} // namespace

std::optional<ServerResponse> handle_event_feed(const EventFeedRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (request.path != kPath) return std::nullopt;
	if (!is_read(request)) return error_response(405, "method_not_allowed");
	if (deps.ledger == nullptr) return error_response(503, "event_feed_unavailable");
	const auto query = lapilli::url::parse_query(request.query);
	std::int64_t limit = kDefaultLimit;
	if (const auto raw = lapilli::url::query_get(query, "limit")) {
		const auto read = std::from_chars(raw->data(), raw->data() + raw->size(), limit);
		if (read.ec != std::errc() || read.ptr != raw->data() + raw->size() || limit < 1 || limit > kMaxLimit) return error_response(400, "invalid_limit");
	}
	std::optional<event_feed::Cursor> after;
	if (const auto raw = lapilli::url::query_get(query, "after")) {
		after = event_feed::parse_cursor(*raw);
		if (!after) return error_response(400, "invalid_after");
	}
	const bool manager = !viewer_rejection(request, context);
	event_feed::Audience audience{.viewer = context.viewer, .sites = nexus::visible_sites(deps.owners, context.viewer), .origins = {}};
	const auto failing = deps.failing ? deps.failing() : std::set<Origin>{};
	std::map<Origin, Source> sources;
	for (const auto& rule : event_feed::origin_rules()) {
		const auto state = source_for(deps, rule, context, manager, audience.sites);
		if (state == Source::on) audience.origins.insert(rule.origin);
		sources.emplace(rule.origin, state == Source::on && failing.contains(rule.origin) ? Source::unreadable : state);
	}
	auto response = json_response(200, event_feed::page_json(deps.ledger->read(audience, after, limit, deps.now_ms()), sources, deps.keep_days, deps.loops));
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

} // namespace concordia::http
