// Domain: org-key-budget
// @spec 管制の考える仕事を、環境の Nexus に委託する (C++ 版) / 2. 台帳
#include "ai/work_budget.hpp"

namespace concordia::ai {

namespace {

constexpr const char* kVendor = "anthropic";

//Nexus が返す使用量 (Messages API と同じ名前)
Usage usage_of(const Json& value) {
	const auto count = [&](const char* key) {
		const auto found = value.find(key);
		return found == value.end() ? std::int64_t{0} : found->get<std::int64_t>();
	};
	Usage out;
	out.input = count("input_tokens");
	out.output = count("output_tokens");
	out.cache_read = count("cache_read_input_tokens");
	//どちらの長さで残したかは返らないので、高い方で数える
	out.cache_write_1h = count("cache_creation_input_tokens");
	out.web_search = count("web_search_requests");
	out.web_fetch = count("web_fetch_requests");
	return out;
}

} // namespace

std::map<std::string, std::string> default_models() {
	return {{"opus", "claude-opus-5-5"}, {"sonnet", "claude-sonnet-5-5"}, {"haiku", "claude-haiku-5-5"}, {"fable", "claude-fable-5-2"}};
}

std::optional<std::string> WorkBudget::refusal() { return store_.refusal(kVendor); }

Json WorkBudget::estimate(const thinking::Work& work) const {
	const auto model = models_.find(work.role);
	if (model == models_.end()) return nullptr;
	CallEstimate call;
	call.input_tokens = text_tokens_upper_bound(work.prompt) + (work.schema ? text_tokens_upper_bound(lapilli::json::stringify(*work.schema)) : 0) + static_cast<std::int64_t>(work.images.size()) * kImageTokens;
	call.max_output_tokens = work.max_tokens;
	call.web_search_uses = work.web_search_uses;
	call.web_fetch_uses = work.web_fetch_uses;
	call.web_fetch_max_tokens = work.web_fetch_max_tokens;
	const auto amount = estimate_call(org_key_price(kVendor, model->second), call);
	return Json{{"model", model->second}, {"micro_usd", amount ? Json(amount->micro_usd) : Json(nullptr)}};
}

thinking::Hold WorkBudget::reserve(const std::string& feature, const Json& estimate, std::int64_t ttl_ms) {
	const bool counted = estimate.is_object() && estimate.at("micro_usd").is_number_integer();
	const auto model = estimate.is_object() ? estimate.at("model").get<std::string>() : std::string("unknown");
	const auto out = store_.reserve(kVendor, model, feature, counted ? std::optional(Amount{estimate.at("micro_usd").get<std::int64_t>(), 1}) : std::nullopt, ttl_ms);
	return {out.id, out.reason};
}

void WorkBudget::settle(const std::string& id, const std::string& model, const Json& usage) { store_.settle(id, model, usage.is_object() ? std::optional(usage_of(usage)) : std::nullopt); }

} // namespace concordia::ai
