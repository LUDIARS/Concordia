// Domain: ana-engine
#include "ana/connect/genius_advice.hpp"

#include "federation/transport_policy.hpp"
#include "shared/iso_time.hpp"
#include "shared/redact.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <map>

namespace concordia::ana {

namespace {

constexpr int kCardLimit = 8;	//TS 版の k
constexpr std::size_t kMaxRefs = 5;
constexpr std::size_t kSummaryLetters = 128;	//Text の 512 byte に収まる
constexpr std::size_t kMaxBody = 4u << 20;

struct CategoryNames {
	const char* label;
	std::vector<std::string> genius;
};
CategoryNames names_of(AdviceCategory category) {
	switch (category) {
	case AdviceCategory::task: return {"タスク", {"workflow"}};
	case AdviceCategory::parttimer: return {"パートタイマー", {"workflow", "delegation"}};
	case AdviceCategory::design: return {"設計", {"impl-design"}};
	case AdviceCategory::authority: return {"権限", {"権限判断"}};
	}
	return {"タスク", {"workflow"}};
}

std::unexpected<NoAdvice> none(NoAdviceReason reason, std::string detail) { return std::unexpected(NoAdvice{reason, std::move(detail)}); }

std::string text_of(const Json& object, const char* key) {
	const auto found = object.find(key);
	return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
}

struct Card {
	std::string id;
	double score = 0;
	std::string judgment;
	bool needs_person = false;
};

//TS 版 needsHuman: /人間|権限|approval|human/i
bool names_person(const std::string& text) {
	const auto lower = lapilli::text::ascii_lower(text);
	return std::ranges::any_of(std::initializer_list<std::string_view>{"人間", "権限", "approval", "human"},
		[&lower](std::string_view word) { return lower.find(word) != std::string::npos; });
}

//TS 版 asCard。id・score・題のどれかが読めないカードは使わない
std::optional<Card> read_card(const Json& value) {
	if (!value.is_object()) return std::nullopt;
	const auto score = value.find("score");
	Card card;
	card.id = text_of(value, "id");
	const auto situation = text_of(value, "situation");
	const auto title = situation.empty() ? text_of(value, "title") : situation;
	if (!is_id(card.id) || score == value.end() || !score->is_number() || title.empty()) return std::nullopt;
	card.score = score->get<double>();
	card.judgment = text_of(value, "judgment");
	if (card.judgment.empty()) card.judgment = title;
	card.needs_person = names_person(text_of(value, "domain"));
	if (const auto tags = value.find("tags"); tags != value.end() && tags->is_array()) {
		for (const auto& tag : *tags) card.needs_person |= tag.is_string() && names_person(tag.get<std::string>());
	}
	return card;
}

std::string strip_trailing_slashes(std::string url) {
	while (url.ends_with('/')) url.pop_back();
	return url;
}

bool is_loopback_http(const std::string& text) {
	const auto url = lapilli::url::parse(text);
	return url && url->protocol == "http:" && url->username.empty() && url->password.empty()
		&& federation::is_loopback_address(url->bare_hostname());
}

} // namespace

std::string_view name_of(AdviceStance value) { return value == AdviceStance::has_precedent ? "has-precedent" : "suggests-person"; }

std::string_view name_of(NoAdviceReason value) {
	switch (value) {
	case NoAdviceReason::not_sendable: return "not-sendable";
	case NoAdviceReason::unavailable: return "unavailable";
	case NoAdviceReason::unreadable: return "unreadable";
	case NoAdviceReason::no_precedent: return "no-precedent";
	case NoAdviceReason::contradictory: return "contradictory";
	}
	return "unavailable";
}

double advice_score_min(const std::function<std::optional<std::string>(const char*)>& env) {
	const auto text = env("CONCORDIA_INQUIRY_SCORE_MIN");
	if (!text) return kAdviceScoreMin;
	double value = 0;
	const auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), value);
	const bool whole = error == std::errc() && end == text->data() + text->size();
	return whole && value >= 0 && value <= 1 ? value : kAdviceScoreMin;
}

std::optional<Json> advice_query(const AdviceQuestion& question) {
	if (!is_text(question.command) || !is_text(question.reason)) return std::nullopt;
	const auto names = names_of(question.category);
	const auto text = std::string("[") + names.label + "] " + question.command + "\n理由: " + question.reason;
	if (shared::redact_secrets(text) != text) return std::nullopt;
	return Json{{"text", text}, {"categories", names.genius}, {"k", kCardLimit}};
}

AdviceResult read_advice(const Json& response, double score_min, std::int64_t observed_at) {
	const auto list = response.is_object() ? response.find("cards") : response.end();
	if (list == response.end() || !list->is_array()) return none(NoAdviceReason::unreadable, "Genius の応答に cards がない");
	std::vector<Card> cards;
	bool any_readable = false;
	for (const auto& item : *list) {
		auto card = read_card(item);
		any_readable |= card.has_value();
		if (card && card->score >= score_min) cards.push_back(std::move(*card));
	}
	if (!list->empty() && !any_readable) return none(NoAdviceReason::unreadable, "Genius のカードを 1 件も読めない");
	if (cards.empty()) return none(NoAdviceReason::no_precedent, "採用できる近さの判断の記録がない");

	std::map<std::string, std::string> judgments;
	for (const auto& card : cards) {
		if (judgments.emplace(card.id, card.judgment).first->second != card.judgment) return none(NoAdviceReason::contradictory, "同じカードの判断が 2 通りある");
	}
	const auto for_person = std::ranges::count_if(cards, &Card::needs_person);
	if (for_person != 0 && for_person != std::ssize(cards)) return none(NoAdviceReason::contradictory, "人に回す記録とそうでない記録が混ざっている");

	std::ranges::stable_sort(cards, std::ranges::greater{}, &Card::score);
	Advice advice;
	advice.stance = for_person != 0 ? AdviceStance::suggests_person : AdviceStance::has_precedent;
	advice.summary = shared::clip_text(shared::redact_secrets(cards.front().judgment), kSummaryLetters);
	if (!is_text(advice.summary)) return none(NoAdviceReason::unreadable, "Genius の判断の文を表示できない");
	for (const auto& card : cards) {
		if (advice.basis_refs.size() < kMaxRefs && !std::ranges::contains(advice.basis_refs, card.id)) advice.basis_refs.push_back(card.id);
	}
	advice.observed_at = observed_at;
	return advice;
}

GeniusAdvisor::GeniusAdvisor(GeniusDeps deps) : deps_(std::move(deps)) {
	if (!deps_.fetch) deps_.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
	if (!deps_.now_ms) deps_.now_ms = shared::now_ms;
	if (!deps_.steady_ms) {
		deps_.steady_ms = [] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
	}
}

lapilli::http::ClientResponse GeniusAdvisor::send(const std::string& method, const std::string& url, std::string body, std::int64_t deadline) const {
	const std::chrono::milliseconds remaining(deadline - deps_.steady_ms());
	//lapilli の timeout は 0 以下が「無制限」なので、使い切った持ち時間はここで止める
	if (remaining.count() <= 0) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::timeout, "genius budget is spent");
	lapilli::http::ClientRequest request;
	request.method = method;
	request.url = url;
	if (!body.empty()) request.headers.emplace_back("content-type", "application/json");
	request.body = std::move(body);
	request.redirect = lapilli::http::RedirectMode::error;	//質問の文を別の宛先へ渡さない
	request.connect_timeout = remaining;
	request.timeout = remaining;
	request.max_body = kMaxBody;
	request.user_agent = "concordia";
	return deps_.fetch(request);
}

std::optional<std::string> GeniusAdvisor::resolve_url(std::int64_t deadline) const {
	const auto remaining = [this, deadline] { return std::max<std::int64_t>(1, deadline - deps_.steady_ms()); };
	const auto response = deps_.excubitor->send("GET", "/api/v1/services/genius", std::nullopt, "concordia", remaining());
	const auto service = response.ok() ? lapilli::json::try_parse(response.body) : std::nullopt;
	if (!service || !service->is_object()) return std::nullopt;
	const Json provides = service->value("catalog_snapshot", Json::object()).value("provides", Json::object());
	auto url = lapilli::text::js_trim(text_of(provides, "GENIUS_URL"));
	if (url.find("${") != std::string::npos) url = lapilli::text::js_trim(deps_.excubitor->topology_value("GENIUS_URL", remaining()).value_or(""));
	if (!is_loopback_http(url)) return std::nullopt;
	return strip_trailing_slashes(url);
}

AdviceResult GeniusAdvisor::ask(const AdviceQuestion& question) const {
	const auto query = advice_query(question);
	if (!query) return none(NoAdviceReason::not_sendable, "Genius に送れない文 (形が違うか、秘密らしい文字列を含む)");
	if (deps_.search) {
		const auto found = deps_.search(*query, kGeniusSearchBudgetMs);
		return found ? read_advice(*found, deps_.score_min, deps_.now_ms()) : none(NoAdviceReason::unavailable, found.error());
	}
	if (deps_.excubitor == nullptr) return none(NoAdviceReason::unavailable, "Excubitor が設定されていない");
	try {
		const auto deadline = deps_.steady_ms() + kGeniusDiscoveryBudgetMs;
		const auto url = resolve_url(deadline);
		if (!url) return none(NoAdviceReason::unavailable, "Genius の接続先が宣言されていない");
		if (!send("GET", *url + "/healthz", {}, deadline).ok()) return none(NoAdviceReason::unavailable, "Genius が稼働していない");
		const auto response = send("POST", *url + "/api/clone/query", lapilli::json::stringify(*query), deps_.steady_ms() + kGeniusSearchBudgetMs);
		if (!response.ok()) return none(NoAdviceReason::unavailable, "Genius が照会を断った (" + std::to_string(response.status) + ")");
		const auto body = lapilli::json::try_parse(response.body);
		if (!body) return none(NoAdviceReason::unreadable, "Genius の応答が JSON でない");
		return read_advice(*body, deps_.score_min, deps_.now_ms());
	} catch (const std::exception&) {
		//例外の文は接続先や応答の断片を含みうるので載せない
		return none(NoAdviceReason::unavailable, "Genius に繋がらない");
	}
}

} // namespace concordia::ana
