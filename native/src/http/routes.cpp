#include "http/routes.hpp"

#include "app/health.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <exception>

namespace concordia::http {

using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

ServerResponse error(int status, const char* code) {
	Json body = Json::object();
	body["error"] = code;
	return ServerResponse::json(status, lapilli::json::stringify(body));
}

constexpr std::size_t kNotifyBodyLimit = 1024;
constexpr std::int64_t kCardListLimit = 100;

//クエリの 1 つの値 (英数字だけを想定。% の読み替えはしない)
std::optional<std::string> query_value(const std::string& query, std::string_view name) {
	std::size_t at = 0;
	while (at <= query.size()) {
		const std::size_t end = std::min(query.find('&', at), query.size());
		const std::string_view part(query.data() + at, end - at);
		const std::size_t eq = part.find('=');
		if (part.substr(0, eq) == name) return std::string(eq == std::string_view::npos ? std::string_view() : part.substr(eq + 1));
		at = end + 1;
	}
	return std::nullopt;
}

template <class T>
Json nullable(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

} // namespace

Json card_json(const control_cards::ControlCard& c) {
	Json j = Json::object();
	j["id"] = c.id;
	j["source_kind"] = c.source_kind;
	j["source_key"] = c.source_key;
	j["card_kind"] = control_cards::card_kind_name(c.card_kind);
	j["summary"] = c.summary;
	j["human_action"] = nullable(c.human_action);
	j["session_id"] = nullable(c.session_id);
	j["project"] = nullable(c.project);
	j["link"] = nullable(c.link);
	j["state"] = control_cards::card_state_name(c.state);
	j["raised_at"] = c.raised_at;
	j["closed_at"] = nullable(c.closed_at);
	j["close_reason"] = nullable(c.close_reason);
	j["discarded_at"] = nullable(c.discarded_at);
	j["discard_reason"] = nullable(c.discard_reason);
	j["priority"] = c.priority;
	j["assignee"] = nullable(c.assignee);
	j["remind_at"] = nullable(c.remind_at);
	j["reminder_text"] = nullable(c.reminder_text);
	j["card_group"] = nullable(c.card_group);
	j["triaged_by"] = nullable(c.triaged_by);
	j["triaged_at"] = nullable(c.triaged_at);
	j["owner_user_id"] = nullable(c.owner_user_id);
	j["created_at"] = c.created_at;
	j["updated_at"] = c.updated_at;
	return j;
}

hub::Viewer anonymous_viewer(const ServerRequest&) {
	return hub::Viewer{};
}

Routes::Routes(RouteDeps deps) : deps_(std::move(deps)) {
	if (!deps_.viewer) deps_.viewer = anonymous_viewer;
}

ServerResponse Routes::handle(const ServerRequest& request) const {
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (request.path == "/v1/health") {
		if (!read) return error(405, "method_not_allowed");
		return ServerResponse::json(200, lapilli::json::stringify(app::health_json(deps_.mode, deps_.hub_services)));
	}
	if (request.path == "/v1/hub/services") {
		if (!read) return error(405, "method_not_allowed");
		const hub::Viewer viewer = deps_.viewer(request);
		return ServerResponse::json(200, lapilli::json::stringify(deps_.board->snapshot(viewer, deps_.clock())));
	}
	if (request.path == "/v1/hub/notify") {
		if (request.method != "POST") return error(405, "method_not_allowed");
		return notify(request);
	}
	if (request.path == "/v1/control/cards") {
		if (!read) return error(405, "method_not_allowed");
		return list_cards(request);
	}
	return error(404, "not_found");
}

ServerResponse Routes::list_cards(const ServerRequest& request) const {
	if (deps_.cards == nullptr) return error(503, "cards_unavailable");
	//破棄したカードは ?state=discarded でだけ返す (all は開閉だけ、CC-V5-INV-08)
	const std::string raw = query_value(request.query, "state").value_or("open");
	std::optional<control_cards::CardState> state = control_cards::CardState::open;
	if (raw == "all") state.reset();
	else if (raw == "closed") state = control_cards::CardState::closed;
	else if (raw == "discarded") state = control_cards::CardState::discarded;
	const hub::Viewer viewer = deps_.viewer(request);
	try {
		Json cards = Json::array();
		for (const auto& card : deps_.cards->list(state, kCardListLimit)) {
			if (hub::can_see(viewer, card.owner_user_id)) cards.push_back(card_json(card));
		}
		Json body = Json::object();
		body["cards"] = std::move(cards);
		body["discarded_count"] = deps_.cards->count_discarded();
		return ServerResponse::json(200, lapilli::json::stringify(body));
	} catch (const std::exception&) {
		return error(500, "cards_unreadable");
	}
}

ServerResponse Routes::notify(const ServerRequest& request) const {
	if (request.body.size() > kNotifyBodyLimit) return error(413, "too_large");
	lapilli::json::JsonLimits limits;
	limits.max_bytes = kNotifyBodyLimit;
	limits.max_depth = 4;
	const auto parsed = lapilli::json::try_parse(request.body, limits);
	if (!parsed || !parsed->is_object()) return error(400, "invalid_body");
	const auto service = parsed->find("service");
	if (service == parsed->end() || !service->is_string()) return error(400, "invalid_body");
	const std::string code = service->get<std::string>();
	//鍵の合わない合図は、サービスがあるかどうかも明かさない
	const auto token = deps_.notify_tokens.find(code);
	const auto presented = request.header("x-hub-token");
	if (token == deps_.notify_tokens.end() || !presented || !lapilli::crypto::constant_time_equal(*presented, token->second)) {
		return error(401, "unauthorized");
	}
	switch (deps_.throttle->offer(code, deps_.clock())) {
	case hub::NotifyDecision::unknown_service:
		return error(401, "unauthorized");
	case hub::NotifyDecision::throttled:
		return error(429, "throttled");
	case hub::NotifyDecision::accepted:
		break;
	}
	//中身は使わない。読み直すきっかけにだけする (hub-status §5、受入条件 5)
	if (deps_.refresh) deps_.refresh(code);
	return ServerResponse::json(202, "{\"accepted\":true}");
}

} // namespace concordia::http
