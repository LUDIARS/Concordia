// Domain: delegated-thinking
#include "thinking/package.hpp"

#include "org/store.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>
#include <utility>

namespace concordia::thinking {

namespace {

constexpr std::size_t kMaxModel = 100;
constexpr std::size_t kMaxReason = 60;
constexpr std::size_t kMaxPages = 40;

struct Named {
	Outcome outcome;
	const char* name;
};
//環境が言ってよい結果
constexpr std::array kOutcomes = {Named{Outcome::Answered, "answered"}, Named{Outcome::ModelRefused, "refused"}, Named{Outcome::Unavailable, "unavailable"}, Named{Outcome::Failed, "failed"}};

//管制が付ける結果。環境は言えない
constexpr Named kBudget{Outcome::BudgetRefused, "budget"};

const char* name_of(Outcome outcome) {
	if (outcome == kBudget.outcome) return kBudget.name;
	const auto named = std::find_if(kOutcomes.begin(), kOutcomes.end(), [outcome](const Named& item) { return item.outcome == outcome; });
	if (named == kOutcomes.end()) throw std::logic_error("thinking ledger: outcome is not one a worker can report");
	return named->name;
}

std::string text(const Json& value, const char* key) { return org::text_of(value, key).value_or(""); }

//記録とログに残す符号。文は中身を含みうるので受けない
std::string plain_reason(const std::string& value) {
	const bool plain = !value.empty() && value.size() <= kMaxReason && std::all_of(value.begin(), value.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ':'; });
	return plain ? value : "unspecified";
}

//版の決まらない別名 (sonnet・latest など) は、何が答えたかの記録にならない
bool exact_model(const std::string& value) {
	const auto shaped = [](unsigned char c) { return std::isalnum(c) != 0 || c == '-' || c == '.' || c == '_' || c == '/' || c == ':'; };
	return !value.empty() && value.size() <= kMaxModel && std::all_of(value.begin(), value.end(), shaped) && !value.ends_with("latest") && std::any_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

bool counts(const Json& usage) {
	if (usage.is_null()) return true;
	return usage.is_object() && usage.size() <= 12 && usage.contains("input_tokens") && usage.contains("output_tokens") &&
		std::all_of(usage.begin(), usage.end(), [](const Json& count) { return count.is_number_integer() && count >= 0; });
}

std::optional<std::vector<FetchedPage>> pages_of(const Json& body) {
	std::vector<FetchedPage> out;
	const auto rows = body.find("pages");
	if (rows == body.end() || rows->is_null()) return out;
	if (!rows->is_array() || rows->size() > kMaxPages) return std::nullopt;
	for (const auto& row : *rows) {
		if (!row.is_object() || text(row, "url").empty()) return std::nullopt;
		out.push_back({text(row, "url"), text(row, "title"), text(row, "text")});
	}
	return out;
}

} // namespace

std::string pack(const Work& work) {
	Json images = Json::array();
	for (const auto& image : work.images) images.push_back(Json{{"mediaType", image.media_type}, {"base64", image.base64}});
	return lapilli::json::stringify(Json{{"contract", kContract}, {"role", work.role}, {"prompt", work.prompt}, {"images", std::move(images)}, {"schema", work.schema.value_or(Json(nullptr))}, {"effort", work.effort},
		{"maxTokens", work.max_tokens}, {"timeoutMs", work.timeout_ms}, {"webSearchUses", work.web_search_uses}, {"webFetchUses", work.web_fetch_uses}, {"webFetchMaxTokens", work.web_fetch_max_tokens}});
}

std::string pack(const ReadWork& work) { return lapilli::json::stringify(Json{{"contract", kContract}, {"read", work.kind}, {"params", work.params}, {"timeoutMs", work.timeout_ms}}); }

std::variant<Verdict, std::string> read_verdict(const Json& body, bool structured, bool reading) {
	if (!body.is_object()) return std::string("invalid_body");
	const auto named = std::find_if(kOutcomes.begin(), kOutcomes.end(), [name = text(body, "outcome")](const Named& item) { return name == item.name; });
	if (named == kOutcomes.end()) return std::string("invalid_outcome");
	Verdict out;
	out.usage = body.value("usage", Json(nullptr));
	if (!counts(out.usage)) return std::string("invalid_usage");
	auto pages = pages_of(body);
	if (!pages) return std::string("invalid_pages");
	auto& reply = out.reply;
	reply.outcome = named->outcome;
	reply.model = text(body, "model");
	//始められなかった仕事には、モデルが無いことがある
	if ((reply.outcome == Outcome::Answered && !reading) || !reply.model.empty()) {
		if (!exact_model(reply.model)) return std::string("invalid_model");
	}
	if (reply.outcome != Outcome::Answered) {
		reply.reason = plain_reason(text(body, "reason"));
		return out;
	}
	reply.pages = std::move(*pages);
	reply.text = lapilli::text::js_trim(text(body, "text"));
	if (reply.text.empty()) reply.reason = "empty_answer";
	else if (structured && !(reply.json = lapilli::json::try_parse(reply.text))) reply.reason = "invalid_json";
	if (!reply.reason.empty()) {
		reply.outcome = Outcome::Failed;
		reply.text.clear();
	}
	return out;
}

Json reply_json(const Reply& reply) {
	Json pages = Json::array();
	for (const auto& page : reply.pages) pages.push_back(Json{{"url", page.url}, {"title", page.title}, {"text", page.text}});
	return Json{{"outcome", name_of(reply.outcome)}, {"text", reply.text}, {"structured", reply.json.has_value()}, {"pages", std::move(pages)}, {"model", reply.model}, {"reason", reply.reason}};
}

Reply reply_of(const Json& value) {
	Reply out;
	const auto name = text(value, "outcome");
	const auto named = std::find_if(kOutcomes.begin(), kOutcomes.end(), [&name](const Named& item) { return name == item.name; });
	if (named == kOutcomes.end() && name != kBudget.name) throw std::runtime_error("thinking ledger: unknown outcome");
	out.outcome = named == kOutcomes.end() ? kBudget.outcome : named->outcome;
	out.text = text(value, "text");
	if (value.at("structured") == true) out.json = lapilli::json::try_parse(out.text);
	for (const auto& row : value.at("pages")) out.pages.push_back({text(row, "url"), text(row, "title"), text(row, "text")});
	out.model = text(value, "model");
	out.reason = text(value, "reason");
	return out;
}

} // namespace concordia::thinking
