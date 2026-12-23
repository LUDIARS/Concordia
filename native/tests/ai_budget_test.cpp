// Cc 自身の AI の予算と呼び出しの口 (計画の決定 71)。
//   予算: 単価・見積もり・精算・期間・予約と精算の手順・画面の口を、TS 版 (native/parity/tools/ai-budget.mjs) と照らす。
//   呼び出し: 偽の応答で確かめる。本物の API は呼ばない。
#include "ai/caller.hpp"
#include "app/ai_runtime.hpp"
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

Json message(const std::string& stop, Json content, Json usage = Json{{"input_tokens", 100}, {"output_tokens", 10}}) {
	return Json{{"type", "message"}, {"model", "claude-sonnet-5-5"}, {"stop_reason", stop}, {"content", std::move(content)}, {"usage", std::move(usage)}};
}
Json text_block(const std::string& text) { return Json{{"type", "text"}, {"text", text}}; }

struct FakeApi {
	std::vector<lapilli::http::ClientRequest> requests;
	std::vector<lapilli::http::ClientResponse> answers;
	std::vector<std::string> logs;
	void answer(const Json& body, int status = 200) {
		lapilli::http::ClientResponse response;
		response.status = status;
		response.body = lapilli::json::stringify(body);
		answers.push_back(std::move(response));
	}
	ai::Caller::Deps deps(Fixture& f) {
		ai::Caller::Deps out;
		out.api_key = " secret-key ";
		out.now_ms = [&f] { return f.now; };
		out.log = [this](const std::string& text) { logs.push_back(text); };
		out.fetch = [this](const lapilli::http::ClientRequest& request) {
			requests.push_back(request);
			if (requests.size() > answers.size()) throw std::runtime_error("secret-key could not reach the host");
			return answers[requests.size() - 1];
		};
		return out;
	}
	[[nodiscard]] Json sent(std::size_t index) const { return *lapilli::json::try_parse(requests.at(index).body); }
};

ai::Request simple(const std::string& prompt = "問い") {
	ai::Request request;
	request.feature = "test";
	request.prompt = prompt;
	return request;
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

LAPILLI_TEST("予算の口は管理トークンと CONCORDIA_AI が要り、会社と人の配分は持たない") {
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

LAPILLI_TEST("呼び出しは予約してから 1 回だけ送り、応答の usage で精算する") {
	Fixture f;
	f.open_budget();
	FakeApi api;
	api.answer(message("end_turn", Json::array({text_block("答え")}), Json{{"input_tokens", 1000}, {"output_tokens", 100}, {"cache_read_input_tokens", 10}}));
	ai::Caller caller(f.budget.get(), api.deps(f));
	auto request = simple();
	request.system = "決まり";
	request.images.push_back({"image/png", "QUJD"});
	const auto reply = caller.call(request);
	LAPILLI_CHECK(reply.ok());
	LAPILLI_CHECK_EQ(reply.text, std::string("答え"));
	LAPILLI_CHECK_EQ(api.requests.size(), std::size_t{1});
	const auto& sent = api.requests[0];
	LAPILLI_CHECK_EQ(sent.url, std::string("https://api.anthropic.com/v1/messages"));
	LAPILLI_CHECK_EQ(lapilli::http::header_value(sent.headers, "x-api-key").value_or(""), std::string("secret-key"));
	LAPILLI_CHECK_EQ(lapilli::http::header_value(sent.headers, "anthropic-beta").value_or(""), std::string("server-side-fallback-2026-07-01"));
	const auto body = api.sent(0);
	LAPILLI_CHECK_EQ(body.at("model").get<std::string>(), std::string("claude-sonnet-5-5"));
	LAPILLI_CHECK_EQ(body.at("system").get<std::string>(), std::string("決まり"));
	LAPILLI_CHECK_EQ(body.at("output_config").at("effort").get<std::string>(), std::string("medium"));
	LAPILLI_CHECK(!body.contains("thinking"));
	LAPILLI_CHECK(!body.contains("tools"));
	LAPILLI_CHECK_EQ(body.at("messages").at(0).at("content").at(0).at("source").at("data").get<std::string>(), std::string("QUJD"));
	const auto ledger = f.budget->ledger(std::nullopt, std::nullopt, {});
	LAPILLI_CHECK_EQ(ledger.total, std::int64_t{1});
	LAPILLI_CHECK_EQ(ledger.rows[0].at("session_id").get<std::string>(), std::string("ai:test"));
	LAPILLI_CHECK_EQ(ledger.rows[0].at("micro_usd").get<std::int64_t>(), std::int64_t{4503});
	LAPILLI_CHECK_EQ(ledger.rows[0].at("estimated").get<std::int64_t>(), std::int64_t{0});
	LAPILLI_CHECK_EQ(f.budget->usage("self").day.reserved.micro_usd, std::int64_t{0});
}

LAPILLI_TEST("鍵が無い・切・予算が無い・止めたときは呼ばず、理由を返す") {
	Fixture f;
	FakeApi api;
	auto deps = api.deps(f);
	deps.api_key = "  ";
	auto reply = ai::Caller(f.budget.get(), deps).call(simple());
	LAPILLI_CHECK(reply.outcome == ai::Outcome::NoKey);
	LAPILLI_CHECK(reply.notice().find("API キーが設定されていない") != std::string::npos);
	deps = api.deps(f);
	deps.enabled = false;
	LAPILLI_CHECK_EQ(ai::Caller(f.budget.get(), deps).call(simple()).reason, std::string("disabled"));
	LAPILLI_CHECK_EQ(ai::Caller(nullptr, api.deps(f)).call(simple()).reason, std::string("budget_unavailable"));
	ai::Caller caller(f.budget.get(), api.deps(f));
	reply = caller.call(simple());
	LAPILLI_CHECK_EQ(reply.reason, std::string("required_limit_missing"));
	LAPILLI_CHECK(reply.notice().find("上限が決まっていない") != std::string::npos);
	f.open_budget(1000);
	reply = caller.call(simple());
	LAPILLI_CHECK_EQ(reply.reason, std::string("org_tier"));
	LAPILLI_CHECK(reply.notice().find("上限に達した") != std::string::npos);
	f.open_budget();
	f.budget->put_stop(true, "");
	LAPILLI_CHECK_EQ(caller.call(simple()).reason, std::string("stopped"));
	f.budget->put_stop(false, "");
	auto unknown = api.deps(f);
	unknown.models["sonnet"] = "claude-next";
	LAPILLI_CHECK_EQ(ai::Caller(f.budget.get(), unknown).call(simple()).reason, std::string("uncountable"));
	LAPILLI_CHECK(api.requests.empty());
	LAPILLI_CHECK_EQ(f.budget->refusals(std::nullopt, {}).total, std::int64_t{4});
}

LAPILLI_TEST("失敗した呼び出しは見積もり額で確定し、鍵と宛先を記録に出さない") {
	Fixture f;
	f.open_budget();
	FakeApi api;
	api.answer(Json{{"error", Json{{"type", "rate_limit_error"}, {"message", "secret-key"}}}}, 429);
	ai::Caller caller(f.budget.get(), api.deps(f));
	auto reply = caller.call(simple());
	LAPILLI_CHECK_EQ(reply.reason, std::string("http_429:rate_limit_error"));
	reply = caller.call(simple());	//応答が無い
	LAPILLI_CHECK_EQ(reply.reason, std::string("network"));
	const auto ledger = f.budget->ledger(std::nullopt, std::nullopt, {});
	LAPILLI_CHECK_EQ(ledger.total, std::int64_t{2});
	for (const auto& row : ledger.rows) LAPILLI_CHECK_EQ(row.at("estimated").get<std::int64_t>(), std::int64_t{1});
	LAPILLI_CHECK_EQ(api.logs.size(), std::size_t{2});
	for (const auto& line : api.logs) LAPILLI_CHECK(line.find("secret") == std::string::npos);
	caller.stop();
	LAPILLI_CHECK_EQ(caller.call(simple()).reason, std::string("stopping"));
}

LAPILLI_TEST("形のある答え・途中で切れた答え・断られた答えを見分ける") {
	Fixture f;
	f.open_budget();
	FakeApi api;
	api.answer(message("end_turn", Json::array({text_block("前置き"), text_block(R"({"a":1})")})));
	api.answer(message("end_turn", Json::array({text_block("JSON ではない")})));
	api.answer(message("max_tokens", Json::array({text_block(R"({"a":1})")})));
	api.answer(message("refusal", Json::array()));
	api.answer(message("end_turn", Json::array()));
	api.answer(message("schema_enforcement_failed", Json::array()));
	ai::Caller caller(f.budget.get(), api.deps(f));
	auto request = simple();
	request.schema = Json{{"type", "object"}, {"properties", Json{{"a", Json{{"type", "integer"}}}}}, {"required", Json::array({"a"})}, {"additionalProperties", false}};
	const auto reply = caller.call(request);
	LAPILLI_CHECK(reply.ok());
	LAPILLI_CHECK_EQ(reply.json->at("a").get<int>(), 1);
	LAPILLI_CHECK_EQ(api.sent(0).at("output_config").at("format").at("type").get<std::string>(), std::string("json_schema"));
	LAPILLI_CHECK_EQ(caller.call(request).reason, std::string("invalid_json"));
	LAPILLI_CHECK_EQ(caller.call(request).reason, std::string("stop_max_tokens"));
	LAPILLI_CHECK(caller.call(request).outcome == ai::Outcome::ModelRefused);
	LAPILLI_CHECK_EQ(caller.call(request).reason, std::string("empty_answer"));
	LAPILLI_CHECK_EQ(caller.call(request).reason, std::string("stop_schema_enforcement_failed"));
}

LAPILLI_TEST("Web の道具を使うと、続きを送り直し、読んだ本文を返す") {
	Fixture f;
	f.open_budget();
	FakeApi api;
	const Json page{{"type", "web_fetch_tool_result"}, {"tool_use_id", "s1"}, {"content", Json{{"type", "web_fetch_result"}, {"url", "https://example.com/a"},
		{"content", Json{{"type", "document"}, {"title", "題"}, {"source", Json{{"type", "text"}, {"media_type", "text/plain"}, {"data", "本文"}}}}}}}};
	const Json failed{{"type", "web_fetch_tool_result"}, {"tool_use_id", "s2"}, {"content", Json{{"type", "web_fetch_tool_result_error"}, {"error_code", "url_not_accessible"}}}};
	const Json use{{"type", "server_tool_use"}, {"id", "s1"}, {"name", "web_fetch"}};
	api.answer(message("pause_turn", Json::array({use, page, failed})));
	api.answer(message("end_turn", Json::array({text_block("まとめ")}), Json{{"input_tokens", 1}, {"output_tokens", 1}, {"server_tool_use", Json{{"web_search_requests", 2}}}}));
	ai::Caller caller(f.budget.get(), api.deps(f));
	auto request = simple();
	request.web_search_uses = 2;
	request.web_fetch_uses = 3;
	request.allowed_domains = {"example.com"};
	const auto reply = caller.call(request);
	LAPILLI_CHECK(reply.ok());
	LAPILLI_CHECK_EQ(reply.pages.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(reply.pages[0].text, std::string("本文"));
	const auto tools = api.sent(0).at("tools");
	LAPILLI_CHECK_EQ(tools.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(tools.at(1).at("max_content_tokens").get<int>(), 20'000);
	LAPILLI_CHECK_EQ(tools.at(0).at("allowed_domains").at(0).get<std::string>(), std::string("example.com"));
	const auto again = api.sent(1).at("messages");
	LAPILLI_CHECK_EQ(again.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(again.at(1).at("role").get<std::string>(), std::string("assistant"));
	const auto ledger = f.budget->ledger(std::nullopt, std::nullopt, {});
	LAPILLI_CHECK_EQ(ledger.total, std::int64_t{2});
	//回数はひと続きで 1 回
	LAPILLI_CHECK_EQ(f.budget->usage("self").day.settled.turns, std::int64_t{1});
}

LAPILLI_TEST("モデルの切り替えが起きた応答は、切り替えの前の thinking を落として送り直し、見積もり額で確定する") {
	const Json content = Json::array({Json{{"type", "thinking"}, {"thinking", ""}}, Json{{"type", "server_tool_use"}, {"id", "a"}}, Json{{"type", "server_tool_use"}, {"id", "b"}},
		Json{{"type", "web_search_tool_result"}, {"tool_use_id", "a"}}, text_block("前"), Json{{"type", "fallback"}}, Json{{"type", "thinking"}, {"thinking", ""}}, text_block("後")});
	const auto kept = ai::echoable_content(content);
	std::string types;
	for (const auto& block : kept) types += block.at("type").get<std::string>() + " ";
	LAPILLI_CHECK_EQ(types, std::string("server_tool_use web_search_tool_result text fallback thinking text "));
	LAPILLI_CHECK(!ai::parse_response(message("end_turn", content)).usage.has_value());
	LAPILLI_CHECK_EQ(ai::echoable_content(Json::array({text_block("x")})).size(), std::size_t{1});
	LAPILLI_CHECK(!ai::uses_fallback("claude-haiku-5-5"));
}
