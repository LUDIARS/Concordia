// Domain: management
// P9 の 5 段め (計画の決定 63): CDGD のマネジメントの口・遮断器・カードが TS 版 (native/parity/tools/management.mjs) と同じか。
// タスク台帳への払い出しと Discord への配達は、C++ 版のテストで見る。
#include "http/management_routes.hpp"
#include "management/breaker.hpp"
#include "management/discord.hpp"
#include "management/dispatcher.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <cstdio>

using namespace concordia;
using namespace concordia::test;

namespace {

lapilli::http::ServerRequest request_of(const std::string& method, const std::string& target, const Json& body = nullptr, const Json& token = nullptr) {
	lapilli::http::ServerRequest request;
	const auto mark = target.find('?');
	request.method = method;
	request.path = target.substr(0, mark);
	request.query = mark == std::string::npos ? "" : target.substr(mark + 1);
	request.remote_address = "127.0.0.1";
	if (!body.is_null()) request.body = lapilli::json::stringify(body);
	if (token.is_string()) request.headers.emplace_back("authorization", "Bearer " + token.get<std::string>());
	return request;
}

struct World {
	TempDb files;
	std::int64_t now = 1798070400000;
	int sequence = 0;
	std::unique_ptr<management::Service> service;
	http::ManagementRouteDeps routes;
	http::RequestContext admin;

	World() {
		(void)management::EventLog(files.open());
		auto db = files.open();
		management::ensure_schema(db);
		management::ServicePorts ports;
		ports.now = [this] { return now; };
		ports.new_id = [this] { return uuid(); };
		ports.new_token = [this] { return "tok-" + uuid(); };
		ports.department_exists = [](const std::string& id) { return id == "dept_1"; };
		service = std::make_unique<management::Service>(std::move(db), std::move(ports));
		routes = {service.get(), true};
		admin.admin_actor = web_sso::AdminActor::Allowed;
	}
	std::string uuid() {
		char text[40];
		std::snprintf(text, sizeof(text), "00000000-0000-4000-8000-%012d", ++sequence);
		return text;
	}
	Json call(const std::string& method, const std::string& target, const Json& body = nullptr, const Json& token = nullptr, int expected = 0) {
		const auto response = http::handle_management(routes, request_of(method, target, body, token), admin);
		LAPILLI_CHECK(response.has_value());
		if (expected != 0) LAPILLI_CHECK_EQ(response->status, expected);
		return lapilli::json::parse(response->body);
	}
	Json row(const std::string& id) {
		for (const auto& card : service->request_cards(std::nullopt, 500)) {
			if (card.at("id") == id) return card;
		}
		return nullptr;
	}
	//任務 1 つと、対象 Cf の人の変更 1 件
	std::string token;
	std::int64_t seq = 0;
	void seed(const Json& more = Json::object()) {
		Json mission{{"name", "CDGD"}, {"project_codes", Json::array({"Cf"})}, {"goal", "g"}, {"allowed_kinds", Json::array({"discussion"})},
			{"human_gate_kinds", Json::array({"spec"})}, {"max_open_requests", 20}};
		mission.update(more);
		token = call("POST", "/v1/admin/management/missions", mission, nullptr, 201).at("token").get<std::string>();
		seq = call("POST", "/v1/management/events", Json{{"event_key", "e"}, {"source", "cf"}, {"kind", "comment"}, {"project_code", "Cf"}, {"origin", "human"}, {"summary", "s"}},
			nullptr, 201).at("event").at("seq").get<std::int64_t>();
	}
	std::string submit(const std::string& key, const std::string& kind = "discussion") {
		const Json body{{"request_key", key}, {"kind", kind}, {"project_code", "Cf"}, {"target_key", "t/" + key}, {"purpose", "目的"}, {"completion_criteria", "条件"},
			{"evidence_seqs", Json::array({seq})}, {"rationale", "理由"}};
		return call("POST", "/v1/management/requests", body, token, 201).at("request").at("id").get<std::string>();
	}
};

//TS 版の行は表の列の順、C++ 版は JSON の行。鍵の順は same が無視する
Json without_card(Json card) {
	if (card.is_object()) {
		card.erase("mission_name");
		card.erase("actions");
	}
	return card;
}

Json run_step(World& world, const Json& step) {
	const auto text = [&](const char* name) { return step.at(name).get<std::string>(); };
	auto& service = *world.service;
	if (step.contains("advance")) {
		const auto next = service.advance(without_card(world.row(text("advance"))), step.at("patch"), text("kind"), text("summary"));
		return next ? *next : Json(nullptr);
	}
	if (step.contains("claim")) {
		const auto claimed = service.claim_next();
		return claimed ? claimed->at("request") : Json(nullptr);
	}
	if (step.contains("launch_failed")) {
		service.launch_failed(without_card(world.row(text("launch_failed"))), "失敗", "起動に失敗しました");
		return without_card(world.row(text("launch_failed")));
	}
	if (step.contains("deliver")) {
		Json cards = Json::array();
		for (const auto& card : service.deliveries()) cards.push_back(management::management_card(card));
		return cards;
	}
	return service.with_breaker([](org::Tx& tx, std::int64_t now) -> Json {
		const auto alert = management::breaker::next_alert(tx);
		if (alert) management::breaker::mark_alert_delivered(tx, alert->id, now);
		return alert ? Json(alert->text) : Json(nullptr);
	});
}

federation::TaskView task_of(const std::string& id, federation::AssignmentState state) {
	federation::TaskView view;
	view.task_id = id;
	view.state = state;
	return view;
}

struct Ledger {
	std::vector<federation::SubmitTaskInput> submitted;
	std::optional<federation::TaskView> view;
	std::vector<std::string> alerts;
	bool refuse = false;

	management::DispatcherPorts ports() {
		management::DispatcherPorts out;
		out.submit = [this](const federation::SubmitTaskInput& input) {
			if (refuse) throw std::runtime_error("ledger is closed");
			submitted.push_back(input);
			return "task-" + std::to_string(submitted.size());
		};
		out.get = [this](const std::string&) { return view; };
		out.post_alert = [this](const std::string& text) {
			alerts.push_back(text);
			return alerts.size() > 1;	//1 回目は送れなかった事にする
		};
		return out;
	}
};

} // namespace

LAPILLI_TEST("マネジメントの口と遮断器の一続きの手順が TS 版と同じになる") {
	const auto fixture = load_fixture("management.json");
	World world;
	int index = 0;
	for (const auto& step : fixture.at("steps")) {
		const auto name = "step " + std::to_string(index++);
		world.now = step.at("at").get<std::int64_t>();
		if (step.contains("http")) {
			const auto target = step.at("target").get<std::string>();
			const auto response = http::handle_management(world.routes, request_of(step.at("http").get<std::string>(), target, step.at("body"), step.at("token")), world.admin);
			LAPILLI_CHECK(response.has_value());
			LAPILLI_CHECK(same(lapilli::json::parse(response->body), step.at("answer"), name + " " + target));
			LAPILLI_CHECK_EQ(response->status, step.at("status").get<int>());
		} else {
			LAPILLI_CHECK(same(run_step(world, step), step.at("answer"), name));
		}
	}
	LAPILLI_CHECK(index > 180);
}

LAPILLI_TEST("依頼はタスク台帳へ未信頼の入力として積み、ランナーの結果を成果にする") {
	World world;
	world.seed();
	const auto id = world.submit("r1");
	Ledger ledger;
	management::Dispatcher dispatcher(*world.service, ledger.ports());
	dispatcher.tick();
	LAPILLI_CHECK_EQ(ledger.submitted.size(), 1U);
	LAPILLI_CHECK(ledger.submitted[0].untrusted_input);
	LAPILLI_CHECK_EQ(ledger.submitted[0].project, std::string("Cf"));
	LAPILLI_CHECK(ledger.submitted[0].brief.find("人間の承認・正式採用ではありません") != std::string::npos);
	LAPILLI_CHECK(world.row(id).at("state") == "launching" && world.row(id).at("spawn_id") == "task-1");
	ledger.view = task_of("task-1", federation::AssignmentState::Queued);
	dispatcher.tick();
	LAPILLI_CHECK(world.row(id).at("state") == "launching");
	ledger.view = task_of("task-1", federation::AssignmentState::Leased);
	ledger.view->runner_id = "runner-1";
	dispatcher.tick();
	LAPILLI_CHECK(world.row(id).at("state") == "dispatched" && world.row(id).at("session_id") == "runner-1");
	ledger.view = task_of("task-1", federation::AssignmentState::Done);
	ledger.view->result = federation::TaskResultView{"done", "できた", "https://example.test/pr/1", std::nullopt};
	dispatcher.tick();
	LAPILLI_CHECK(world.row(id).at("state") == "outcome_recorded" && world.row(id).at("outcome_summary") == "できた");
	LAPILLI_CHECK(world.row(id).at("outcome_refs") == Json::array({"https://example.test/pr/1"}));
	LAPILLI_CHECK_EQ(ledger.submitted.size(), 1U);
}

LAPILLI_TEST("受け取る前の失敗は起動失敗、受け取った後は作業終了になる") {
	World world;
	world.seed();
	Ledger ledger;
	management::Dispatcher dispatcher(*world.service, ledger.ports());
	const auto first = world.submit("r1");
	ledger.refuse = true;
	dispatcher.tick();
	LAPILLI_CHECK(world.row(first).at("state") == "launch_failed" && world.row(first).at("error") == "ledger is closed");
	ledger.refuse = false;
	const auto second = world.submit("r2");
	dispatcher.tick();
	ledger.view = std::nullopt;	//Cc の再起動で台帳が空になった
	dispatcher.tick();
	LAPILLI_CHECK(world.row(second).at("state") == "launch_failed");
	const auto third = world.submit("r3");
	dispatcher.tick();
	ledger.view = task_of("task-2", federation::AssignmentState::Leased);
	ledger.view->runner_id = "runner-1";
	dispatcher.tick();
	ledger.view = task_of("task-2", federation::AssignmentState::NeedsHuman);
	ledger.view->verdict = federation::TaskVerdictView{"needs-human", "仕様が決まっていない"};
	dispatcher.tick();
	LAPILLI_CHECK(world.row(third).at("state") == "execution_finished" && world.row(third).at("error") == "人の判断が要ります: 仕様が決まっていない");
}

LAPILLI_TEST("続けて失敗すれば遮断し、知らせは送れるまで出し直す") {
	World world;
	world.seed();
	Ledger ledger;
	ledger.refuse = true;
	management::Dispatcher dispatcher(*world.service, ledger.ports());
	for (int i = 0; i < 4; ++i) world.submit("r" + std::to_string(i));
	for (int i = 0; i < 6; ++i) dispatcher.tick();
	LAPILLI_CHECK_EQ(ledger.alerts.size(), 2U);
	LAPILLI_CHECK_EQ(ledger.alerts[0], ledger.alerts[1]);
	LAPILLI_CHECK(ledger.alerts[0].starts_with("自走ループを遮断しました (consecutive_failures)"));
	int queued = 0;
	for (const auto& card : world.service->request_cards(std::nullopt, 10)) queued += card.at("state") == "queued" ? 1 : 0;
	LAPILLI_CHECK_EQ(queued, 1);
}

LAPILLI_TEST("台帳が無ければ払い出さずに待つ") {
	World world;
	world.seed();
	const auto id = world.submit("r1");
	management::Dispatcher dispatcher(*world.service, {});
	dispatcher.tick();
	LAPILLI_CHECK(world.row(id).at("state") == "queued");
}

LAPILLI_TEST("書き込みは切り替えるまで断り、管理の口はトークンと loopback で守る") {
	World world;
	world.seed();
	const auto status = [&](const std::string& method, const std::string& target, const http::RequestContext& context, const std::string& remote = "127.0.0.1") {
		auto request = request_of(method, target, Json::object(), world.token);
		request.remote_address = remote;
		return http::handle_management(world.routes, request, context)->status;
	};
	http::RequestContext missing;
	missing.admin_actor = web_sso::AdminActor::Missing;
	auto outside = world.admin;
	outside.public_side = true;
	LAPILLI_CHECK_EQ(status("POST", "/v1/admin/management/missions", missing), 401);
	LAPILLI_CHECK_EQ(status("GET", "/v1/admin/management/missions", missing), 200);
	LAPILLI_CHECK_EQ(status("GET", "/v1/admin/management/missions", outside), 403);
	LAPILLI_CHECK_EQ(status("POST", "/v1/management/events", missing, "192.168.0.5"), 403);
	LAPILLI_CHECK_EQ(status("GET", "/v1/autonomous-loop/circuit-breaker", outside), 403);
	LAPILLI_CHECK_EQ(status("GET", "/v1/autonomous-loop/circuit-breaker", missing, "192.168.0.5"), 403);
	world.routes.write_enabled = false;
	for (const auto* target : {"/v1/admin/management/missions", "/v1/management/events", "/v1/management/requests", "/v1/management/acknowledge", "/v1/autonomous-loop/circuit-breaker/trip",
			 "/v1/autonomous-loop/circuit-breaker/reset"}) {
		LAPILLI_CHECK_EQ(status("POST", target, world.admin), 503);
	}
	LAPILLI_CHECK_EQ(status("GET", "/v1/admin/management/deliveries", world.admin), 503);
	LAPILLI_CHECK_EQ(status("GET", "/v1/management/context", world.admin), 200);
	world.call("POST", "/v1/autonomous-loop/circuit-breaker/check", Json{{"source", "actio_sprint"}}, nullptr, 200);
	auto large = request_of("POST", "/v1/autonomous-loop/circuit-breaker/trip");
	large.body.assign(5000, ' ');
	LAPILLI_CHECK_EQ(http::handle_management(world.routes, large, world.admin)->status, 413);
	LAPILLI_CHECK(!http::handle_management(world.routes, request_of("GET", "/v1/managements"), world.admin).has_value());
}

LAPILLI_TEST("Discord のカードは 1 枚を書き換え続け、ボタンは権限のある人だけ") {
	World world;
	world.seed();
	const auto id = world.submit("g1", "spec");
	const std::string guild = "100000000000000001";
	Json channels = Json::array({Json{{"id", "100000000000000010"}, {"type", 0}, {"name", "cdgd管理"}, {"parent_id", "100000000000000020"}}});
	std::vector<std::string> calls;
	std::vector<Json> bodies;
	bool lost = false;	//カードが消された
	const auto rest = std::make_shared<const notify::DiscordRest>([] {
		notify::DiscordRestConfig config;
		config.token = "t";
		return config;
	}(), [&](const lapilli::http::ClientRequest& request) {
		calls.push_back(request.method + " " + request.url.substr(notify::kDiscordApiBase.size()));
		bodies.push_back(request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body));
		lapilli::http::ClientResponse response;
		response.status = 200;
		response.body = R"({"id":"900000000000000001"})";
		if (request.method == "GET") response.body = lapilli::json::stringify(channels);
		if (lost && calls.back().find("/messages/") != std::string::npos) {
			response.status = 404;
			response.body = R"({"code":10008,"message":"Unknown Message"})";
		}
		return response;
	});
	std::optional<std::string> saved;
	std::vector<Json> answers;
	management::DiscordCardsDeps deps;
	deps.service = world.service.get();
	deps.guild.emplace(rest, guild);
	deps.saved_channel = [&] { return saved; };
	deps.save_channel = [&](const std::string& channel) { saved = channel; };
	deps.allowed = [](const std::string& user) { return user == "5"; };
	deps.responder.callback = [&](const notify::ComponentInteraction&, const Json& body) { answers.push_back(body); };
	deps.responder.follow_up = [&](const notify::ComponentInteraction&, const Json& body) { answers.push_back(body); };
	deps.log = [](const std::string& line) { std::cerr << line << "\n"; };
	management::DiscordCards cards(std::move(deps));
	cards.deliver();
	LAPILLI_CHECK_EQ(calls.size(), 3U);	//一覧・カテゴリの外へ・投稿
	LAPILLI_CHECK_EQ(calls[1], std::string("PATCH /channels/100000000000000010"));
	LAPILLI_CHECK(bodies[1].at("parent_id").is_null());
	LAPILLI_CHECK(bodies[2].at("enforce_nonce") == true && bodies[2].at("nonce").is_string());
	LAPILLI_CHECK(saved == "100000000000000010");
	cards.deliver();
	LAPILLI_CHECK_EQ(calls.size(), 3U);

	notify::ComponentInteraction press;
	press.guild_id = guild;
	press.channel_id = *saved;
	press.user_id = "6";
	press.custom_id = "mgmt:" + id + ":approve";
	LAPILLI_CHECK(cards.press(press));
	LAPILLI_CHECK(answers.back().at("data").at("content") == "この依頼を操作する権限がありません。");
	LAPILLI_CHECK(world.row(id).at("state") == "waiting_human");
	press.user_id = "5";
	LAPILLI_CHECK(cards.press(press));
	LAPILLI_CHECK(answers.back().at("type") == 6);
	LAPILLI_CHECK(world.row(id).at("state") == "queued" && world.row(id).at("human_note") == "approve by discord:5");
	LAPILLI_CHECK(cards.press(press));	//もう一度押しても進まない
	LAPILLI_CHECK(answers.back().at("content").get<std::string>().starts_with("操作できませんでした: Error: 状態 queued"));
	press.custom_id = "mgmt:x:approve";
	LAPILLI_CHECK(cards.press(press) && answers.back().at("data").at("content") == "不正なボタンです。");
	press.custom_id = "sd:x";
	LAPILLI_CHECK(!cards.press(press));
	lost = true;
	cards.deliver();
	LAPILLI_CHECK(calls.back().starts_with("POST ") && calls[calls.size() - 2].starts_with("PATCH "));
}
