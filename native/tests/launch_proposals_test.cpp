// Domain: governance
// P9 の 8 段め (計画の決定 70): 起動の提案・本人の券・端末の鍵・本人の入口・朝のまとめに同じ手順を流して、応答・台帳に積む依頼文・
// Actio に作るタスク・表の形が TS 版 (native/parity/tools/launch-proposals.mjs) と同じかを見る。管制カード・旗・まとめの出し方は C++ 版だけのテストで見る。
#include "control_cards/schema.hpp"
#include "http/not_ported_routes.hpp"
#include "http/owner_entry_routes.hpp"
#include "http/proposal_routes.hpp"
#include "proposals/cards.hpp"
#include "proposals/digest.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

#include <lapilli/text.hpp>

#include <cstdio>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Fixture {
	Json data = load_fixture("launch-proposals.json");
	std::int64_t now = 1;
	int issued = 0;
	int tasks = 0;
	bool ledger = true;
	bool actio = true;
	int changes = 0;
	Json briefs = Json::array();
	Json notices = Json::array();
	Json created = Json::array();
	std::vector<federation::TaskApproval> approvals;
	TempDb files;
	std::unique_ptr<org::Store> store;
	std::unique_ptr<projects::ProjectCodesRepository> projects;
	std::unique_ptr<proposals::Service> service;
	std::unique_ptr<proposals::DeviceKeys> keys;
	std::unique_ptr<proposals::Once> once;
	http::ProposalRouteDeps routes;
	http::OwnerEntryRouteDeps entry;

	Fixture() {
		auto project_db = files.open();
		projects::ensure_project_codes_schema(project_db);
		projects = std::make_unique<projects::ProjectCodesRepository>(std::move(project_db));
		for (const auto& row : data.at("projects")) projects->register_project({row.at("code").get<std::string>(), row.at("project").get<std::string>(), row.at("repo_path").get<std::string>(), std::nullopt, "test"}, 1);
		auto db = files.open();
		proposals::ensure_schema(db);
		store = std::make_unique<org::Store>(std::move(db), proposals::integer_columns());
		const org::Clock clock{[this] { return now; }, [this] {
			char text[40];
			++issued;
			std::snprintf(text, sizeof text, "%08d-0000-4000-8000-%012d", issued, issued);
			return std::string(text);
		}};
		proposals::ServicePorts ports;
		ports.submit = [this](const std::string& project, const std::string& provider, const std::string& brief, const federation::TaskApproval& approval) {
			approvals.push_back(approval);
			if (!ledger) throw std::runtime_error("the federation task ledger is not available");
			briefs.push_back(Json{{"project", project}, {"provider", provider}, {"brief", brief}});
			return "task-" + std::to_string(++tasks);
		};
		ports.project_code = [this](const std::string& name) -> std::optional<std::string> {
			for (const auto& row : projects->list()) {
				if (row.code == name || row.project == name) return row.code;
			}
			return std::nullopt;
		};
		ports.changed = [this] { ++changes; };
		service = std::make_unique<proposals::Service>(*store, clock, std::move(ports));
		keys = std::make_unique<proposals::DeviceKeys>(*store, clock, [this](const std::string& text) { notices.push_back(text); });
		once = std::make_unique<proposals::Once>(*service);
		routes = {true, service.get(), keys.get()};
		entry.write_enabled = true;
		entry.widget_token = data.at("tokens").at("widget").get<std::string>();
		entry.remote_token = data.at("tokens").at("remote").get<std::string>();
		entry.service = service.get();
		entry.device_keys = keys.get();
		entry.once = once.get();
		entry.projects = projects.get();
		entry.create_task = [this](const http::OwnerTask& task) {
			if (!actio) throw std::runtime_error("Actio is down");
			created.push_back(Json{{"repo_path", task.repo_path}, {"source_ref", task.source_ref}, {"title", task.title}, {"body", task.body}, {"kind", task.kind}, {"due_at", org::or_null(task.due_at)}});
			return http::OwnerTaskCreated{"actio:t-" + std::to_string(created.size()), task.repo_path, "pending"};
		};
		entry.federation_task = [](const std::string& id) -> std::optional<Json> { return id == "task-1" ? std::optional(Json{{"task_id", id}, {"state", "queued"}}) : std::nullopt; };
	}

	lapilli::http::ServerResponse call(const std::string& method, const std::string& target, const std::string& body = {}, const Json& headers = Json::object(), const std::string& remote = "127.0.0.1") {
		lapilli::http::ServerRequest request;
		const auto mark = target.find('?');
		request.method = method;
		request.target = target;
		request.path = target.substr(0, mark);
		if (mark != std::string::npos) request.query = target.substr(mark + 1);
		request.body = body;
		request.remote_address = remote;
		for (const auto& [name, value] : headers.items()) lapilli::http::set_header(request.headers, name, value.get<std::string>());
		http::RequestContext context;
		const auto token = request.header("x-concordia-admin-token");
		context.admin_actor = web_sso::decide_admin_actor(token ? std::optional(std::string(*token)) : std::nullopt, data.at("tokens").at("admin").get<std::string>());
		if (auto answer = http::handle_proposals(routes, request, context)) return *answer;
		if (auto answer = http::handle_owner_entry(entry, request, context)) return *answer;
		return http::handle_not_ported(request).value_or(lapilli::http::ServerResponse::json(404, R"({"error":"no route"})"));
	}
	std::pair<int, std::string> error(const std::string& method, const std::string& target, const std::string& body = {}, const Json& headers = Json::object()) {
		const auto response = call(method, target, body, headers);
		const auto parsed = lapilli::json::parse(response.body);
		return {response.status, parsed.at("error").is_string() ? parsed.at("error").get<std::string>() : parsed.at("error").value("code", std::string())};
	}
	Json admin() const { return Json{{"x-concordia-admin-token", data.at("tokens").at("admin")}}; }
	std::string propose(const std::string& kind, const std::string& key, const std::string& title, const std::optional<std::string>& project = "Cc") {
		proposals::Draft draft;
		draft.kind = kind;
		draft.source_key = key;
		draft.title = title;
		draft.body = "本文";
		draft.project = project;
		return service->create(draft).proposal.at("id").get<std::string>();
	}
};

//C++ 版で変えた所を TS 版の形に戻す: 実行先の名前と、進み具合に足した task
void as_ts(Json& value) {
	if (!value.is_structured()) return;
	for (auto& item : value) as_ts(item);
	if (!value.is_object()) return;
	if (value.contains("kind") && value.at("kind") == Json("hq-pc")) value["label"] = "本社 PC (hq-pc)";
	if (value.contains("proposal") && value.contains("session")) value.erase("task");
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
	for (auto at = text.find(from); !from.empty() && at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
	return text;
}

} // namespace

LAPILLI_TEST("起動の提案と本人の入口の応答は TS 版と同じ") {
	Fixture f;
	std::vector<std::string> issued;	//<key-N> の中身
	const auto swap = [&](std::string text, bool show) {
		for (std::size_t i = 0; i < issued.size(); ++i) {
			const auto label = "<key-" + std::to_string(i + 1) + ">";
			text = show ? replaced(text, label, issued[i]) : replaced(text, issued[i], label);
		}
		return text;
	};
	for (const auto& step : f.data.at("steps")) {
		f.now = step.at("at").get<std::int64_t>();
		f.ledger = step.value("ledger", true);
		f.actio = step.value("actio", true);
		if (f.now > f.data.at("expired").at("at").get<std::int64_t>()) {
			f.now = f.data.at("expired").at("at").get<std::int64_t>() - 1;
			LAPILLI_CHECK_EQ(f.service->expire(), f.data.at("expired").at("early").get<std::int64_t>());
			++f.now;
			LAPILLI_CHECK_EQ(f.service->expire(), f.data.at("expired").at("late").get<std::int64_t>());
			f.now = step.at("at").get<std::int64_t>();
		}
		std::string body;
		if (step.contains("body")) body = step.at("body").is_string() ? step.at("body").get<std::string>() : lapilli::json::stringify(step.at("body"));
		auto headers = step.at("headers");
		for (auto& value : headers) value = swap(value.get<std::string>(), true);
		const auto target = step.at("target").get<std::string>();
		const auto response = f.call(step.at("method").get<std::string>(), target, body, headers);
		const auto raw = lapilli::json::parse(response.body);
		if (raw.contains("device_key")) issued.push_back(raw.at("device_key").get<std::string>());
		auto actual = lapilli::json::parse(swap(response.body, false));
		as_ts(actual);
		const auto what = std::to_string(f.now) + " " + step.at("method").get<std::string>() + " " + target + " " + body.substr(0, 200);
		LAPILLI_CHECK(same(actual, step.at("response"), what));
		LAPILLI_CHECK_EQ(response.status, step.at("status").get<int>());
	}
	LAPILLI_CHECK_EQ(issued.size(), 2u);
	LAPILLI_CHECK(same(f.briefs, f.data.at("briefs"), "台帳に積む依頼"));
	LAPILLI_CHECK(same(f.notices, f.data.at("notices"), "端末の鍵の知らせ"));
	LAPILLI_CHECK(same(f.created, f.data.at("created"), "Actio のタスク"));
}

LAPILLI_TEST("司令塔への依頼文と設定の値の読み方は TS 版と同じ") {
	const auto data = load_fixture("launch-proposals.json");
	for (const auto& entry : data.at("prompts")) {
		LAPILLI_CHECK_EQ(proposals::commander_prompt(entry.at("input").at("stages").get<std::vector<std::string>>(), entry.at("input")), entry.at("text").get<std::string>());
	}
	for (const auto& entry : data.at("days")) LAPILLI_CHECK(same(proposals::expire_days(org::text_of(entry, "value")), entry.at("days"), "日数 " + entry.dump()));
	for (const auto& entry : data.at("hours")) LAPILLI_CHECK(same(proposals::digest_hour(org::text_of(entry, "value")), entry.at("hour"), "時刻 " + entry.dump()));
}

LAPILLI_TEST("朝のまとめの判断・文・材料は TS 版と同じ") {
	Fixture f;
	for (const auto& entry : f.data.at("decisions")) {
		const auto skip = proposals::digest_skip({entry.at("date").get<std::string>(), entry.at("hour").get<int>()}, 8, entry.at("pending").get<std::int64_t>(), org::text_of(entry, "last_sent"), entry.at("quiet").get<bool>());
		LAPILLI_CHECK(same(org::or_null(skip), entry.at("skip"), entry.dump()));
	}
	for (const auto& entry : f.data.at("digests")) {
		proposals::DigestItems items;
		for (const auto& item : entry.at("items")) items.items.emplace_back(item.at(0).get<std::string>(), item.at(1).get<std::string>());
		for (const auto& [kind, count] : entry.at("counts").items()) items.counts.emplace_back(kind, count.get<std::int64_t>());
		LAPILLI_CHECK_EQ(proposals::render_digest(items, "2026-12-24", entry.at("url").get<std::string>()), entry.at("text").get<std::string>());
	}
	const auto& morning = f.data.at("morning");
	for (const auto& row : morning.at("rows")) {
		f.now = row.at("at").get<std::int64_t>();
		(void)f.propose(row.at("kind").get<std::string>(), row.at("source_key").get<std::string>(), row.at("title").get<std::string>());
	}
	const auto read = proposals::digest_items(*f.store, morning.at("at").get<std::int64_t>(), 5);
	Json items = Json::array();
	for (const auto& [kind, title] : read.items) items.push_back(Json::array({kind, title}));
	Json counts = Json::object();
	for (const auto& [kind, count] : read.counts) counts[kind] = count;
	LAPILLI_CHECK(same(items, morning.at("items"), "題名"));
	LAPILLI_CHECK(same(counts, morning.at("counts"), "件数"));
}

LAPILLI_TEST("起動の提案の表の形は TS 版の移行の後と同じ") {
	Fixture f;
	auto db = f.files.open();
	proposals::ensure_schema(db);	//2 回めも通る
	for (const auto& [table, columns] : f.data.at("tables").items()) {
		Json actual = Json::array();
		auto info = db.prepare("PRAGMA table_info(" + table + ")");
		info.for_each([&](const lapilli::sqlite::Statement& row) {
			actual.push_back(Json{{"name", row.column_text(1)}, {"type", row.column_text(2)}, {"notnull", row.column_int64(3)},
				{"dflt_value", row.column_is_null(4) ? Json(nullptr) : Json(row.column_text(4))}, {"pk", row.column_int64(5)}});
		});
		LAPILLI_CHECK(same(actual, columns, table));
	}
}

LAPILLI_TEST("朝のまとめは 1 日 1 回だけ出し、控えられなければ次を出さない") {
	Fixture f;
	std::vector<std::string> posted;
	std::optional<std::string> saved;
	bool post_ok = false;
	bool save_ok = false;
	proposals::DigestPorts ports;
	ports.hour = [] { return 0; };
	ports.last_sent = [&] { return saved; };
	ports.save_sent = [&](const std::string& date) {
		if (!save_ok) throw std::runtime_error("disk full");
		saved = date;
	};
	ports.post = [&](const std::string& text) {
		if (post_ok) posted.push_back(text);
		return post_ok;
	};
	ports.is_quiet = [](std::int64_t) { return false; };
	ports.control_url = "http://127.0.0.1:1/control";
	proposals::MorningDigest digest(*f.store, ports);
	f.now = 1798070400000;
	LAPILLI_CHECK_EQ(digest.tick(f.now), "no_proposals");
	(void)f.propose("owner-task", "k1", "朝の題");
	LAPILLI_CHECK_EQ(digest.tick(f.now), "post_failed");
	post_ok = true;
	LAPILLI_CHECK_THROWS(digest.tick(f.now));
	LAPILLI_CHECK_THROWS(digest.tick(f.now));	//出した日を控えるまで、もう 1 通は出さない
	LAPILLI_CHECK_EQ(posted.size(), 1u);
	save_ok = true;
	LAPILLI_CHECK_EQ(digest.tick(f.now), "already_sent_today");
	LAPILLI_CHECK_EQ(digest.tick(f.now + proposals::kDayMs), "sent");
	LAPILLI_CHECK_EQ(posted.size(), 2u);
}

LAPILLI_TEST("確認待ちの提案は管制カードになり、決まれば閉じる") {
	Fixture f;
	auto db = f.files.open();
	control_cards::ensure_schema(db);
	control_cards::ControlCardRepository cards(std::move(db));
	int next = 0;
	const auto sync = [&] { proposals::sync_cards(cards, *f.store, [&] { return "card-" + std::to_string(++next); }, f.now, "https://x/control"); };
	const auto state_of = [&](const char* kind, const char* key) {
		const auto card = cards.find_by_source(kind, key);
		return card ? std::string(control_cards::card_state_name(card->state)) : "none";
	};
	//提案の行を持たない昔のカイゼンのカードは、人が「済み」にするまで残る
	control_cards::CardSourceItem old;
	old.source_kind = "kaizen-proposal";
	old.source_key = "old";
	old.summary = "昔のカイゼン";
	const auto old_id = cards.open("old-card", old, 1).id;
	const auto task = f.propose("owner-task", "t1", "タスク");
	const auto kaizen = f.propose("kaizen-fix", "k1", "カイゼン");
	(void)f.propose("agent-request", "a1", "依頼");
	sync();
	LAPILLI_CHECK_EQ(cards.list_open().size(), 4u);
	const auto card = cards.find_by_source("owner-task", "t1").value();
	LAPILLI_CHECK_EQ(card.summary, "タスク");
	LAPILLI_CHECK_EQ(card.link.value_or(""), "https://x/control");
	LAPILLI_CHECK_EQ(card.project.value_or(""), "Cc");
	const auto has_proposal = [&](const std::string& key) { return proposals::has_source_key(*f.store, key); };
	const auto kaizen_card = cards.find_by_source("kaizen-proposal", "k1").value().id;
	using Kind = control_cards::HumanCardUpdate::Kind;
	LAPILLI_CHECK(control_cards::mark_card_done(cards, kaizen_card, "me", 2, has_proposal).kind == Kind::not_owned);
	(void)f.service->run(task, Json{{"commander", "claude"}}, proposals::OwnerProof::admin_token);
	(void)f.service->dismiss(kaizen, nullptr);
	sync();
	LAPILLI_CHECK_EQ(state_of("owner-task", "t1"), "closed");
	LAPILLI_CHECK_EQ(state_of("kaizen-proposal", "k1"), "closed");
	LAPILLI_CHECK_EQ(state_of("agent-proposal", "a1"), "open");
	LAPILLI_CHECK_EQ(state_of("kaizen-proposal", "old"), "open");
	LAPILLI_CHECK(control_cards::mark_card_done(cards, old_id, "me", 3, has_proposal).kind == Kind::updated);
	LAPILLI_CHECK(f.changes >= 5);
}

LAPILLI_TEST("旗が切なら書けず、転送された要求と短い鍵は断る") {
	Fixture f;
	const auto id = f.propose("owner-task", "t1", "題");
	f.routes.write_enabled = false;
	f.entry.write_enabled = false;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/launch-proposals", "", f.admin()).status, 200);
	LAPILLI_CHECK(f.error("POST", "/v1/launch-proposals/" + id + "/run", R"({"commander":"claude"})", f.admin()) == (std::pair{503, std::string("launch_proposals_disabled")}));
	LAPILLI_CHECK(f.error("POST", "/v1/instructions/desk-requests", "{}") == (std::pair{503, std::string("launch_proposals_disabled")}));
	const Json remote{{"x-concordia-remote-caller", f.data.at("tokens").at("remote")}};
	LAPILLI_CHECK(f.error("POST", "/v1/remote-owner-entry/instructions", "{}", remote) == (std::pair{503, std::string("launch_proposals_disabled")}));
	f.routes.write_enabled = true;
	LAPILLI_CHECK(f.error("POST", "/v1/instructions/desk-requests", "{}", Json{{"x-forwarded-for", "10.0.0.1"}}) == (std::pair{403, std::string("loopback_required")}));
	LAPILLI_CHECK_EQ(f.call("POST", "/v1/instructions/desk-requests", "{}", Json::object(), "100.64.0.2").status, 403);
	LAPILLI_CHECK(f.error("POST", "/v1/instructions/desk-requests", "not json") == (std::pair{400, std::string("invalid_body")}));
	f.entry.remote_token = std::string(31, 'r');
	LAPILLI_CHECK(f.error("GET", "/v1/remote-owner-entry/progress", "", Json{{"x-concordia-remote-caller", std::string(31, 'r')}}) == (std::pair{403, std::string("remote_caller_token_not_configured")}));
	f.routes.service = nullptr;
	LAPILLI_CHECK(f.error("GET", "/v1/owner-tickets", "", f.admin()) == (std::pair{503, std::string("owner_ticket_unavailable")}));
}

LAPILLI_TEST("進み具合には連合のタスクの状態を添える") {
	Fixture f;
	const auto id = f.propose("owner-task", "t1", "題");
	(void)f.service->run(id, Json{{"commander", "claude"}}, proposals::OwnerProof::admin_token);
	//人が押した実行は、承認の印になって台帳へ渡る。カードの無い所は提案の ID を書く
	LAPILLI_CHECK((f.approvals.at(0) == federation::TaskApproval{"launch-proposal:" + id, federation::ApprovalScope::Other, "この提案を実行する", "admin-token", f.now}));
	const auto noted = f.propose("owner-task", "t2", "題");
	(void)f.service->run(noted, Json{{"commander", "claude"}, {"note", "  表示だけ直す "}}, proposals::OwnerProof::admin_token);
	LAPILLI_CHECK_EQ(f.approvals.at(1).answer, "表示だけ直す");
	const auto response = f.call("GET", "/v1/remote-owner-entry/proposals/" + id, "", Json{{"x-concordia-remote-caller", f.data.at("tokens").at("remote")}});
	const auto body = lapilli::json::parse(response.body);
	LAPILLI_CHECK_EQ(body.at("proposal").at("launched_session_id").get<std::string>(), "federation:task-1");
	LAPILLI_CHECK_EQ(body.at("task").at("state").get<std::string>(), "queued");
}

LAPILLI_TEST("受け手が読めない長さの依頼は、承認を使う前に断る。短くすれば動く") {
	Fixture f;
	proposals::Draft draft;
	draft.kind = "owner-task";
	draft.source_key = "t1";
	draft.title = "題";
	draft.body = std::string(7000, 'x');
	draft.project = "Cc";
	const auto id = f.service->create(draft).proposal.at("id").get<std::string>();
	const auto run = [&](const std::string& note) { return f.error("POST", "/v1/launch-proposals/" + id + "/run", Json{{"commander", "claude"}, {"note", note}}.dump(), f.admin()); };
	LAPILLI_CHECK(run(std::string(1900, 'y')) == (std::pair{400, std::string("launch_brief_too_long")}));
	LAPILLI_CHECK(f.briefs.empty());
	LAPILLI_CHECK_EQ(f.service->run(id, Json{{"commander", "claude"}, {"note", "短く"}}, proposals::OwnerProof::admin_token).task_id.value_or(""), std::string("task-1"));
	LAPILLI_CHECK_EQ(f.briefs.size(), std::size_t{1});
}
