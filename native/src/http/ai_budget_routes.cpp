// Domain: http-interface
#include "http/ai_budget_routes.hpp"

#include "http/admin_guard.hpp"
#include "http/staff_routes.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_check.hpp"
#include "http/zod_schema.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::size_t kBodyLimit = 16 * 1024;
constexpr double kMaxUsd = 1'000'000;
constexpr double kMaxCount = 1'000'000'000;
constexpr const char* kPrefix = "/v1/admin/budgets";

//JSON の数。JS と同じく、割り切れる値は整数の形で出す
Json usd(std::int64_t micro_usd) {
	if (micro_usd % static_cast<std::int64_t>(ai::kMicroUsdPerUsd) == 0) return micro_usd / static_cast<std::int64_t>(ai::kMicroUsdPerUsd);
	return static_cast<double>(micro_usd) / ai::kMicroUsdPerUsd;
}
Json limit_out(const ai::Limit& limit) {
	return Json{{"usd", limit.micro_usd ? usd(*limit.micro_usd) : Json(nullptr)}, {"turns", limit.turns ? Json(*limit.turns) : Json(nullptr)}};
}
Json amount_out(const ai::Amount& amount) { return Json{{"usd", usd(amount.micro_usd)}, {"turns", amount.turns}}; }
Json period_out(const ai::PeriodUsage& usage) { return Json{{"settled", amount_out(usage.settled)}, {"reserved", amount_out(usage.reserved)}}; }
Json usage_out(const ai::TierUsage& usage) { return Json{{"day", period_out(usage.day)}, {"month", period_out(usage.month)}}; }

std::int64_t micro_usd(const Json& value) { return static_cast<std::int64_t>(std::floor(value.get<double>() * ai::kMicroUsdPerUsd + 0.5)); }
ai::Limit limit_in(const Json& value) {
	ai::Limit out;
	if (!value.at("usd").is_null()) out.micro_usd = micro_usd(value.at("usd"));
	if (!value.at("turns").is_null()) out.turns = static_cast<std::int64_t>(value.at("turns").get<double>());
	return out;
}

zod::Type limit_schema() {
	return zod::object({{"usd", zod::number().min(0).max(kMaxUsd).nullable()}, {"turns", zod::number().integer().min(0).max(kMaxCount).nullable()}}).strict();
}
zod::Type reason_schema() { return zod::string().max(500).default_value(""); }
const zod::Type& org_schema() {
	static const zod::Type kSchema = zod::object({{"day", limit_schema()}, {"month", limit_schema()}, {"reserve_usd", zod::number().min(0).max(kMaxUsd)}, {"reason", reason_schema()}}).strict();
	return kSchema;
}
const zod::Type& self_schema() {
	static const zod::Type kSchema = zod::object({{"day", limit_schema()}, {"month", limit_schema()}, {"reason", reason_schema()}}).strict();
	return kSchema;
}
const zod::Type& stop_schema() {
	static const zod::Type kSchema = zod::object({{"stopped", zod::boolean()}, {"reason", reason_schema()}}).strict();
	return kSchema;
}

std::optional<double> query_number(const ServerRequest& request, std::string_view name) {
	const auto value = lapilli::url::query_get(lapilli::url::parse_query(request.query), name);
	return value ? js_number(*value) : std::nullopt;
}
ai::BudgetStore::Page page_of(const ServerRequest& request) {
	ai::BudgetStore::Page page;
	const auto whole = [&](std::string_view name) {
		const auto value = query_number(request, name);
		return value && std::isfinite(*value) && *value == std::floor(*value) && *value > 0 ? std::optional(std::min(*value, 9e15)) : std::nullopt;
	};
	if (const auto limit = whole("limit")) page.limit = static_cast<std::int64_t>(std::min(*limit, 200.0));
	if (const auto offset = whole("offset")) page.offset = static_cast<std::int64_t>(*offset);
	return page;
}
std::optional<double> since_of(const ServerRequest& request) {
	const auto value = query_number(request, "since");
	return value && std::isfinite(*value) && *value > 0 ? value : std::nullopt;
}
ServerResponse page_response(const char* key, Json rows, std::int64_t total, const ai::BudgetStore::Page& page) {
	return json_response(200, Json{{key, std::move(rows)}, {"total", total}, {"limit", page.limit}, {"offset", page.offset}});
}
Json parsed(const Json& text) {
	return text.is_string() ? lapilli::json::try_parse(text.get<std::string>()).value_or(Json()) : Json(nullptr);
}
ServerResponse ok() { return json_response(200, Json{{"ok", true}}); }

bool known_vendor(const std::string& vendor) { return vendor == "anthropic" || vendor == "openai"; }

Json org_out(ai::BudgetStore& budget, const std::string& vendor) {
	const auto limits = budget.org(vendor);
	Json config = nullptr;
	if (limits) config = Json{{"day", limit_out(limits->day)}, {"month", limit_out(limits->month)}, {"reserve_usd", usd(limits->reserve_micro_usd)}};
	const bool reserve_ok = !limits || !limits->month.micro_usd || limits->reserve_micro_usd <= *limits->month.micro_usd;
	return Json{{"vendor", vendor}, {"config", std::move(config)}, {"usage", usage_out(budget.usage("org:" + vendor))}, {"reserve_ok", reserve_ok}};
}

ServerResponse put_org(ai::BudgetStore& budget, const ServerRequest& request, const std::string& vendor) {
	const auto body = org_schema().parse(zod::read_body(request, kBodyLimit));
	if (!body.ok()) return body.invalid_body_response();
	const auto& value = *body.value;
	const ai::OrgLimits limits{limit_in(value.at("day")), limit_in(value.at("month")), micro_usd(value.at("reserve_usd"))};
	Json issues = Json::array();
	if (!limits.month.micro_usd) {
		issues.push_back(Json{{"code", "org_month_missing"}, {"vendor", vendor}});
	} else if (limits.reserve_micro_usd > *limits.month.micro_usd) {
		issues.push_back(Json{{"code", "reserve_exceeded"}, {"vendor", vendor}, {"subsidiaryMonthMicroUsd", 0}, {"reserveMicroUsd", limits.reserve_micro_usd},
			{"orgMonthMicroUsd", *limits.month.micro_usd}});
	}
	if (!issues.empty()) return json_response(400, Json{{"error", "invalid_config"}, {"issues", std::move(issues)}});
	budget.put_org(vendor, limits, value.at("reason").get<std::string>());
	return ok();
}

ServerResponse ledger(ai::BudgetStore& budget, const ServerRequest& request) {
	const auto page = page_of(request);
	const auto company = lapilli::text::js_trim(lapilli::url::query_get(lapilli::url::parse_query(request.query), "company_id").value_or(""));
	const auto found = budget.ledger(since_of(request), company.empty() ? std::nullopt : std::optional("company:" + company), page);
	Json entries = Json::array();
	for (const auto& row : found.rows) {
		entries.push_back(Json{{"id", row.at("id")}, {"at", row.at("at")}, {"session_id", row.at("session_id")}, {"launch_kind", row.at("launch_kind")}, {"vendor", row.at("vendor")},
			{"model", row.at("model")}, {"company_tier", row.at("company_tier")}, {"subject_tier", row.at("subject_tier")}, {"input_tokens", row.at("input_tokens")},
			{"output_tokens", row.at("output_tokens")}, {"cache_read_tokens", row.at("cache_read_tokens")},
			{"cache_write_tokens", row.at("cache_write_5m_tokens").get<std::int64_t>() + row.at("cache_write_1h_tokens").get<std::int64_t>()},
			{"web_search_requests", row.at("web_search_requests")}, {"web_fetch_requests", row.at("web_fetch_requests")}, {"usd", usd(row.at("micro_usd").get<std::int64_t>())},
			{"turns", row.at("turns")}, {"estimated", row.at("estimated") == 1}, {"price_version", row.at("price_version")}});
	}
	return page_response("entries", std::move(entries), found.total, page);
}

ServerResponse refusals(ai::BudgetStore& budget, const ServerRequest& request) {
	const auto page = page_of(request);
	const auto found = budget.refusals(since_of(request), page);
	Json rows = Json::array();
	for (const auto& row : found.rows) {
		Json out = Json::object();
		for (const char* key : {"id", "reason", "stage", "tier_key", "company_id", "session_id", "count", "first_at", "last_at"}) out[key] = row.at(key);
		rows.push_back(std::move(out));
	}
	return page_response("refusals", std::move(rows), found.total, page);
}

ServerResponse admin_log(ai::BudgetStore& budget, const ServerRequest& request) {
	const auto page = page_of(request);
	const auto found = budget.admin_log(page);
	Json rows = Json::array();
	for (const auto& row : found.rows) {
		rows.push_back(Json{{"id", row.at("id")}, {"at", row.at("at")}, {"action", row.at("action")}, {"target", row.at("target")}, {"before", parsed(row.at("before_json"))},
			{"after", parsed(row.at("after_json"))}, {"reason", row.at("reason")}});
	}
	return page_response("entries", std::move(rows), found.total, page);
}

ServerResponse not_ported() {
	return json_response(404, Json{{"error", "not_ported"}, {"detail", "会社・人ごとの配分は C++ 版の Cc では作らない。予算は組織と Cc 自身の 2 段だけ (計画の決定 71)"}});
}

} // namespace

std::optional<ServerResponse> handle_ai_budget(const AiBudgetRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto rest = path_below(request.path, kPrefix);
	if (!rest) return std::nullopt;
	if (auto rejected = admin_actor_rejection(context.admin_actor)) return rejected;
	if (!deps.budget) return error_response(503, "ai_budget_unavailable");
	auto& budget = *deps.budget;
	const auto parts = path_segments(*rest);
	if (parts.empty()) return error_response(404, "not_found");
	const auto& head = parts[0];
	const bool read = is_read(request);
	if (!read && !deps.write_enabled) return error_response(503, "ai_disabled");
	if (head == "org") {
		if (parts.size() == 1 && read) return json_response(200, Json{{"orgs", Json::array({org_out(budget, "anthropic"), org_out(budget, "openai")})}});
		if (parts.size() == 2 && (read || request.method == "PUT")) {
			if (!known_vendor(parts[1])) return error_response(404, "vendor_not_found");
			return read ? json_response(200, org_out(budget, parts[1])) : put_org(budget, request, parts[1]);
		}
	}
	if (parts.size() == 1 && head == "self") {
		if (read) {
			const auto limits = budget.self();
			return json_response(200, Json{{"config", limits ? Json{{"day", limit_out(limits->day)}, {"month", limit_out(limits->month)}} : Json(nullptr)}, {"usage", usage_out(budget.usage("self"))}});
		}
		if (request.method == "PUT") {
			const auto body = self_schema().parse(zod::read_body(request, kBodyLimit));
			if (!body.ok()) return body.invalid_body_response();
			budget.put_self({limit_in(body.value->at("day")), limit_in(body.value->at("month"))}, body.value->at("reason").get<std::string>());
			return ok();
		}
	}
	if (parts.size() == 1 && head == "stop") {
		if (read) return json_response(200, budget.stop_switch());
		if (request.method == "PUT") {
			const auto body = stop_schema().parse(zod::read_body(request, kBodyLimit));
			if (!body.ok()) return body.invalid_body_response();
			budget.put_stop(body.value->at("stopped").get<bool>(), body.value->at("reason").get<std::string>());
			return ok();
		}
	}
	if (parts.size() == 1 && read) {
		if (head == "ledger") return ledger(budget, request);
		if (head == "refusals") return refusals(budget, request);
		if (head == "log") return admin_log(budget, request);
		if (head == "companies") return json_response(200, Json{{"companies", Json::array()}});
		if (head == "people") return page_response("people", Json::array(), 0, page_of(request));
		if (head == "hmac-keys") return json_response(200, Json{{"keys", Json::array()}, {"write_version", nullptr}, {"missing_versions", Json::array()}});
	}
	if (head == "companies" || head == "people" || head == "hmac-keys") return not_ported();
	return error_response(404, "not_found");
}

} // namespace concordia::http
