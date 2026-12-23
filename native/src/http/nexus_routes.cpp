#include "http/nexus_routes.hpp"

#include "federation/transport_policy.hpp"
#include "http/zod_check.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <charconv>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRoot = "/v1/nexus";
constexpr std::string_view kObservations = "/v1/nexus/observations";
constexpr std::string_view kCards = "/v1/nexus/cards";
constexpr std::string_view kUsage = "/v1/nexus/usage";
constexpr std::string_view kAnswers = "/v1/nexus/answers";
constexpr std::string_view kAnswersAck = "/v1/nexus/answers/ack";
constexpr std::string_view kCardsRoot = "/v1/control/cards/";
constexpr std::string_view kAnswerSuffix = "/answer";
constexpr std::size_t kAckBodyLimit = 16 * 1024;

ServerResponse json(int status, const Json& body) {
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return json(status, body);
}

ServerResponse invalid(const std::string& detail) {
	Json body = Json::object();
	body["error"] = "invalid_body";
	body["detail"] = detail;
	return json(400, body);
}

//拠点のトークンで名乗った Nexus の拠点 ID。断るなら応答
struct Caller {
	std::optional<std::string> site_id;
	std::optional<ServerResponse> rejection;
};

Caller authenticate(const NexusRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (context.public_side) return {std::nullopt, error(403, "not_public")};
	if (!federation::is_allowed_federation_remote(request.remote_address)) return {std::nullopt, error(403, "remote_not_allowed")};
	if (!deps.sites) return {std::nullopt, error(503, "nexus_unavailable")};
	const auto site = request.header(kNexusSiteHeader);
	const auto authorization = request.header("authorization");
	if (!site || !authorization) return {std::nullopt, error(401, "unauthorized")};
	const std::string site_id = lapilli::text::js_trim(*site);
	const std::string auth = lapilli::text::js_trim(*authorization);
	constexpr std::string_view kBearer = "Bearer ";
	if (auth.size() <= kBearer.size() || auth.compare(0, kBearer.size(), kBearer) != 0) return {std::nullopt, error(401, "unauthorized")};
	if (!deps.sites->verify_token(site_id, std::string_view(auth).substr(kBearer.size()))) return {std::nullopt, error(401, "unauthorized")};
	return {site_id, std::nullopt};
}

template <class T>
Json nullable(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

Json observation_json(const nexus::ObservationStore::Entry& entry, std::int64_t now) {
	const auto& o = entry.observation;
	Json out = Json::object();
	out["nativeSessionId"] = o.native_session_id;
	out["provider"] = o.provider;
	out["environment"] = o.environment;
	out["state"] = o.state;
	out["revision"] = o.revision;
	out["observedAt"] = o.observed_at;
	out["lictor"] = o.lictor;
	out["projectKey"] = nullable(o.project_key);
	out["taskKeys"] = o.task_keys;
	out["prUrl"] = nullable(o.pr_url);
	out["receivedAt"] = shared::format_iso_ms(entry.received_at_ms);
	out["stale"] = now - entry.received_at_ms > nexus::kStaleAfterMs;
	return out;
}

ServerResponse view(const NexusRouteDeps& deps, const RequestContext& context) {
	if (!deps.observations) return error(503, "nexus_unavailable");
	const auto now = deps.now_ms();
	Json sites = Json::array();
	for (const auto& site : deps.observations->view(now)) {
		const std::string owner = nexus::owner_for(deps.owners, site.site_id);
		if (!hub::can_see(context.viewer, owner)) continue;
		Json observations = Json::array();
		for (const auto& entry : site.entries) observations.push_back(observation_json(entry, now));
		Json item = Json::object();
		item["site_id"] = site.site_id;
		item["observations"] = std::move(observations);
		sites.push_back(std::move(item));
	}
	Json body = Json::object();
	body["sites"] = std::move(sites);
	return json(200, body);
}

ServerResponse receive_observations(const NexusRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	if (!deps.observations) return error(503, "nexus_unavailable");
	const auto parsed = nexus::parse_observation_report(request.body);
	if (!parsed.value) return invalid(parsed.error);
	const auto result = deps.observations->apply(site_id, *parsed.value, deps.now_ms());
	Json body = Json::object();
	body["ok"] = true;
	body["accepted"] = result.accepted;
	body["ignored"] = result.ignored;
	body["removed"] = result.removed;
	return json(200, body);
}

ServerResponse receive_cards(const NexusRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	if (!deps.cards) return error(503, "cards_unavailable");
	const auto parsed = nexus::parse_card_report(request.body);
	if (!parsed.value) return invalid(parsed.error);
	const auto result = nexus::sync_cards(*deps.cards, site_id, nexus::owner_for(deps.owners, site_id), *parsed.value, deps.now_ms(), deps.new_id);
	Json body = Json::object();
	body["ok"] = true;
	body["opened"] = result.opened;
	body["refreshed"] = result.refreshed;
	body["closed"] = result.closed;
	return json(200, body);
}

ServerResponse receive_usage(const NexusRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	if (!deps.usage_write_enabled) return error(503, "nexus_usage_disabled");
	if (!deps.usage.store) return error(503, "nexus_usage_unavailable");
	const auto parsed = nexus::parse_usage_report(request.body, deps.now_ms());
	if (!parsed.value) return invalid(parsed.error);
	const auto result = deps.usage.store->apply(site_id, *parsed.value, deps.now_ms());
	Json body = Json::object();
	body["ok"] = true;
	body["accepted"] = result.accepted;
	body["ignored"] = result.ignored;
	return json(200, body);
}

//?unit=day|week (既定 day)、days は今日を含む日数 1..366 (既定は日 7・週 28)。週のときは、頭を月曜へ広げる
ServerResponse view_usage(const NexusRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	if (!deps.usage.store) return error(503, "nexus_usage_unavailable");
	const auto query = lapilli::url::parse_query(request.query);
	const auto unit = lapilli::url::query_get(query, "unit").value_or("day");
	if (unit != "day" && unit != "week") return error(400, "invalid_unit");
	nexus::UsageQuery wanted;
	wanted.weekly = unit == "week";
	std::int64_t days = wanted.weekly ? 28 : 7;
	if (const auto raw = lapilli::url::query_get(query, "days")) {
		const auto parsed = std::from_chars(raw->data(), raw->data() + raw->size(), days);
		if (parsed.ec != std::errc() || parsed.ptr != raw->data() + raw->size() || days < 1 || days > 366) return error(400, "invalid_days");
	}
	wanted.to_day = nexus::jst_day(deps.usage.now_ms());
	wanted.from_day = wanted.to_day - days + 1;
	if (wanted.weekly) wanted.from_day = nexus::jst_week_start(wanted.from_day);
	auto response = json(200, nexus::usage_summary_json(deps.usage, context.viewer, wanted));
	lapilli::http::set_header(response.headers, "cache-control", "private, no-store");
	return response;
}

ServerResponse pending_answers(const NexusRouteDeps& deps, const std::string& site_id) {
	if (!deps.answers) return error(503, "answers_unavailable");
	Json answers = Json::array();
	for (const auto& a : deps.answers->pending(site_id)) {
		Json item = Json::object();
		item["answerId"] = a.answer_id;
		item["cardId"] = a.nexus_card_id;
		item["answer"] = a.answer;
		item["answeredBy"] = a.answered_by;
		item["answeredAt"] = shared::format_iso_ms(a.answered_at);
		answers.push_back(std::move(item));
	}
	Json body = Json::object();
	body["schemaVersion"] = 1;
	body["answers"] = std::move(answers);
	return json(200, body);
}

ServerResponse ack_answers(const NexusRouteDeps& deps, const ServerRequest& request, const std::string& site_id) {
	if (!deps.answers) return error(503, "answers_unavailable");
	if (request.body.size() > kAckBodyLimit) return invalid("body: too large");
	const auto parsed = lapilli::json::try_parse(request.body);
	if (!parsed || !parsed->is_object()) return invalid("body: expected object");
	for (const auto& [key, value] : parsed->items()) {
		(void)value;
		if (key != "answerIds") return invalid("body." + key + ": unknown key");
	}
	const auto ids = parsed->find("answerIds");
	if (ids == parsed->end()) return invalid("body.answerIds: required");
	if (!ids->is_array()) return invalid("body.answerIds: expected array");
	if (ids->size() > nexus::kAnswerBatch) return invalid("body.answerIds: at most " + std::to_string(nexus::kAnswerBatch) + " items");
	std::vector<std::string> list;
	for (std::size_t i = 0; i < ids->size(); ++i) {
		const auto& id = (*ids)[i];
		if (!id.is_string() || id.get<std::string>().empty() || id.get<std::string>().size() > 100) {
			return invalid("body.answerIds." + std::to_string(i) + ": expected id");
		}
		list.push_back(id.get<std::string>());
	}
	Json body = Json::object();
	body["ok"] = true;
	body["acked"] = deps.answers->ack(site_id, list, deps.now_ms());
	return json(200, body);
}

bool is_json_request(const ServerRequest& request) {
	const auto type = request.header("content-type");
	if (!type) return false;
	std::string lower;
	for (const char c : *type) lower.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
	const std::string trimmed = lapilli::text::js_trim(lower);
	return trimmed == "application/json" || trimmed.rfind("application/json;", 0) == 0;
}

} // namespace

std::optional<ServerResponse> handle_card_answer(const NexusRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (path.rfind(kCardsRoot, 0) != 0 || path.size() <= kCardsRoot.size() + kAnswerSuffix.size()) return std::nullopt;
	if (path.substr(path.size() - kAnswerSuffix.size()) != kAnswerSuffix) return std::nullopt;
	const std::string card_id(path.substr(kCardsRoot.size(), path.size() - kCardsRoot.size() - kAnswerSuffix.size()));
	if (card_id.find('/') != std::string::npos) return std::nullopt;
	if (request.method != "POST") return error(405, "method_not_allowed");
	if (!deps.cards || !deps.answers) return error(503, "answers_unavailable");
	//Cookie だけで送れるフォームからの書き込みを受けない (SameSite=Lax に重ねる)
	if (!is_json_request(request)) return error(415, "unsupported_media_type");
	const auto parsed = lapilli::json::try_parse(request.body);
	if (!parsed || !parsed->is_object()) return invalid("body: expected object");
	for (const auto& [key, value] : parsed->items()) {
		(void)value;
		if (key != "answer") return invalid("body." + key + ": unknown key");
	}
	const auto answer_it = parsed->find("answer");
	if (answer_it == parsed->end() || !answer_it->is_string()) return invalid("body.answer: expected string");
	const std::string answer = lapilli::text::js_trim(answer_it->get<std::string>());
	if (answer.empty()) return invalid("body.answer: required");
	if (zod::js_length(answer) > nexus::kAnswerMaxChars) {
		return invalid("body.answer: at most " + std::to_string(nexus::kAnswerMaxChars) + " characters");
	}
	const auto card = deps.cards->find(card_id);
	if (!card) return error(404, "card_not_found");
	if (card->source_kind.rfind(nexus::kCardSourcePrefix, 0) != 0) return error(409, "not_nexus_card");
	if (card->state != control_cards::CardState::open) return error(409, "card_not_open");
	//持ち主本人だけ (nexus-split §6)。管理者でも持ち主でなければ答えない。対応の無い拠点のカードには誰も答えられない
	const bool owner = context.viewer.user_id && card->owner_user_id && *context.viewer.user_id == *card->owner_user_id &&
		card->owner_user_id->rfind(nexus::kUnmappedOwnerPrefix, 0) != 0;
	if (!owner) return error(403, "owner_only");
	const std::string site_id = card->source_kind.substr(nexus::kCardSourcePrefix.size());
	const auto put = deps.answers->put(card->id, site_id, card->source_key, answer, *context.viewer.user_id, deps.now_ms(), deps.new_id);
	Json body = Json::object();
	body["ok"] = true;
	body["answer_id"] = put.answer_id;
	body["answered_at"] = shared::format_iso_ms(put.answered_at);
	return json(201, body);
}

std::optional<ServerResponse> handle_nexus(const NexusRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const std::string_view path = request.path;
	if (path != kRoot && path.rfind(std::string(kRoot) + "/", 0) != 0) return std::nullopt;
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (path == kObservations && read) return view(deps, context);
	if (path == kUsage && read) return view_usage(deps, request, context);
	const bool post_path = path == kObservations || path == kCards || path == kAnswersAck || path == kUsage;
	if ((post_path && request.method == "POST") || (path == kAnswers && read)) {
		auto caller = authenticate(deps, request, context);
		if (caller.rejection) return std::move(*caller.rejection);
		if (path == kAnswers) return pending_answers(deps, *caller.site_id);
		if (path == kUsage) return receive_usage(deps, request, *caller.site_id);
		if (path == kAnswersAck) return ack_answers(deps, request, *caller.site_id);
		return path == kObservations ? receive_observations(deps, request, *caller.site_id) : receive_cards(deps, request, *caller.site_id);
	}
	if (post_path || path == kAnswers) return error(405, "method_not_allowed");
	return error(404, "not_found");
}

} // namespace concordia::http
