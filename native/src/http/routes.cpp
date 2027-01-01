// Domain: http-interface
#include "http/routes.hpp"

#include "http/empty_routes.hpp"
#include "app/health.hpp"
#include "federation/task_json.hpp"
#include "federation/transport_policy.hpp"
#include "gen5/status_json.hpp"
#include "http/admin_guard.hpp"
#include "http/card_answer_way.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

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

std::optional<std::string> gen5_status_code(std::string_view path) {
	constexpr std::string_view head = "/v1/gen5/projects/";
	constexpr std::string_view tail = "/status";
	if (path.size() <= head.size() + tail.size() || path.substr(0, head.size()) != head) return std::nullopt;
	if (path.substr(path.size() - tail.size()) != tail) return std::nullopt;
	const std::string_view raw = path.substr(head.size(), path.size() - head.size() - tail.size());
	if (raw.find('/') != std::string_view::npos) return std::nullopt;
	//Hono の c.req.param と同じく percent を戻す。戻せない並びはそのまま
	auto decoded = lapilli::url::decode_uri_component(raw);
	return decoded ? *decoded : std::string(raw);
}

hub::Viewer anonymous_viewer(const ServerRequest&) {
	return hub::Viewer{};
}

Routes::Routes(RouteDeps deps) : deps_(std::move(deps)) {
	if (!deps_.viewer) deps_.viewer = anonymous_viewer;
}

ServerResponse Routes::handle(const ServerRequest& request) const {
	RequestContext context;
	context.viewer = deps_.viewer(request);
	return handle(request, context);
}

ServerResponse Routes::handle(const ServerRequest& request, const RequestContext& context) const {
	//Cc の AI の資格とクライアントの鍵の付いた要求は、操作の一覧に照らしてから通す。両方が付いていれば、狭い方 (AI の資格) で見る
	if (auto passed = pass_assistant(deps_.interfaces, request, context, [&](const ServerRequest& inner, const RequestContext& inside) { return dispatch(inner, inside); })) {
		return std::move(*passed);
	}
	if (auto passed = pass_client(deps_.interfaces, request, context, [&](const RequestContext& inside) { return dispatch(request, inside); })) return std::move(*passed);
	return dispatch(request, context);
}

ServerResponse Routes::dispatch(const ServerRequest& request, const RequestContext& context) const {
	const bool read = request.method == "GET" || request.method == "HEAD";
	//起動定義 (excubitor.catalog.yaml) の死活の確かめは /health を見る
	if (request.path == "/api/health" || request.path == "/health") {
		if (!read) return error(405, "method_not_allowed");
		return ServerResponse::json(200, lapilli::json::stringify(app::liveness_json(deps_.service_version)));
	}
	if (request.path == "/v1/health") {
		if (!read) return error(405, "method_not_allowed");
		return ServerResponse::json(200, lapilli::json::stringify(app::health_json(deps_.mode, deps_.hub_services, deps_.service_version)));
	}
	if (request.path == "/v1/hub/services") {
		if (!read) return error(405, "method_not_allowed");
		return ServerResponse::json(200, lapilli::json::stringify(deps_.board->snapshot(context.viewer, deps_.clock())));
	}
	if (request.path == "/v1/hub/notify") {
		if (request.method != "POST") return error(405, "method_not_allowed");
		return notify(request);
	}
	if (auto interfaces = handle_interfaces(deps_.interfaces, request, context)) return std::move(*interfaces);
	if (request.path == "/v1/control/cards") {
		if (!read) return error(405, "method_not_allowed");
		return list_cards(request, context);
	}
	if (request.path == "/v1/federation/tasks" || request.path.rfind("/v1/federation/tasks/", 0) == 0) {
		return federation_tasks(request, context);
	}
	if (auto instructions = handle_instructions(deps_.instructions, request, context)) return std::move(*instructions);
	// Keep the original Nexus conflict view when a Nexus observation source exists.
	if (request.path != "/v1/monitor/conflicts" || !deps_.monitor.observations) {
		if (auto sessions = handle_sessions(deps_.sessions, request, context)) return std::move(*sessions);
	}
	if (auto desk = handle_desk(deps_.desk, request, context)) return std::move(*desk);
	if (auto shared = handle_nexus_dictionary(deps_.sharing, request, context)) return std::move(*shared);
	if (auto hooks = handle_hook_log(deps_.hook_log, request, context)) return std::move(*hooks);	//handle_nexus は知らない道を 404 にするので先に
	if (auto events = handle_event_feed(deps_.event_feed, request, context)) return std::move(*events);
	if (auto work = handle_work(deps_.work, request, context)) return std::move(*work);
	if (auto facts = handle_gate_facts(deps_.gate_facts, request, context)) return std::move(*facts);
	if (auto tokens = handle_worker_tokens(deps_.worker_tokens, request, context)) return std::move(*tokens);
	if (auto orders = handle_review_orders(deps_.review_orders, request, context)) return std::move(*orders);
	if (auto runs = handle_session_runs(deps_.session_runs, request, context)) return std::move(*runs);
	if (auto loops = handle_loops(deps_.loops, request, context)) return std::move(*loops);
	if (auto settings = handle_nexus_settings(deps_.nexus_settings, request, context)) return std::move(*settings);
	if (auto loop = handle_auto_loop(deps_.auto_loop, request, context)) return std::move(*loop);
	if (auto chat = handle_session_chat(deps_.session_chat, request, context)) return std::move(*chat);
	if (auto changes = handle_change_proposals(deps_.change_proposals, request, context)) return std::move(*changes);
	if (auto nexus = handle_nexus(deps_.nexus, request, context)) return std::move(*nexus);
	if (auto cost = handle_cost(deps_.nexus.usage, request, context)) return std::move(*cost);
	if (auto monitor = handle_monitor(deps_.monitor, request, context)) return std::move(*monitor);
	//棚卸しのカード (actio-triage:) の答えは Nexus の口より先に取る。それ以外のカードは Nexus の口へ
	if (auto taskflow = handle_taskflow(deps_.taskflow, request, context)) return std::move(*taskflow);
	if (auto answer = handle_card_answer(deps_.nexus, request, context)) return std::move(*answer);
	if (auto sites = handle_federation_sites(deps_.federation_sites, request, context)) return std::move(*sites);
	if (auto staff = handle_staff(deps_.staff, request, context)) return std::move(*staff);
	if (auto bots = handle_bot_admin(deps_.bot_admin, request, context)) return std::move(*bots);
	if (auto integration = handle_integration_admin(deps_.integration_admin, request, context)) return std::move(*integration);
	if (auto privacy = handle_privacy(deps_.privacy, request, context)) return std::move(*privacy);
	if (auto line = handle_line_webhook_admin(deps_.line_webhook, request, context)) return std::move(*line);
	if (auto relay = handle_discord_chat_relay_admin(deps_.discord_chat_relay, request, context)) return std::move(*relay);
	if (auto push = handle_web_push(deps_.web_push, request, context)) return std::move(*push);
	if (auto written = handle_project_code_write(deps_.project_code_write, request, context)) return std::move(*written);
	if (auto codes = handle_project_codes(deps_.project_codes, request, context)) return std::move(*codes);
	if (auto written = handle_revisor_write(deps_.revisor_write, request, context)) return std::move(*written);
	if (auto testing = handle_testing(deps_.testing, request, context)) return std::move(*testing);
	if (auto events = handle_deploy_events(deps_.deploy, request, context)) return std::move(*events);
	if (auto forum = handle_test_forum_admin(deps_.test_forum, request, context)) return std::move(*forum);
	if (auto prs = handle_prs(deps_.prs, request, context)) return std::move(*prs);
	if (request.path.rfind("/v1/gen5/", 0) == 0) {
		ServerResponse response = gen5_status_code(request.path)
			? (read ? gen5_status(request) : error(405, "method_not_allowed"))
			: error(404, "not_found");
		lapilli::http::set_header(response.headers, "cache-control", "no-store");
		return response;
	}
	if (auto cron = handle_cron_jobs(deps_.cron_jobs, request, context)) return std::move(*cron);	//設定の口の「無いジョブ」の答えより先に
	if (auto settings = handle_admin_settings(deps_.admin_settings, request, context)) return std::move(*settings);
	if (auto inbox = handle_inbox(request)) return std::move(*inbox);
	if (auto chat = handle_actio_chat(deps_.actio_chat, request)) return std::move(*chat);
	if (auto bounty = handle_bounty(deps_.bounty, request, context)) return std::move(*bounty);
	if (auto channels = handle_private_channels(deps_.private_channels, request, context)) return std::move(*channels);
	if (auto health = handle_relay_health(deps_.relay_health, request, context)) return std::move(*health);
	if (auto github = handle_github(deps_.github, request, context)) return std::move(*github);
	if (auto management = handle_management(deps_.management, request, context)) return std::move(*management);
	if (auto sprints = handle_sprints(deps_.sprints, request)) return std::move(*sprints);
	if (auto discussion = handle_discussion(deps_.discussion, request, context)) return std::move(*discussion);
	if (auto knowledge = handle_knowledge(deps_.knowledge, request, context)) return std::move(*knowledge);
	if (auto org = handle_org(deps_.org, request, context)) return std::move(*org);
	if (auto dictionary = handle_dictionary(deps_.dictionary, request, context)) return std::move(*dictionary);
	if (auto sharing = handle_sharing(deps_.sharing, request, context)) return std::move(*sharing);
	if (auto budget = handle_ai_budget(deps_.ai_budget, request, context)) return std::move(*budget);
	if (auto goals = handle_daily_goals(deps_.daily_goals, request, context)) return std::move(*goals);
	if (auto proposals = handle_proposals(deps_.proposals, request, context)) return std::move(*proposals);
	if (auto reactions = handle_reactions(deps_.reactions, request, context)) return std::move(*reactions);
	if (auto director = handle_director(deps_.director, request, context)) return std::move(*director);
	if (auto entry = handle_owner_entry(deps_.owner_entry, request, context)) return std::move(*entry);
	if (auto status = handle_service_status(deps_.service_status, request, context)) return std::move(*status);
	if (auto empty = handle_empty(request, context)) return std::move(*empty);
	if (auto not_ported = handle_not_ported(request)) return std::move(*not_ported);
	if (deps_.web != nullptr) {
		if (auto page = deps_.web->serve(request)) return std::move(*page);
	}
	return error(404, "not_found");
}

ServerResponse Routes::federation_tasks(const ServerRequest& request, const RequestContext& context) const {
	//管理者 (公開ホストで通った owner / admin、または管理トークンの一致) か、公開側でない loopback の内側だけを信じる。
	//cloudflared は同じ機械から来るので、接続元が loopback でもトンネル由来なら公開側として扱う
	const bool local = federation::is_loopback_address(request.remote_address) && !context.public_side;
	const bool read = request.method == "GET" || request.method == "HEAD";
	const bool assistant = read && context.assistant && context.assistant->reads_pages;
	if (!context.viewer.is_admin && !context.client && !assistant && !local) return error(403, "loopback_only");
	const bool collection = request.path == "/v1/federation/tasks";
	std::string id;
	if (!collection) {
		id = request.path.substr(std::string_view("/v1/federation/tasks/").size());
		if (id.empty() || id.find('/') != std::string::npos) return error(404, "not_found");
	}
	if (collection ? (!read && request.method != "POST") : !read) return error(405, "method_not_allowed");
	if (deps_.tasks == nullptr) return error(503, "task ledger is unavailable");
	ServerResponse response;
	if (collection && request.method == "POST") {
		//提案と承認を通さないので、人だけが積む
		const auto proof = human_proof(context);
		if (proof.rejection) return *proof.rejection;
		auto parsed = federation::parse_submit_task(request.body);
		if (!parsed.input) {
			response = ServerResponse::json(400, lapilli::json::stringify(Json{{"error", "invalid_body"}, {"detail", parsed.detail}}));
		} else {
			if (parsed.approval) {
				parsed.input->approval = federation::TaskApproval{"task-submit:" + shared::random_uuid(), federation::ApprovalScope::Data, *parsed.approval,
					lapilli::text::js_slice(proof.principal, 0, 200), shared::now_ms()};
			}
			const auto task = deps_.tasks->submit(*parsed.input);
			response = ServerResponse::json(201, lapilli::json::stringify(Json{{"ok", true}, {"task", federation::task_view_json(task)}}));
		}
	} else if (collection) {
		Json tasks = Json::array();
		for (const auto& task : deps_.tasks->list()) tasks.push_back(federation::task_view_json(task));
		Json runners = Json::array();
		for (const auto& runner : deps_.tasks->runners()) runners.push_back(federation::runner_view_json(runner));
		response = ServerResponse::json(200, lapilli::json::stringify(Json{{"tasks", tasks}, {"runners", runners}}));
	} else {
		const auto task = deps_.tasks->get(id);
		if (!task) return error(404, "task_not_found");
		const auto pending = task->state == federation::AssignmentState::Queued ? deps_.tasks->pending_reasons(*task) : std::vector<federation::PendingReason>{};
		response = ServerResponse::json(200, lapilli::json::stringify(Json{{"task", federation::task_view_json(*task)},
			{"runners", federation::pending_reasons_json(pending)}}));
	}
	lapilli::http::set_header(response.headers, "cache-control", "no-store");
	return response;
}

ServerResponse Routes::gen5_status(const ServerRequest& request) const {
	if (deps_.gen5 == nullptr) return error(503, "gen5_unavailable");
	try {
		const auto status = deps_.gen5->project_status(*gen5_status_code(request.path));
		if (!status) return error(404, "project_not_registered");
		return ServerResponse::json(200, lapilli::json::stringify(gen5::project_status_json(*status)));
	} catch (const std::exception&) {
		return error(500, "gen5_status_unreadable");
	}
}

ServerResponse Routes::list_cards(const ServerRequest& request, const RequestContext& context) const {
	if (deps_.cards == nullptr) return error(503, "cards_unavailable");
	//破棄したカードは ?state=discarded でだけ返す (all は開閉だけ、CC-V5-INV-08)
	const std::string raw = query_value(request.query, "state").value_or("open");
	std::optional<control_cards::CardState> state = control_cards::CardState::open;
	if (raw == "all") state.reset();
	else if (raw == "closed") state = control_cards::CardState::closed;
	else if (raw == "discarded") state = control_cards::CardState::discarded;
	const hub::Viewer& viewer = context.viewer;
	try {
		Json cards = Json::array();
		for (const auto& card : deps_.cards->list(state, kCardListLimit)) {
			if (!hub::can_see(viewer, card.owner_user_id)) continue;
			auto row = card_json(card);
			row["answer"] = card_answer_way(card, viewer);
			cards.push_back(std::move(row));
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
