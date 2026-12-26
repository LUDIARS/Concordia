// Domain: http-interface
#include "http/cost_routes.hpp"

#include "http/admin_guard.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::int64_t kMaxSafeInteger = 9'007'199'254'740'991;

//TS 版の integerQuery: 数字だけの整数で min 以上。それ以外は既定値
std::int64_t integer_query(const ServerRequest& request, const char* name, std::int64_t fallback, std::int64_t min) {
	const auto text = lapilli::text::js_trim(lapilli::url::query_get(lapilli::url::parse_query(request.query), name).value_or(""));
	if (text.empty() || !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) return fallback;
	std::int64_t value = 0;
	const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
	return parsed.ec == std::errc() && value <= kMaxSafeInteger && value >= min ? value : fallback;
}

ServerResponse private_json(const Json& body) {
	auto response = json_response(200, body);
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

//TS 版 weekly-quota.ts の固定の 4 件。どれも未計測
Json unmeasured_quotas() {
	Json providers = Json::array();
	for (const auto& [key, provider, label] : {std::tuple("chatgpt", "codex-cli", "ChatGPT"), std::tuple("claude", "claude-code", "Claude"), std::tuple("gemini", "antigravity-cli", "Gemini"),
			 std::tuple("grok", "grok-cli", "Grok")}) {
		providers.push_back(Json{{"key", key}, {"provider", provider}, {"label", label}, {"plan", nullptr}, {"usedWeeklyPct", nullptr}, {"remainWeeklyPct", nullptr}, {"resetWeeklyAt", nullptr},
			{"sampledAt", nullptr}});
	}
	return Json{{"providers", std::move(providers)}};
}

} // namespace

std::optional<ServerResponse> handle_cost(const nexus::UsageViewDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, "/v1/cost");
	if (!rest || !is_read(request)) return std::nullopt;
	if (*rest == "limit-timeseries") return private_json(Json{{"points", Json::array()}, {"providers", Json::object()}});
	if (*rest == "limits/latest") return private_json(unmeasured_quotas());
	if (*rest != "overview" && *rest != "timeseries") return std::nullopt;
	if (!deps.store) return error_response(503, "nexus_usage_unavailable");
	if (*rest == "overview") return private_json(nexus::cost_overview_json(deps, context.viewer));
	const auto since = integer_query(request, "since", deps.now_ms() / 1000 - 24 * 3600, 0);
	return private_json(nexus::cost_timeseries_json(deps, context.viewer, since, integer_query(request, "bucket", 600, 1)));
}

} // namespace concordia::http
