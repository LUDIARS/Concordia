// Domain: org-key-budget
// 環境に委託する「考える仕事」の費用の予算 (計画の決定 71・92)。
//   予算: 単価・見積もり・精算・期間・予約と精算の手順・画面の口を、TS 版 (native/parity/tools/ai-budget.mjs) と照らす。
//   委託: 許した量の額を予約し、返ってきた使用量で精算する。
#include "ai/work_budget.hpp"
#include "app/work_budget_runtime.hpp"
#include "http/ai_budget_routes.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

#include <cstdio>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Fixture {
	Json data = load_fixture("ai-budget.json");
	std::int64_t now = 1'798'727'400'000;
	int issued = 0;
	TempDb files;
	std::unique_ptr<org::Store> store;
	std::unique_ptr<ai::BudgetStore> budget;
	http::AiBudgetRouteDeps deps;
	web_sso::AdminActor actor = web_sso::AdminActor::Allowed;

	Fixture() {
		auto db = files.open();
		ai::ensure_budget_schema(db);
		store = std::make_unique<org::Store>(std::move(db), ai::budget_integer_columns());
		budget = std::make_unique<ai::BudgetStore>(*store, org::Clock{[this] { return now; }, [this] {
			char text[37];
			std::snprintf(text, sizeof text, "00000000-0000-4000-8000-%012d", ++issued);
			return std::string(text);
		}});
		deps = {budget.get(), true};
	}
	std::optional<lapilli::http::ServerResponse> call(const std::string& method, const std::string& target, const std::string& body = {}) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = target.substr(0, target.find('?'));
		request.query = target.find('?') == std::string::npos ? "" : target.substr(target.find('?') + 1);
		request.body = body;
		http::RequestContext context;
		context.admin_actor = actor;
		return http::handle_ai_budget(deps, request, context);
	}
	//組織の上限を入れる。Cc 自身の枠は無し
	void open_budget(std::int64_t month_micro_usd = 100'000'000) { budget->put_org("anthropic", {{}, {month_micro_usd, std::nullopt}, 0}, ""); }
};

std::optional<ai::Usage> usage_of(const Json& value) {
	if (value.is_null()) return std::nullopt;
	const auto at = [&](const char* key) { return value.at(key).get<std::int64_t>(); };
	return ai::Usage{at("inputTokens"), at("cacheReadTokens"), at("cacheWrite5mTokens"), at("cacheWrite1hTokens"), at("outputTokens"), at("webSearchRequests"), at("webFetchRequests")};
}

//C++ 版は台帳に機能の名前を残す。TS 版はここが空なので、比べる前に空へ戻す
Json without_feature(Json value) {
	if (value.is_object() || value.is_array()) {
		for (auto& item : value) item = without_feature(std::move(item));
	}
	if (value.is_object() && value.contains("session_id") && value.at("session_id") == "ai:test") value["session_id"] = nullptr;
	return value;
}

} // namespace

LAPILLI_TEST("単価・見積もり・精算・期間は TS 版と同じ") {
	const auto data = load_fixture("ai-budget.json");
	LAPILLI_CHECK_EQ(ai::price_table_version(), data.at("priceVersion").get<std::string>());
	for (const auto& row : data.at("prices")) {
		const auto price = ai::org_key_price("anthropic", row.at("model").get<std::string>());
		const auto& want = row.at("price");
		LAPILLI_CHECK_EQ(price.has_value(), !want.is_null());
		if (!price) continue;
		const ai::Price wanted{want.at("inputPerMtok").get<double>(), want.at("outputPerMtok").get<double>(), want.at("cacheReadPerMtok").get<double>(),
			want.at("cacheWrite5mPerMtok").get<double>(), want.at("cacheWrite1hPerMtok").get<double>(), want.at("webSearchUsdPerCall").get<double>()};
		LAPILLI_CHECK(*price == wanted);
	}
	LAPILLI_CHECK(!ai::org_key_price("openai", "gpt-6.2-sol"));
	for (const auto& row : data.at("texts")) LAPILLI_CHECK_EQ(ai::text_tokens_upper_bound(row.at("text").get<std::string>()), row.at("tokens").get<std::int64_t>());
	for (const auto& row : data.at("estimates")) {
		const auto at = [&](const char* key) { return row.at(key).get<std::int64_t>(); };
		const auto found = ai::estimate_call(ai::org_key_price("anthropic", row.at("model").get<std::string>()),
			{at("inputTokens"), at("maxOutputTokens"), at("webSearchUses"), at("fetchUses"), at("maxContentTokens"), row.at("countsTurn").get<bool>()});
		LAPILLI_CHECK_EQ(found.has_value(), !row.at("result").is_null());
		if (found) LAPILLI_CHECK_EQ(found->micro_usd, row.at("result").at("microUsd").get<std::int64_t>());
		if (found) LAPILLI_CHECK_EQ(found->turns, row.at("result").at("turns").get<std::int64_t>());
	}
	for (const auto& row : data.at("costs")) {
		const auto found = ai::actual_cost(ai::org_key_price("anthropic", row.at("model").get<std::string>()), *usage_of(row.at("usage")));
		LAPILLI_CHECK_EQ(found.has_value(), !row.at("microUsd").is_null());
		if (found) LAPILLI_CHECK_EQ(*found, row.at("microUsd").get<std::int64_t>());
	}
	for (const auto& row : data.at("periods")) {
		const auto keys = ai::period_keys(row.at("at").get<std::int64_t>());
		LAPILLI_CHECK_EQ(keys.day, row.at("keys").at("day").get<std::string>());
		LAPILLI_CHECK_EQ(keys.month, row.at("keys").at("month").get<std::string>());
	}
}

LAPILLI_TEST("予約・精算・期限切れ・上限の設定・記録の応答は TS 版と同じ") {
	Fixture f;
	std::size_t index = 0;
	for (const auto& step : f.data.at("steps")) {
		const auto label = "step " + std::to_string(index++) + " " + step.at("kind").get<std::string>();
		f.now = step.at("at").get<std::int64_t>();
		if (step.at("kind") == "http") {
			const auto body = step.contains("body") ? lapilli::json::stringify(step.at("body")) : std::string();
			const auto response = f.call(step.at("method").get<std::string>(), step.at("target").get<std::string>(), body);
			LAPILLI_CHECK(response.has_value());
			if (response->status != step.at("status").get<int>()) std::fprintf(stderr, "%s %s: %d %s\n", label.c_str(), step.at("target").get<std::string>().c_str(), response->status, response->body.c_str());
			LAPILLI_CHECK_EQ(response->status, step.at("status").get<int>());
			LAPILLI_CHECK_EQ(lapilli::json::stringify(without_feature(*lapilli::json::try_parse(response->body))), lapilli::json::stringify(step.at("response")));
		} else if (step.at("kind") == "reserve") {
			std::optional<ai::Amount> estimate;
			if (!step.at("estimate").is_null()) estimate = ai::Amount{step.at("estimate").at("microUsd").get<std::int64_t>(), step.at("estimate").at("turns").get<std::int64_t>()};
			const auto found = f.budget->reserve(step.at("vendor").get<std::string>(), step.at("model").get<std::string>(), "test", estimate, step.at("ttlMs").get<std::int64_t>());
			const auto& want = step.at("result");
			LAPILLI_CHECK_EQ(found.ok(), want.at("ok").get<bool>());
			if (found.ok()) LAPILLI_CHECK_EQ(found.id, want.at("reservationId").get<std::string>());
			else LAPILLI_CHECK_EQ(found.reason, want.at("reason").get<std::string>());
			if (!found.ok()) LAPILLI_CHECK_EQ(found.tier, want.at("tierKey").is_null() ? std::string() : want.at("tierKey").get<std::string>());
		} else if (step.at("kind") == "settle") {
			f.budget->settle(step.at("id").get<std::string>(), step.at("model").get<std::string>(), usage_of(step.at("usage")));
		} else {
			LAPILLI_CHECK_EQ(f.budget->expire(), step.at("result").at("expired").get<std::size_t>());
		}
	}
	auto db = f.files.open();
	for (const auto& [table, columns] : f.data.at("tables").items()) {
		auto statement = db.prepare("SELECT name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('" + table + "')");
		Json actual = Json::array();
		statement.for_each([&](const lapilli::sqlite::Statement& row) {
			actual.push_back(Json{{"name", row.column_text(0)}, {"type", row.column_text(1)}, {"notnull", row.column_int64(2)},
				{"dflt_value", row.column_is_null(3) ? Json(nullptr) : Json(row.column_text(3))}, {"pk", row.column_int64(4)}});
		});
		LAPILLI_CHECK(same(actual, columns, table));
	}
}

LAPILLI_TEST("予算の口は管理トークンが要り、委託が切なら書けず、会社と人の配分は持たない") {
	Fixture f;
	LAPILLI_CHECK(!f.call("GET", "/v1/admin/budget").has_value());
	f.actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/admin/budgets/org")->status, 401);
	f.actor = web_sso::AdminActor::Allowed;
	f.deps.write_enabled = false;
	LAPILLI_CHECK_EQ(f.call("PUT", "/v1/admin/budgets/stop", R"({"stopped":true})")->status, 503);
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/admin/budgets/stop")->status, 200);
	f.deps.write_enabled = true;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/admin/budgets/companies")->body, std::string(R"({"companies":[]})"));
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/admin/budgets/people?limit=5")->body, std::string(R"({"people":[],"total":0,"limit":5,"offset":0})"));
	LAPILLI_CHECK_EQ(f.call("PUT", "/v1/admin/budgets/companies/hq", "{}")->status, 404);
	f.deps.budget = nullptr;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/admin/budgets/org")->status, 503);
}

LAPILLI_TEST("上限に近づいた知らせと達した知らせは、同じ期間に 1 回だけ出る") {
	Fixture f;
	f.budget->put_org("anthropic", {{100, std::nullopt}, {1000, std::nullopt}, 0}, "");
	LAPILLI_CHECK(f.budget->due_notices().empty());
	const auto spend = [&](std::int64_t micro_usd) {
		const auto held = f.budget->reserve("anthropic", "claude-sonnet-5-5", "test", ai::Amount{micro_usd, 1}, 1000);
		LAPILLI_CHECK(held.ok());
		f.budget->settle(held.id, "unknown", std::nullopt);
	};
	spend(80);
	auto notices = f.budget->due_notices();
	LAPILLI_CHECK_EQ(notices.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(notices[0], std::string("組織 (Anthropic) (今日)の AI の予算が上限に近づきました。WebUI で確かめてください。"));
	LAPILLI_CHECK(f.budget->due_notices().empty());
	spend(20);
	notices = f.budget->due_notices();
	LAPILLI_CHECK_EQ(notices.size(), std::size_t{1});
	LAPILLI_CHECK(notices[0].find("達しました") != std::string::npos);
	f.now += 24 * 3'600'000;
	spend(100);
	LAPILLI_CHECK_EQ(f.budget->due_notices().size(), std::size_t{1});
}

LAPILLI_TEST("委託する仕事: 許した量の額を予約し、返った使用量と答えたモデルで精算し、始めなければ戻す") {
	Fixture f;
	ai::WorkBudget budget(*f.budget, ai::default_models());
	thinking::Work work;
	work.prompt = std::string(400, 'a');
	work.max_tokens = 1000;
	const auto estimate = budget.estimate(work);
	const auto cost = estimate.at("micro_usd").get<std::int64_t>();
	LAPILLI_CHECK(estimate.at("model") == Json(ai::default_models().at("sonnet")) && cost >= 15'000);
	LAPILLI_CHECK(budget.refusal() == "required_limit_missing" && budget.reserve("knowledge-search", estimate, 1000).reason == "required_limit_missing");
	f.open_budget();
	LAPILLI_CHECK(!budget.refusal());
	const auto used = [&] { return f.budget->usage("self").month; };

	auto hold = budget.reserve("knowledge-search", estimate, 1000);
	LAPILLI_CHECK(!hold.id.empty() && used().reserved == (ai::Amount{cost, 1}));
	budget.settle(hold.id, "claude-haiku-5-5", Json{{"input_tokens", 1000}, {"output_tokens", 100}});
	LAPILLI_CHECK(used().reserved == ai::Amount{} && used().settled == (ai::Amount{750, 1}));
	budget.settle(hold.id, "claude-haiku-5-5", nullptr);	//1 回だけ
	LAPILLI_CHECK(used().settled == (ai::Amount{750, 1}));

	hold = budget.reserve("knowledge-search", estimate, 1000);
	budget.release(hold.id);
	budget.release(hold.id);
	LAPILLI_CHECK(used().reserved == ai::Amount{} && used().settled == (ai::Amount{750, 1}));

	//使用量が分からなければ、予約した額のまま
	hold = budget.reserve("knowledge-search", estimate, 1000);
	budget.settle(hold.id, "", nullptr);
	LAPILLI_CHECK(used().settled == (ai::Amount{750 + cost, 2}));

	work.role = "unknown";
	LAPILLI_CHECK_EQ(budget.reserve("knowledge-search", budget.estimate(work), 1000).reason, std::string("uncountable"));
	f.open_budget(751 + cost);
	work.role = "sonnet";
	LAPILLI_CHECK(!budget.refusal() && budget.reserve("knowledge-search", budget.estimate(work), 1000).reason == "org_tier");
	f.open_budget(750 + cost);
	LAPILLI_CHECK(budget.refusal() == "org_tier");
	f.budget->put_stop(true, "");
	LAPILLI_CHECK(budget.refusal() == "stopped");
}
