// Domain: org-key-budget
// @spec 組織キー予算 — 組織名義の API キーの使用量を人ごとに配分する / 6. 判定の場所と順番 / 6.2 API を呼ぶたび (予約と精算)
#include "ai/caller.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <utility>

namespace concordia::ai {
namespace {

constexpr const char* kUrl = "https://api.anthropic.com/v1/messages";
constexpr const char* kVersion = "2023-06-01";
constexpr const char* kFallbackBeta = "server-side-fallback-2026-07-01";
constexpr int kMaxRequests = 8;	//pause_turn の送り直しを含む
constexpr std::int64_t kReservationMs = 30 * 60'000;	//精算できなかった予約を台帳へ移すまで

Reply failed(Outcome outcome, std::string reason) {
	Reply out;
	out.outcome = outcome;
	out.reason = std::move(reason);
	return out;
}

//応答の誤りの種類だけを取り出す。本文は残さない
std::string http_reason(const lapilli::http::ClientResponse& response) {
	auto reason = "http_" + std::to_string(response.status);
	const auto body = lapilli::json::try_parse(response.body);
	if (!body || !body->is_object() || !body->contains("error") || !body->at("error").is_object()) return reason;
	const auto type = body->at("error").value("type", Json());
	if (!type.is_string()) return reason;
	const auto name = type.get<std::string>();
	const bool plain = !name.empty() && name.size() <= 60 && std::all_of(name.begin(), name.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; });
	return plain ? reason + ":" + name : reason;
}

ToolResult run_tool(const Request& request, const ToolCall& call) {
	const bool known = std::any_of(request.tools.begin(), request.tools.end(), [&](const Tool& tool) { return tool.name == call.name; });
	if (!known || !request.run_tool) return {"この名前の道具はありません。", true};
	if (!call.input.is_object()) return {"道具の入力は JSON の object で書いてください。", true};
	try {
		return request.run_tool(call);
	} catch (const std::exception&) {
		return {"道具を動かせませんでした。", true};	//理由の文は中身を含みうるので渡さない
	}
}

} // namespace

std::string Reply::notice() const {
	switch (outcome) {
		case Outcome::Answered: return {};
		case Outcome::NoKey:
			if (reason == "disabled") return "AI の呼び出しが切られているため、AI の処理は使えません (CONCORDIA_AI)。";
			return "組織の API キーが設定されていないため、AI の処理は使えません。";
		case Outcome::BudgetRefused:
			if (reason == "stopped") return "AI の停止スイッチが入っているため、AI の処理を行いませんでした。";
			if (reason == "required_limit_missing") return "AI の予算の上限が決まっていないため、AI の処理を行いませんでした。管理者が WebUI の組織キー予算で決めると使えます。";
			if (reason == "uncountable") return "費用を確かめられないモデルのため、AI の処理を行いませんでした。";
			if (reason == "budget_unavailable") return "AI の予算の記録を使えないため、AI の処理を行いませんでした。";
			return "AI の予算の上限に達したため、AI の処理を行いませんでした。管理者は WebUI の組織キー予算で確かめてください。";
		case Outcome::ModelRefused: return "AI がこの内容を扱えないと答えたため、処理を行いませんでした。";
		case Outcome::Failed: return "AI の応答を受け取れませんでした。時間をおいてもう一度お試しください。";
	}
	return {};
}

std::map<std::string, std::string> default_models() {
	return {{"opus", "claude-opus-5-5"}, {"sonnet", "claude-sonnet-5-5"}, {"haiku", "claude-haiku-5-5"}, {"fable", "claude-fable-5-2"}};
}

std::optional<std::string> Caller::unavailable() const {
	if (!deps_.enabled) return "disabled";
	if (!deps_.api_key || lapilli::text::js_trim(*deps_.api_key).empty()) return "no_key";
	if (!budget_) return "budget_unavailable";
	return std::nullopt;
}

std::optional<Reply> Caller::blocked() const {
	if (const auto reason = unavailable()) return failed(*reason == "budget_unavailable" ? Outcome::BudgetRefused : Outcome::NoKey, *reason);
	if (budget_->stop_switch().at("stopped") == true) return failed(Outcome::BudgetRefused, "stopped");
	const auto org = budget_->org("anthropic");
	if (!org || !org->month.micro_usd) return failed(Outcome::BudgetRefused, "required_limit_missing");
	const auto full = [&](const std::string& tier, const Limit& day, const Limit& month) {
		const auto used = budget_->usage(tier);
		const auto over = [](const PeriodUsage& period, const Limit& limit) {
			return !fits_within({period.settled.micro_usd + period.reserved.micro_usd, period.settled.turns + period.reserved.turns}, {1, 1}, limit);
		};
		return over(used.day, day) || over(used.month, month);
	};
	if (full("org:anthropic", org->day, org->month)) return failed(Outcome::BudgetRefused, "org_tier");
	const auto self = budget_->self().value_or(SelfLimits{});
	if (full("self", self.day, self.month)) return failed(Outcome::BudgetRefused, "self_tier");
	return std::nullopt;
}

std::optional<Json> Caller::run_tools(const Request& request, const std::vector<ToolCall>& calls, std::int64_t deadline, int& asked, std::string& stopped) const {
	Json results = Json::array();
	for (const auto& call : calls) {
		if (stopping_) stopped = "stopping";
		else if (request.cancelled && request.cancelled()) stopped = "cancelled";
		else if (deps_.now_ms() >= deadline) stopped = "timeout";
		if (!stopped.empty()) return std::nullopt;
		const bool over = ++asked > request.max_tool_calls;
		const auto result = over ? ToolResult{"道具を使える回数の上限に達しました。もう道具は使えません。ここまでに分かったことで答えてください。", true} : run_tool(request, call);
		Json block{{"type", "tool_result"}, {"tool_use_id", call.id}, {"content", result.text}};
		if (result.is_error) block["is_error"] = true;
		results.push_back(std::move(block));
	}
	return Json{{"role", "user"}, {"content", std::move(results)}};
}

Reply Caller::call(const Request& request) {
	if (const auto reason = unavailable()) return failed(*reason == "budget_unavailable" ? Outcome::BudgetRefused : Outcome::NoKey, *reason);
	const auto found = deps_.models.find(request.role);
	if (found == deps_.models.end()) return failed(Outcome::Failed, "unknown_role");
	const auto& model = found->second;
	const auto deadline = deps_.now_ms() + request.timeout_ms;
	const auto log = [&](const std::string& text) {
		if (deps_.log) deps_.log("ai: " + request.feature + ": " + text);
	};
	auto messages = first_messages(request);
	std::vector<FetchedPage> pages;
	int asked_tools = 0;	//動かさずに断った分も数える
	const int max_requests = kMaxRequests + (request.tools.empty() ? 0 : request.max_tool_calls);
	for (int i = 0; i < max_requests; ++i) {
		const auto left = deadline - deps_.now_ms();
		if (stopping_) return failed(Outcome::Failed, "stopping");
		if (request.cancelled && request.cancelled()) return failed(Outcome::Failed, "cancelled");
		if (left <= 0) return failed(Outcome::Failed, "timeout");
		const auto body = request_body(request, model, messages);
		//切り替え先はモデルを名指しできないので、単価は頼んだモデルで見積もる。切り替えが起きたら見積もり額で確定する
		const auto estimate = estimate_call(org_key_price("anthropic", model), estimate_of(request, body, i == 0));
		const auto reservation = budget_->reserve("anthropic", model, request.feature, estimate, std::max<std::int64_t>(kReservationMs, request.timeout_ms + 5 * 60'000));
		if (!reservation.ok()) {
			log("予算で止めました (" + reservation.reason + ")");
			return failed(Outcome::BudgetRefused, reservation.reason);
		}
		lapilli::http::ClientRequest http;
		http.method = "POST";
		http.url = kUrl;
		http.headers = {{"content-type", "application/json"}, {"x-api-key", lapilli::text::js_trim(*deps_.api_key)}, {"anthropic-version", kVersion}};
		if (uses_fallback(model)) http.headers.emplace_back("anthropic-beta", kFallbackBeta);
		http.body = lapilli::json::stringify(body);
		http.redirect = lapilli::http::RedirectMode::error;
		http.timeout = std::chrono::milliseconds(left);
		http.max_body = 32u << 20;
		http.cancel = &stopping_;
		std::optional<lapilli::http::ClientResponse> response;
		try {
			response = deps_.fetch(http);
		} catch (const std::exception&) {
			//理由の文は宛先などを含みうるので残さない
		}
		if (!response || !response->ok()) {
			budget_->settle(reservation.id, model, std::nullopt);
			const auto reason = response ? http_reason(*response) : std::string(stopping_ ? "stopping" : "network");
			log("失敗しました (" + reason + ")");
			return failed(Outcome::Failed, reason);
		}
		const auto parsed_body = lapilli::json::try_parse(response->body);
		auto answer = parse_response(parsed_body.value_or(Json()));
		if (answer.model.empty()) answer.model = model;
		budget_->settle(reservation.id, answer.model, answer.usage);
		for (auto& page : answer.pages) pages.push_back(std::move(page));
		if (answer.stop_reason == "pause_turn") {
			messages.push_back(Json{{"role", "assistant"}, {"content", echoable_content(answer.content)}});
			continue;
		}
		if (answer.stop_reason == "tool_use" && !request.tools.empty()) {
			auto echoed = echoable_content(answer.content);
			const auto calls = tool_calls_of(echoed);
			//回数の上限を知らせた後も道具を呼ぶなら、そこで終える
			std::string stopped = calls.empty() ? "tool_use_without_call" : asked_tools > request.max_tool_calls ? "tool_limit" : "";
			auto results = stopped.empty() ? run_tools(request, calls, deadline, asked_tools, stopped) : std::nullopt;
			if (!results) {
				log("途中で止めました (" + stopped + ")");
				return failed(Outcome::Failed, stopped);
			}
			messages.push_back(Json{{"role", "assistant"}, {"content", std::move(echoed)}});
			messages.push_back(std::move(*results));
			continue;
		}
		Reply out;
		out.model = answer.model;
		out.pages = std::move(pages);
		if (answer.stop_reason == "refusal") {
			out.outcome = Outcome::ModelRefused;
			out.reason = "refusal";
			log("モデルが断りました");
			return out;
		}
		out.text = lapilli::text::js_trim(answer.text);
		//途中で切れた答えは使わない (形のある答えなら壊れていて、文なら続きが無い)
		if (answer.stop_reason != "end_turn" && answer.stop_reason != "stop_sequence") out.reason = "stop_" + (answer.stop_reason.empty() ? std::string("unknown") : answer.stop_reason);
		else if (out.text.empty()) out.reason = "empty_answer";
		else if (request.schema && !(out.json = lapilli::json::try_parse(out.text))) out.reason = "invalid_json";
		if (!out.reason.empty()) {
			log("使えない応答でした (" + out.reason + ")");
			return out;
		}
		out.outcome = Outcome::Answered;
		return out;
	}
	return failed(Outcome::Failed, "too_many_requests");
}

} // namespace concordia::ai
