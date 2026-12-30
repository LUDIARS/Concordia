// Domain: http-interface
// 依頼窓口の口と管制カードの人の捌きの口 (P7h)。説明は desk_routes.hpp。
#include "http/desk_routes.hpp"

#include "desk/cards.hpp"
#include "http/admin_guard.hpp"
#include "http/revisor_write_routes.hpp"
#include "http/routes.hpp"
#include "http/zod_check.hpp"
#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"

#include <lapilli/url.hpp>

#include <cmath>
#include <cstdlib>
#include <set>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;

namespace {

constexpr std::string_view kRequestsPath = "/v1/desk/requests";
constexpr std::string_view kCardsPrefix = "/v1/control/cards/";
constexpr std::size_t kBodyLimit = 512 * 1024;

ServerResponse json(int status, const Json& body) {
	auto response = ServerResponse::json(status, lapilli::json::stringify(body));
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse error(int status, const char* code) { return json(status, Json{{"error", code}}); }

ServerResponse invalid(const std::vector<std::string>& detail) {
	return json(400, Json{{"error", "invalid_request"}, {"detail", detail}});
}

Json nullable(const std::optional<std::string>& v) { return v ? Json(*v) : Json(nullptr); }
Json nullable(const std::optional<std::int64_t>& v) { return v ? Json(*v) : Json(nullptr); }

// ---- zod (v3) の検査の写し: issues を順に集め、型の誤りは aborted (refine を走らせない) ----

struct Zod {
	std::vector<std::string> messages;
	bool aborted = false;
	void abort(std::string message) {
		messages.push_back(std::move(message));
		aborted = true;
	}
	void dirty(std::string message) { messages.push_back(std::move(message)); }
	[[nodiscard]] bool ok() const { return messages.empty(); }
};

struct StringField {
	bool present = false;	//undefined でない
	bool null = false;
	bool string = false;	//文字列だった (型の誤りでない)
	std::string value;
};

//z.string()[.trim()][.min][.max][.nullable()][.optional()]
StringField check_string(const Json& body, const std::string& name, bool required, bool nullable_, bool trim, std::optional<std::size_t> min,
	std::optional<std::size_t> max, Zod& zod) {
	StringField field;
	const auto it = body.find(name);
	if (it == body.end()) {
		if (required) zod.abort("Required");
		return field;
	}
	field.present = true;
	if (it->is_null() && nullable_) {
		field.null = true;
		return field;
	}
	if (!it->is_string()) {
		zod.abort("Expected string, received " + zod::zod_type(*it));
		return field;
	}
	field.string = true;
	field.value = it->get<std::string>();
	if (trim) field.value = zod::js_trim(field.value);
	if (min && zod::js_length(field.value) < *min) zod.dirty("String must contain at least " + std::to_string(*min) + " character(s)");
	if (max && zod::js_length(field.value) > *max) zod.dirty("String must contain at most " + std::to_string(*max) + " character(s)");
	return field;
}

std::optional<std::string> check_enum(const Json& body, const std::string& name, const std::vector<std::string>& values, Zod& zod) {
	const auto it = body.find(name);
	if (it == body.end()) return std::nullopt;
	std::string expected;
	for (const auto& value : values) expected += (expected.empty() ? "'" : " | '") + value + "'";
	if (!it->is_string()) {
		zod.abort("Expected " + expected + ", received " + zod::zod_type(*it));
		return std::nullopt;
	}
	const auto text = it->get<std::string>();
	for (const auto& value : values) {
		if (value == text) return text;
	}
	zod.abort("Invalid enum value. Expected " + expected + ", received '" + text + "'");
	return std::nullopt;
}

void check_strict(const Json& body, const std::set<std::string>& known, Zod& zod) {
	std::string keys;
	for (auto it = body.begin(); it != body.end(); ++it) {
		if (known.count(it.key()) == 0) keys += (keys.empty() ? "'" : ", '") + it.key() + "'";
	}
	if (!keys.empty()) zod.dirty("Unrecognized key(s) in object: " + keys);
}

bool check_object(const Json& body, Zod& zod) {
	if (body.is_object()) return true;
	zod.abort("Expected object, received " + zod::zod_type(body));
	return false;
}

bool digits(std::string_view text) {
	return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

//zod v3 (3.25) の .datetime({offset: true}) (秒と小数秒は任意、Z か ±HH:MM・±HHMM)。通れば Date.parse の値
std::optional<std::int64_t> zod_datetime_offset(std::string_view text) {
	if (text.size() < 17 || text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':') return std::nullopt;
	if (!digits(text.substr(0, 4)) || !digits(text.substr(5, 2)) || !digits(text.substr(8, 2)) || !digits(text.substr(11, 2)) ||
		!digits(text.substr(14, 2))) {
		return std::nullopt;
	}
	const int year = shared::require_integer<int>(text.substr(0, 4));
	const int month = shared::require_integer<int>(text.substr(5, 2));
	const int day = shared::require_integer<int>(text.substr(8, 2));
	const int hour = shared::require_integer<int>(text.substr(11, 2));
	const int minute = shared::require_integer<int>(text.substr(14, 2));
	const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (month < 1 || month > 12 || day < 1 || day > days[month - 1] + (month == 2 && leap ? 1 : 0)) return std::nullopt;
	if (hour > 23 || minute > 59) return std::nullopt;
	std::size_t at = 16;
	std::string seconds = "00";
	std::string fraction;
	if (at < text.size() && text[at] == ':') {
		if (at + 3 > text.size() || !digits(text.substr(at + 1, 2)) || text[at + 1] > '5') return std::nullopt;
		seconds = std::string(text.substr(at + 1, 2));
		at += 3;
		if (at < text.size() && text[at] == '.') {
			const auto start = ++at;
			while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
			if (at == start) return std::nullopt;
			fraction = std::string(text.substr(start, at - start));
		}
	}
	const auto zone = text.substr(at);
	std::string offset;
	if (zone == "Z") {
		offset = "Z";
	} else if (zone.size() == 6 && (zone[0] == '+' || zone[0] == '-') && digits(zone.substr(1, 2)) && zone[3] == ':' && digits(zone.substr(4, 2))) {
		offset = std::string(zone);
	} else if (zone.size() == 5 && (zone[0] == '+' || zone[0] == '-') && digits(zone.substr(1, 4))) {
		offset = std::string(zone.substr(0, 3)) + ":" + std::string(zone.substr(3, 2));
	} else {
		return std::nullopt;
	}
	//Date.parse はミリ秒までを読む
	const auto millis = fraction.substr(0, 3);
	const std::string normalized = std::string(text.substr(0, 16)) + ":" + seconds + (millis.empty() ? "" : "." + millis) + offset;
	return shared::parse_iso_ms(normalized);
}

// ---- 依頼 ----

struct CardSummary {
	std::vector<Json> cards;
	std::size_t open = 0;
};

//依頼のカード (TS 版 byDeskRequest: desk-project-selection・desk-routing-issue の順)
CardSummary request_cards(const DeskRouteDeps& deps, const desk::DeskRequest& request) {
	CardSummary out;
	if (!deps.cards) return out;
	for (const auto kind : {desk::kProjectSelectionSource, desk::kRoutingIssueSource}) {
		const auto card = deps.cards->find_by_source(std::string(kind), "desk:" + request.id);
		if (!card) continue;
		if (card->state == control_cards::CardState::open) ++out.open;
		out.cards.push_back(Json{{"id", card->id}, {"card_kind", control_cards::card_kind_name(card->card_kind)}, {"summary", card->summary},
			{"state", control_cards::card_state_name(card->state)}, {"priority", card->priority}, {"raised_at", card->raised_at},
			{"closed_at", nullable(card->closed_at)}});
	}
	return out;
}

Json view(const DeskRouteDeps& deps, const desk::DeskRequest& request) {
	return desk_request_json(request, request_cards(deps, request).open);
}

void changed(const DeskRouteDeps& deps, const desk::DeskRequest& request) {
	if (!deps.on_change) return;
	try {
		deps.on_change(request);
	} catch (const std::exception& e) {
		if (deps.log) deps.log(std::string("desk change hook failed: ") + e.what());
	}
}

//Number(raw ?? 50) が整数ならそれ、でなければ 50 (TS 版の一覧の limit)
std::int64_t list_limit(const std::optional<std::string>& raw) {
	if (!raw) return 50;
	const auto text = zod::js_trim(*raw);
	if (text.empty()) return 0;
	char* end = nullptr;
	const double value = std::strtod(text.c_str(), &end);
	if (end != text.c_str() + text.size() || !std::isfinite(value) || std::floor(value) != value) return 50;
	if (value > 1e9) return 1'000'000'000;
	if (value < -1e9) return -1'000'000'000;
	return static_cast<std::int64_t>(value);
}

ServerResponse submit(const DeskRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto body = zod::read_body(request, kBodyLimit);
	Zod zod;
	std::optional<std::string> client_request_id;
	std::optional<std::string> request_key;
	std::string text;
	std::string provider = "claude";
	std::optional<std::string> requester;
	std::optional<std::string> project;
	if (check_object(body, zod)) {
		const auto client = check_string(body, "client_request_id", false, false, false, 1, 100, zod);
		const auto key = check_string(body, "request_key", false, false, false, 1, 120, zod);
		const auto body_text = check_string(body, "body", true, false, false, 1, desk::kDeskBodyMaxChars * 4, zod);
		const auto chosen = check_enum(body, "provider", {"claude", "codex"}, zod);
		const auto who = check_string(body, "requester", false, false, false, std::nullopt, 200, zod);
		const auto target = check_string(body, "project", false, false, true, 1, 100, zod);
		check_strict(body, {"client_request_id", "request_key", "body", "provider", "requester", "project"}, zod);
		if (!zod.aborted && (!client.value.empty()) == (!key.value.empty())) zod.dirty("client_request_id か request_key のどちらか 1 つ");
		if (client.present) client_request_id = client.value;
		if (key.present) request_key = key.value;
		text = body_text.value;
		if (chosen) provider = *chosen;
		if (who.present) requester = who.value;
		if (target.present) project = target.value;
	}
	if (!zod.ok()) return invalid(zod.messages);
	std::optional<std::string> key = request_key;
	if (!key) key = desk::web_request_key(client_request_id.value_or(""));
	if (!key) return invalid({"client_request_id は 8〜100 文字の英数字・-_"});
	desk::SubmitDeskInput input;
	input.request_key = *key;
	input.requester = requester.value_or(request_key ? "discord" : "web");
	input.provider = provider;
	input.body = text;
	input.project = project;
	input.trusted = desk_requester_trusted(deps.mode, request, context);
	const auto outcome = deps.service->submit(input);
	using Kind = desk::SubmitDeskOutcome::Kind;
	if (outcome.kind == Kind::invalid) return invalid({outcome.problem});
	if (outcome.kind == Kind::disabled) return error(503, "desk_disabled");
	if (outcome.kind == Kind::conflict) return json(409, Json{{"error", "request_key_reused"}, {"request", view(deps, *outcome.request)}});
	if (outcome.kind == Kind::created) changed(deps, *outcome.request);
	return json(outcome.kind == Kind::created ? 202 : 200, Json{{"request", view(deps, *outcome.request)}, {"existing", outcome.kind == Kind::existing}});
}

ServerResponse list(const DeskRouteDeps& deps, const ServerRequest& request) {
	const auto rows = deps.service->list(list_limit(lapilli::url::query_get(lapilli::url::parse_query(request.query), "limit")));
	Json requests = Json::array();
	for (const auto& row : rows) requests.push_back(view(deps, row));
	return json(200, Json{{"requests", std::move(requests)}});
}

ServerResponse detail(const DeskRouteDeps& deps, const std::string& id) {
	const auto request = deps.service->get(id);
	if (!request) return error(404, "not_found");
	const auto cards = request_cards(deps, *request);
	Json projects = Json::array();
	if (request->routing_issue == "project") {
		for (const auto& project : deps.service->projects()) projects.push_back(Json{{"code", project.code}, {"name", project.name}});
	}
	Json body = Json::object();
	body["request"] = desk_request_json(*request, cards.open);
	//Gen5 の工程はセッションの発言から読む (C++ 版はセッションを持たないので常に null)
	body["gen5Stage"] = nullptr;
	body["projects"] = std::move(projects);
	body["cards"] = cards.cards;
	return json(200, body);
}

//{name: z.string().trim().min(1).max(max)}.strict()
std::optional<std::string> single_field(const ServerRequest& request, const std::string& name, std::size_t max) {
	const auto body = zod::read_body(request, kBodyLimit);
	Zod zod;
	if (!check_object(body, zod)) return std::nullopt;
	const auto field = check_string(body, name, true, false, true, 1, max, zod);
	check_strict(body, {name}, zod);
	if (!zod.ok()) return std::nullopt;
	return field.value;
}

ServerResponse request_action(const DeskRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& id, const std::string& action) {
	if (action == "project") {
		const auto code = single_field(request, "project", 100);
		if (!code) return error(400, "invalid_project");
		if (!deps.service->enabled()) return error(503, "desk_disabled");
		const auto updated = deps.service->select_project(id, *code);
		if (!updated) return error(409, "project_selection_unavailable");
		changed(deps, *updated);
		return json(200, Json{{"request", view(deps, *updated)}});
	}
	if (action == "retry-launch") {
		if (auto rejected = human_proof(context).rejection) return std::move(*rejected);
		if (!deps.service->enabled()) return error(503, "desk_disabled");
		const auto updated = deps.service->retry_launch(id);
		if (!updated) return error(409, "launch_retry_unavailable");
		changed(deps, *updated);
		return json(200, Json{{"request", view(deps, *updated)}});
	}
	const auto session = single_field(request, "session_id", 200);
	if (!session) return error(400, "invalid_session");
	if (!deps.service->enabled()) return error(503, "desk_disabled");
	const auto claimed = deps.service->claim(id, *session);
	if (!claimed) return error(409, "claim_unavailable");
	return json(200, Json{{"task_reference", nullable(claimed->task_reference)}});
}

std::optional<ServerResponse> desk(const DeskRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const bool read = request.method == "GET" || request.method == "HEAD";
	if (request.path == kRequestsPath) {
		if (request.method == "POST") return submit(deps, request, context);
		if (read) return list(deps, request);
		return error(405, "method_not_allowed");
	}
	const std::string prefix = std::string(kRequestsPath) + "/";
	if (request.path.rfind(prefix, 0) != 0) return std::nullopt;
	const auto rest = std::string_view(request.path).substr(prefix.size());
	const auto slash = rest.find('/');
	const auto raw_id = rest.substr(0, slash);
	if (raw_id.empty()) return error(404, "not_found");
	const auto decoded = lapilli::url::decode_uri_component(raw_id);
	const std::string id = decoded ? *decoded : std::string(raw_id);
	if (slash == std::string_view::npos) {
		if (!read) return error(405, "method_not_allowed");
		return detail(deps, id);
	}
	const std::string action(rest.substr(slash + 1));
	if (action != "project" && action != "retry-launch" && action != "claim") return error(404, "not_found");
	if (request.method != "POST") return error(405, "method_not_allowed");
	return request_action(deps, request, context, id, action);
}

// ---- 管制カードの人の捌き ----

std::optional<std::string> blank_to_null(const StringField& field) {
	if (field.null) return std::nullopt;
	auto value = zod::js_trim(field.value);
	if (value.empty()) return std::nullopt;
	return value;
}

ServerResponse patch_card(const DeskRouteDeps& deps, const ServerRequest& request, const RequestContext& context, const std::string& id) {
	if (!deps.cards) return error(503, "cards_unavailable");
	const auto body = zod::read_body(request, kBodyLimit);
	Zod zod;
	control_cards::CardTriagePatch patch;
	bool any = false;
	bool done = false;
	std::string actor;
	if (check_object(body, zod)) {
		const auto priority = check_enum(body, "priority", {"high", "normal", "low"}, zod);
		const auto assignee = check_string(body, "assignee", false, true, true, std::nullopt, 100, zod);
		const auto remind = check_string(body, "remind_at", false, true, false, std::nullopt, std::nullopt, zod);
		std::optional<std::int64_t> remind_ms;
		if (remind.string) {
			remind_ms = zod_datetime_offset(remind.value);
			if (!remind_ms) zod.dirty("Invalid datetime");
		}
		const auto reminder_text = check_string(body, "reminder_text", false, true, true, std::nullopt, 400, zod);
		const auto group = check_string(body, "group", false, true, true, std::nullopt, 100, zod);
		if (const auto it = body.find("done"); it != body.end()) {
			if (!it->is_boolean()) zod.abort("Expected boolean, received " + zod::zod_type(*it));
			else done = it->get<bool>();
		}
		const auto who = check_string(body, "actor", false, false, true, std::nullopt, 100, zod);
		check_strict(body, {"priority", "assignee", "remind_at", "reminder_text", "group", "done", "actor"}, zod);
		if (priority) {
			patch.priority = *priority;
			any = true;
		}
		if (assignee.present) {
			patch.assignee = blank_to_null(assignee);
			any = true;
		}
		if (remind.present) {
			patch.remind_at = remind.null ? std::nullopt : remind_ms;
			any = true;
		}
		if (reminder_text.present) {
			patch.reminder_text = blank_to_null(reminder_text);
			any = true;
		}
		if (group.present) {
			patch.card_group = blank_to_null(group);
			any = true;
		}
		actor = who.value;
	}
	if (!zod.ok()) return invalid(zod.messages);
	if (!done && !any) return invalid({"変更がありません"});
	if (context.assistant) actor = kAssistantName;	//人が捌いたようには残さない
	else if (actor.empty()) actor = "web";
	//持ち主の付いたカードは持ち主と管理者だけが触れる (見えない人には無いのと同じ)
	const auto card = deps.cards->find(id);
	if (card && !hub::can_see(context.viewer, card->owner_user_id)) return error(404, "not_found");
	const auto now = deps.now_ms ? deps.now_ms() : shared::now_ms();
	const auto outcome = done ? control_cards::mark_card_done(*deps.cards, id, actor, now, deps.has_proposal) : control_cards::triage_card(*deps.cards, id, patch, actor, now, context.assistant.has_value());
	using Kind = control_cards::HumanCardUpdate::Kind;
	if (outcome.kind == Kind::not_found) return error(404, "not_found");
	if (outcome.kind == Kind::closed) return error(409, "card_closed");
	//出所が正本のカードは既存の回答経路で解決する (CC-V5-INV-02)
	if (outcome.kind == Kind::not_owned) return error(409, "resolve_at_source");
	return json(200, Json{{"card", card_json(*outcome.card)}});
}

std::optional<std::string> card_id_of(std::string_view path) {
	if (path.rfind(kCardsPrefix, 0) != 0) return std::nullopt;
	const auto raw = path.substr(kCardsPrefix.size());
	if (raw.empty() || raw.find('/') != std::string_view::npos) return std::nullopt;
	const auto decoded = lapilli::url::decode_uri_component(raw);
	return decoded ? *decoded : std::string(raw);
}

} // namespace

lapilli::Json desk_request_json(const desk::DeskRequest& r, std::size_t open_cards) {
	Json j = Json::object();
	j["id"] = r.id;
	j["request_key"] = r.request_key;
	j["origin"] = r.origin;
	j["requester"] = r.requester;
	j["provider"] = r.provider;
	j["body"] = r.body;
	j["state"] = desk::desk_state_name(r.state);
	j["spawn_id"] = nullable(r.spawn_id);
	j["session_id"] = nullable(r.session_id);
	j["launch_deadline_at"] = nullable(r.launch_deadline_at);
	j["error"] = nullable(r.error);
	j["discord_thread_id"] = nullable(r.discord_thread_id);
	j["created_at"] = r.created_at;
	j["updated_at"] = r.updated_at;
	j["revision"] = r.revision;
	j["project_code"] = nullable(r.project_code);
	j["task_reference"] = nullable(r.task_reference);
	j["routing_issue"] = nullable(r.routing_issue);
	j["delivery"] = nullable(r.delivery);
	j["open_cards"] = open_cards;
	//セッションへのリンク (C++ 版はセッションを持たないので session_id があるときだけ TS 版の既定の形)
	j["links"] = r.session_id ? Json{{"discord", nullptr}, {"web", "/sessions/" + *r.session_id}} : Json(nullptr);
	return j;
}

bool desk_requester_trusted(const config::ModeDecision& mode, const ServerRequest& request, const RequestContext& context) {
	if (context.client || context.assistant) return false;	//鍵を持つ道具や Cc の AI の依頼は、持ち主の依頼とみなさない
	if (context.admin_actor == web_sso::AdminActor::Allowed) return true;
	if (!local_pr_requester(mode, context)) return false;
	//持ち主の SSO は Cookie だけで動くので、同じオリジンの画面からの送信だけを持ち主の依頼とする
	const auto host = request.header("host").value_or("localhost");
	return request.header("sec-fetch-site") == std::optional<std::string>("same-origin") && request.header("origin") == "https://" + host;
}

std::optional<ServerResponse> handle_desk(const DeskRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	try {
		if (request.method == "PATCH") {
			if (const auto id = card_id_of(request.path)) return patch_card(deps, request, context, *id);
		}
		if (!deps.service) return std::nullopt;
		return desk(deps, request, context);
	} catch (const std::exception& e) {
		if (deps.log) deps.log(std::string("desk route failed: ") + e.what());
		return error(500, "internal_error");
	}
}

bool desk_routes_need_lane(const ServerRequest& request) {
	if (request.path == kRequestsPath || request.path.rfind(std::string(kRequestsPath) + "/", 0) == 0) return true;
	return request.method == "PATCH" && card_id_of(request.path).has_value();
}

} // namespace concordia::http
