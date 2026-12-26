// Domain: request-desk
// P7h: 依頼窓口の判断・保存・受付と人の操作・振り分け (台帳)・依頼のカード・Discord の窓口。
// 期待値は TS 版 (src/desk/desk-request-policy.ts・routing-policy.ts・discord/desk-notices.ts・desk/repository.ts・
// desk/service.ts・control-cards/sources.ts) を native/parity/tools/desk.mjs で動かして書き出したもの
// (native/parity/fixtures/desk.json)。同じ入力で C++ 版の答えが同じかを見る。
// 台帳への積み方 (DeskRouter・decide_ledger_step)・カードの同期・Discord の窓口・discord_config の比べて書く操作は
// C++ 版だけのテスト (TS 版はセッションを起こすので突き合わせない、計画の推奨 C3・決定 44)
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "desk/cards.hpp"
#include "desk/discord.hpp"
#include "desk/router.hpp"
#include "desk/service.hpp"
#include "notify/discord_config.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <fstream>
#include <iostream>
#include <sstream>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using namespace concordia::desk;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/desk.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

//同じ DB を複数の接続で開く (repository は接続を持つ)。テストの間だけの場所
struct TempDb {
	std::string dir;
	std::string path;
	TempDb() {
		char pattern[] = "/tmp/concordia-p7h-desk-XXXXXX";
		dir = mkdtemp(pattern);
		path = dir + "/cc.db";
	}
	~TempDb() { std::filesystem::remove_all(dir); }
	Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return Database::open(path, options);
	}
};

std::optional<std::string> opt_text(const Json& value, const char* key) {
	if (!value.contains(key) || !value.at(key).is_string()) return std::nullopt;
	return value.at(key).get<std::string>();
}

Json nullable(const std::optional<std::string>& v) { return v ? Json(*v) : Json(nullptr); }

std::string repeat(std::string_view unit, std::size_t count) {
	std::string out;
	for (std::size_t i = 0; i < count; ++i) out += unit;
	return out;
}

const std::string kEmoji = "\xF0\x9F\x98\x80";	//U+1F600 (UTF-16 で 2 単位)

std::vector<DeskProject> fixture_projects() {
	std::vector<DeskProject> out;
	for (const auto& p : fixture().at("routing").at("projects")) {
		out.push_back({p.at("code").get<std::string>(), p.at("name").get<std::string>(), p.at("repoPath").get<std::string>()});
	}
	return out;
}

//fixture の service の row と同じ形
Json row_json(const std::optional<DeskRequest>& r) {
	if (!r) return nullptr;
	return Json{{"id", r->id}, {"request_key", r->request_key}, {"origin", r->origin}, {"requester", r->requester}, {"provider", r->provider},
		{"body", r->body}, {"state", desk_state_name(r->state)}, {"spawn_id", nullable(r->spawn_id)}, {"error", nullable(r->error)},
		{"created_at", r->created_at}, {"updated_at", r->updated_at}, {"revision", r->revision}, {"routing_enabled", r->routing_enabled},
		{"requested_project", nullable(r->requested_project)}, {"project_code", nullable(r->project_code)},
		{"task_reference", nullable(r->task_reference)}, {"routing_issue", nullable(r->routing_issue)}, {"delivery", nullable(r->delivery)},
		{"retry_at", r->retry_at}};
}

//fixture の transition の patch (TS 版の DeskRequestPatch の JSON) を読む
DeskRequestPatch patch_of(const Json& j) {
	DeskRequestPatch patch;
	for (auto it = j.begin(); it != j.end(); ++it) {
		const auto value = it->is_null() ? std::optional<std::string>() : std::optional<std::string>(it->get<std::string>());
		if (it.key() == "state") patch.state = parse_desk_state(*value);
		else if (it.key() == "spawn_id") patch.spawn_id = value;
		else if (it.key() == "error") patch.error = value;
		else if (it.key() == "routing_issue") patch.routing_issue = value;
		else throw std::runtime_error("unknown patch key " + it.key());
	}
	return patch;
}

DeskRequest sample_request() {
	DeskRequest r;
	r.id = "0123456789abcdef";
	r.request_key = "web:abcdefgh";
	r.origin = "web";
	r.requester = "web";
	r.provider = "claude";
	r.body = "依頼の本文";
	r.created_at = 1;
	r.updated_at = 1;
	r.routing_enabled = 1;
	return r;
}

} // namespace

// ---- 純関数 (TS 版と突き合わせ) ----

LAPILLI_TEST("受付キーは TS 版と同じ") {
	const auto& policy = fixture().at("policy");
	for (const auto& c : policy.at("web_request_key")) {
		LAPILLI_CHECK(same(nullable(web_request_key(c.at("id").get<std::string>())), c.at("key"), "web_request_key"));
	}
	for (const auto& c : policy.at("discord_request_key")) {
		LAPILLI_CHECK(same(nullable(discord_request_key(c.at("guild").get<std::string>(), c.at("message").get<std::string>())), c.at("key"),
			"discord_request_key"));
	}
	for (const auto& c : policy.at("origin_of_request_key")) {
		LAPILLI_CHECK(same(nullable(origin_of_request_key(c.at("key").get<std::string>())), c.at("origin"), "origin_of_request_key"));
	}
}

LAPILLI_TEST("投稿の読み方と本文の検査は TS 版と同じ") {
	const auto& policy = fixture().at("policy");
	for (const auto& c : policy.at("parse_desk_message")) {
		const auto parsed = parse_desk_message(c.at("text").get<std::string>());
		LAPILLI_CHECK(same(Json{{"provider", parsed.provider}, {"body", parsed.body}}, c.at("result"), "parse_desk_message " + c.at("text").get<std::string>()));
	}
	LAPILLI_CHECK(!desk_body_problem(" " + repeat("a", kDeskBodyMaxChars) + " "));
	LAPILLI_CHECK_EQ(desk_body_problem(repeat("a", kDeskBodyMaxChars + 1)).value_or(""), std::string("依頼は 7000 文字以内で書いてください"));
	LAPILLI_CHECK(desk_body_problem(repeat(kEmoji, kDeskBodyMaxChars / 2 + 1)).has_value());	//受け手と同じ数え方 (JS の長さ)
	for (const auto& c : policy.at("desk_body_problem")) {
		if (c.at("body_length") >= 16000) continue;	//上限は C++ 版で縮めた (受け手が読める長さ)
		std::string body;
		if (c.at("body").is_string()) {
			body = c.at("body").get<std::string>();
		} else {
			const auto length = c.at("body_length").get<std::size_t>();
			if (c.at("kind") == "emoji") body = repeat(kEmoji, length / 2);
			else if (length == 16002) body = " " + repeat("a", 16000) + " ";
			else body = repeat("a", length);
		}
		LAPILLI_CHECK(same(nullable(desk_body_problem(body)), c.at("problem"), "desk_body_problem " + std::to_string(c.at("body_length").get<int>())));
	}
}

LAPILLI_TEST("状態遷移と再送の判定は TS 版と同じ") {
	const auto& policy = fixture().at("policy");
	for (const auto& c : policy.at("can_transition")) {
		const auto from = parse_desk_state(c.at("from").get<std::string>());
		const auto to = parse_desk_state(c.at("to").get<std::string>());
		LAPILLI_CHECK(from && to);
		LAPILLI_CHECK_EQ(can_transition(*from, *to), c.at("ok").get<bool>());
	}
	for (const auto& c : policy.at("is_terminal")) {
		LAPILLI_CHECK_EQ(is_terminal(*parse_desk_state(c.at("state").get<std::string>())), c.at("terminal").get<bool>());
	}
	for (const auto& c : policy.at("decide_submission")) {
		std::optional<DeskRequest> existing;
		if (!c.at("existing").is_null()) {
			existing = DeskRequest{};
			existing->body = c.at("existing").at("body").get<std::string>();
			existing->provider = c.at("existing").at("provider").get<std::string>();
			existing->requested_project = opt_text(c.at("existing"), "requested_project");
		}
		const auto& in = c.at("incoming");
		const auto decision = decide_submission(existing ? &*existing : nullptr, in.at("body").get<std::string>(), in.at("provider").get<std::string>(),
			opt_text(in, "project"));
		LAPILLI_CHECK_EQ(std::string(submit_decision_name(decision)), c.at("decision").get<std::string>());
	}
}

LAPILLI_TEST("対象プロジェクトの決め方と Actio タスクの題は TS 版と同じ") {
	const auto projects = fixture_projects();
	for (const auto& c : fixture().at("routing").at("resolve")) {
		const auto project = resolve_desk_project(c.at("body").get<std::string>(), projects, opt_text(c, "override"));
		LAPILLI_CHECK(same(project ? Json(project->code) : Json(nullptr), c.at("code"), "resolve " + c.at("body").get<std::string>()));
	}
	for (const auto& c : fixture().at("routing").at("task_title")) {
		LAPILLI_CHECK(same(Json(desk_task_title(c.at("body").get<std::string>())), c.at("title"), "task_title"));
	}
}

LAPILLI_TEST("スレッドの名前と知らせの文面は TS 版と同じ") {
	const auto& notices = fixture().at("notices");
	for (const auto& c : notices.at("thread_name")) {
		auto r = sample_request();
		r.id = c.at("id").get<std::string>();
		r.body = c.at("body").get<std::string>();
		//TS 版がサロゲートの組の途中で切った半分 (fixture では U+FFFD) は、C++ 版は組ごと落とす
		auto expected = c.at("name").get<std::string>();
		for (auto at = expected.find("\xEF\xBF\xBD"); at != std::string::npos; at = expected.find("\xEF\xBF\xBD")) expected.erase(at, 3);
		LAPILLI_CHECK(same(Json(desk_thread_name(r)), Json(expected), "thread_name"));
	}
	for (const auto& c : notices.at("accepted")) {
		auto r = sample_request();
		r.routing_enabled = c.at("routing_enabled").get<std::int64_t>();
		LAPILLI_CHECK(same(Json(accepted_notice(r, "https://cc.example.com/desk?request=" + r.id)), c.at("text"), "accepted"));
	}
	for (const auto& c : notices.at("state")) {
		auto r = sample_request();
		const auto& in = c.at("request");
		r.state = *parse_desk_state(in.at("state").get<std::string>());
		r.error = opt_text(in, "error");
		r.routing_issue = opt_text(in, "routing_issue");
		r.task_reference = opt_text(in, "task_reference");
		LAPILLI_CHECK(same(nullable(state_notice(r)), c.at("text"), "state " + in.dump()));
	}
	for (const auto& c : notices.at("card")) {
		const auto& card = c.at("card");
		LAPILLI_CHECK(same(Json(card_notice(c.at("kind").get<std::string>(), card.at("card_kind") == "human_action", card.at("summary").get<std::string>(),
						  opt_text(card, "link"))),
			c.at("text"), "card notice"));
	}
}

// ---- 保存の形 ----

LAPILLI_TEST("表の形は TS 版の移行 156・162 と同じ") {
	auto db = memory_db();
	ensure_desk_schema(db);
	ensure_desk_schema(db);	//2 度目は確かめるだけ
	Json columns = Json::array();
	auto s = db.prepare("SELECT cid, name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('desk_requests')");
	s.for_each([&](const lapilli::sqlite::Statement& row) {
		const auto name = row.column_optional<std::string>(1).value_or("");
		if (name == "requester_trusted") return;	//C++ 版で足した列
		const auto dflt = row.column_optional<std::string>(4);
		columns.push_back(Json{{"cid", row.column_optional<std::int64_t>(0).value_or(0)}, {"name", name},
			{"type", row.column_optional<std::string>(2).value_or("")}, {"notnull", row.column_optional<std::int64_t>(3).value_or(0)},
			{"dflt_value", dflt ? Json(*dflt) : Json(nullptr)}, {"pk", row.column_optional<std::int64_t>(5).value_or(0)}});
	});
	LAPILLI_CHECK(same(columns, fixture().at("schema").at("columns"), "columns"));
	Json indexes = Json::array();
	auto i = db.prepare("SELECT name FROM sqlite_master WHERE type = 'index' AND tbl_name = 'desk_requests' AND name NOT LIKE 'sqlite_autoindex%' ORDER BY name");
	i.for_each([&](const lapilli::sqlite::Statement& row) { indexes.push_back(row.column_text(0)); });
	LAPILLI_CHECK(same(indexes, fixture().at("schema").at("indexes"), "indexes"));
}

LAPILLI_TEST("表の形: 列が足りなければ断り、requester_trusted だけは足す") {
	{
		auto db = memory_db();
		db.exec("CREATE TABLE desk_requests (id TEXT PRIMARY KEY, request_key TEXT)");
		bool threw = false;
		try {
			ensure_desk_schema(db);
		} catch (const DeskSchemaError& e) {
			threw = std::string(e.what()).find("desk_requests lacks columns") != std::string::npos;
		}
		LAPILLI_CHECK(threw);
	}
	{
		//TS 版の移行の後の表 (requester_trusted なし) には列を足す
		auto db = memory_db();
		ensure_desk_schema(db);
		db.exec("ALTER TABLE desk_requests DROP COLUMN requester_trusted");
		ensure_desk_schema(db);
		const auto columns = db.table_columns("desk_requests");
		LAPILLI_CHECK(std::find(columns.begin(), columns.end(), "requester_trusted") != columns.end());
	}
}

// ---- 受付と人の操作 (TS 版 DeskService と突き合わせ) ----

LAPILLI_TEST("受付と人の操作は TS 版 DeskService と同じ (台本)") {
	auto db = memory_db();
	ensure_desk_schema(db);
	DeskRepository repo(std::move(db));
	std::int64_t now = 1000;
	int seq = 0;
	bool enabled = true;
	const auto projects = fixture_projects();
	DeskService service(repo, {[&] { return now; }, [&] { return "req-" + std::to_string(++seq); }, [&] { return enabled; }, [&] { return projects; }, {}});
	std::size_t index = 0;
	for (const auto& step : fixture().at("service")) {
		const auto op = step.at("op").get<std::string>();
		const auto what = "service step " + std::to_string(index++) + " " + op;
		if (op == "submit") {
			const auto& in = step.at("input");
			//TS 版の fixture は無効化を submit の前後で切り替える (index 8・9 が止めている間)
			enabled = !(index == 9 || index == 10);
			SubmitDeskInput input;
			input.request_key = in.at("requestKey").get<std::string>();
			input.requester = in.at("requester").get<std::string>();
			input.provider = in.at("provider").get<std::string>();
			input.body = in.at("body").get<std::string>();
			input.project = opt_text(in, "project");
			const auto outcome = service.submit(input);
			LAPILLI_CHECK(same(Json(submit_kind_name(outcome.kind)), step.at("kind"), what));
			LAPILLI_CHECK(same(outcome.problem.empty() ? Json(nullptr) : Json(outcome.problem), step.at("problem"), what));
			LAPILLI_CHECK(same(row_json(outcome.request), step.at("request"), what));
			now += 10;
		} else if (op == "selectProject") {
			enabled = true;
			LAPILLI_CHECK(same(row_json(service.select_project(step.at("id").get<std::string>(), step.at("code").get<std::string>())), step.at("request"), what));
			now += 10;
		} else if (op == "retryLaunch") {
			auto expected = step.at("request");
			//C++ 版の積み直しは台帳のタスク ID (spawn_id) を空にする (決定 44)
			if (expected.is_object()) expected["spawn_id"] = nullptr;
			LAPILLI_CHECK(same(row_json(service.retry_launch(step.at("id").get<std::string>())), expected, what));
			now += 10;
		} else if (op == "transition") {
			const auto current = repo.find(step.at("id").get<std::string>());
			LAPILLI_CHECK(current.has_value());
			LAPILLI_CHECK(same(row_json(repo.transition(*current, patch_of(step.at("patch")), now)), step.at("request"), what));
			now += 10;
		} else if (op == "list") {
			const auto rows = step.at("limit").is_null() ? service.list() : service.list(step.at("limit").get<std::int64_t>());
			Json ids = Json::array();
			for (const auto& r : rows) ids.push_back(r.id);
			LAPILLI_CHECK(same(ids, step.at("ids"), what));
		} else if (op == "routingIssues") {
			Json ids = Json::array();
			for (const auto& r : repo.routing_issues()) ids.push_back(r.id);
			LAPILLI_CHECK(same(ids, step.at("ids"), what));
		} else {
			LAPILLI_CHECK(false);
		}
	}
}

LAPILLI_TEST("claim は台帳の貸出の持ち主と照らす") {
	auto db = memory_db();
	ensure_desk_schema(db);
	DeskRepository repo(std::move(db));
	std::optional<std::string> holder;
	DeskService service(repo, {[] { return std::int64_t{10}; }, [] { return std::string("req-1"); }, [] { return true; },
								  [] { return std::vector<DeskProject>{}; }, [&](const std::string& task) { return task == "task-9" ? holder : std::nullopt; }});
	SubmitDeskInput input;
	input.request_key = "web:abcdefgh-1";
	input.requester = "web";
	input.provider = "claude";
	input.body = "依頼";
	input.trusted = true;
	const auto created = service.submit(input);
	LAPILLI_CHECK(created.kind == SubmitDeskOutcome::Kind::created);
	LAPILLI_CHECK(created.request->requester_trusted);
	auto current = *repo.find("req-1");
	DeskRequestPatch patch;
	patch.state = DeskState::launching;
	patch.spawn_id = std::optional<std::string>("task-9");
	patch.task_reference = std::optional<std::string>("actio:t1");
	current = *repo.transition(current, patch, 11);
	DeskRequestPatch run;
	run.state = DeskState::running;
	repo.transition(current, run, 12);
	//貸出の持ち主がいない・違うランナーなら断る
	LAPILLI_CHECK(!service.claim("req-1", "runner-1"));
	holder = "runner-2";
	LAPILLI_CHECK(!service.claim("req-1", "runner-1"));
	holder = "runner-1";
	const auto claimed = service.claim("req-1", "runner-1");
	LAPILLI_CHECK(claimed.has_value());
	LAPILLI_CHECK(claimed->task_reference == std::optional<std::string>("actio:t1"));
	LAPILLI_CHECK(!service.claim("missing", "runner-1"));
}

// ---- 依頼のカードの元 (TS 版 sources.ts と突き合わせ) ----

LAPILLI_TEST("依頼のカードの元は TS 版 sources.ts と同じ") {
	std::vector<DeskRequest> issues;
	const auto add = [&](const char* id, const char* issue, std::optional<std::string> error, std::optional<std::string> project, std::int64_t created) {
		DeskRequest r;
		r.id = id;
		r.routing_issue = std::string(issue);
		r.error = std::move(error);
		r.project_code = std::move(project);
		r.created_at = created;
		issues.push_back(r);
	};
	add("r1", "project", std::nullopt, std::nullopt, 5);
	add("r 2", "launch", std::string("失敗"), std::string("Cc"), 6);
	add("r3", "delivery", std::string("確かめる"), std::string("Ac"), 7);
	const auto web_url = [](const std::string& path) { return "https://cc.example.com" + path; };
	for (const auto& reading : fixture().at("card_sources")) {
		Json items = Json::array();
		for (const auto& r : issues) {
			const auto item = desk_card_item(r, web_url);
			if (item.source_kind != reading.at("kind").get<std::string>()) continue;
			items.push_back(Json{{"source_kind", item.source_kind}, {"source_key", item.source_key}, {"session_id", nullable(item.session_id)},
				{"summary", item.summary}, {"project", nullable(item.project)}, {"raised_at", item.raised_at}, {"link", nullable(item.link)}});
		}
		LAPILLI_CHECK(same(items, reading.at("items"), reading.at("kind").get<std::string>()));
	}
}

// ---- 台帳への積み方 (C++ 版) ----

LAPILLI_TEST("台帳の状態を依頼へ写す") {
	auto r = sample_request();
	r.state = DeskState::launching;
	r.spawn_id = "task-1";
	r.delivery = "sent";
	using S = LedgerSnapshot::State;
	//台帳に無い: 渡せなかったことにする
	auto missing = decide_ledger_step(r, std::nullopt, 100);
	LAPILLI_CHECK(missing && missing->state == DeskState::launch_failed && missing->routing_issue == std::optional<std::optional<std::string>>(std::string("launch")));
	//待ち: 待つだけ
	auto queued = decide_ledger_step(r, LedgerSnapshot{S::queued, std::nullopt, ""}, 100);
	LAPILLI_CHECK(queued && !queued->state && queued->retry_at == 100 + kDeskWaitMs);
	//受け取った: running・claimed
	auto leased = decide_ledger_step(r, LedgerSnapshot{S::leased, std::string("runner-1"), ""}, 100);
	LAPILLI_CHECK(leased && leased->state == DeskState::running && leased->delivery == std::optional<std::optional<std::string>>(std::string("claimed")));
	//済んだ: 人が結果を確かめる (routing_issue delivery)
	auto done = decide_ledger_step(r, LedgerSnapshot{S::done, std::string("runner-1"), "直した"}, 100);
	LAPILLI_CHECK(done && done->routing_issue == std::optional<std::optional<std::string>>(std::string("delivery")));
	LAPILLI_CHECK(done->error && **done->error == "ランナーの作業が済みました。結果を確かめて Actio タスクを閉じてください: 直した");
	//running から失敗: accepted へ戻す
	r.state = DeskState::running;
	auto failed = decide_ledger_step(r, LedgerSnapshot{S::failed, std::nullopt, ""}, 100);
	LAPILLI_CHECK(failed && failed->state == DeskState::accepted && failed->error && **failed->error == "ランナーの作業が失敗しました: 理由不明");
	auto rejected = decide_ledger_step(r, LedgerSnapshot{S::rejected, std::nullopt, "外の入力"}, 100);
	LAPILLI_CHECK(rejected && rejected->error && **rejected->error == "ランナーが依頼を断りました: 外の入力");
	auto human = decide_ledger_step(r, LedgerSnapshot{S::needs_human, std::nullopt, "判断"}, 100);
	LAPILLI_CHECK(human && human->routing_issue == std::optional<std::optional<std::string>>(std::string("launch")));
	//受け取り済みの running はそのまま待つ
	r.delivery = "claimed";
	auto steady = decide_ledger_step(r, LedgerSnapshot{S::leased, std::string("runner-1"), ""}, 100);
	LAPILLI_CHECK(steady && !steady->state && steady->retry_at == 100 + kDeskWaitMs);
}

namespace {

struct RouterRig {
	Database db = [] {
		auto d = memory_db();
		ensure_desk_schema(d);
		return d;
	}();
	DeskRepository repo{std::move(db)};
	std::int64_t now = 1000;
	std::vector<LedgerSubmission> submitted;
	std::map<std::string, LedgerSnapshot> ledger;
	std::vector<std::string> created;
	std::string actio_status = "pending";
	bool actio_fails = false;
	bool with_ledger = true;
	std::vector<std::string> changes;

	DeskRouter router() {
		DeskRouterPorts ports;
		ports.now = [this] { return now; };
		ports.projects = [] { return std::vector<DeskProject>{{"Cc", "Concordia", "/repos/Concordia"}, {"Ac", "Actio", "/repos/Actio"}}; };
		ports.create_task = [this](const DeskRequest& r, const DeskProject& p) {
			if (actio_fails) throw std::runtime_error("actio down");
			created.push_back(r.id + "@" + p.code + ":" + desk_task_title(r.body));
			return std::string("actio:t-") + r.id;
		};
		ports.task_status = [this](const DeskProject&, const std::string&) {
			if (actio_fails) throw std::runtime_error("actio down");
			return actio_status;
		};
		if (with_ledger) {
			ports.ledger_submit = [this](const LedgerSubmission& s) {
				submitted.push_back(s);
				const auto id = "task-" + std::to_string(submitted.size());
				ledger[id] = LedgerSnapshot{};
				return id;
			};
			ports.ledger_get = [this](const std::string& id) -> std::optional<LedgerSnapshot> {
				const auto it = ledger.find(id);
				if (it == ledger.end()) return std::nullopt;
				return it->second;
			};
		}
		ports.on_change = [this](const DeskRequest& r) { changes.push_back(std::string(desk_state_name(r.state)) + "/" + r.routing_issue.value_or("-")); };
		return DeskRouter(repo, std::move(ports));
	}

	DeskRequest add(const std::string& id, const std::string& body, bool trusted) {
		NewDeskRequest input;
		input.id = id;
		input.request_key = "web:" + id + "-abcdefgh";
		input.origin = "web";
		input.requester = "web";
		input.provider = "codex";
		input.body = body;
		input.requester_trusted = trusted;
		return repo.insert(input, now);
	}
};

} // namespace

LAPILLI_TEST("振り分けは Actio に登録して台帳に積み、終わりまで追う") {
	RouterRig rig;
	auto router = rig.router();
	rig.add("req-1", "[Cc] 直して\n詳しく", true);
	LAPILLI_CHECK(router.tick());
	auto r = *rig.repo.find("req-1");
	//Actio へ登録して台帳に積む (1 回の tick で)
	LAPILLI_CHECK_EQ(rig.created.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.created[0], std::string("req-1@Cc:[Cc] 直して"));
	LAPILLI_CHECK(r.task_reference == std::optional<std::string>("actio:t-req-1"));
	LAPILLI_CHECK(r.state == DeskState::launching && r.spawn_id == std::optional<std::string>("task-1") && r.delivery == std::optional<std::string>("sent"));
	LAPILLI_CHECK(r.project_code == std::optional<std::string>("Cc") && r.routing_repo == std::optional<std::string>("/repos/Concordia"));
	LAPILLI_CHECK_EQ(rig.submitted.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.submitted[0].project, std::string("Cc"));
	LAPILLI_CHECK_EQ(rig.submitted[0].provider, std::string("codex"));
	LAPILLI_CHECK(!rig.submitted[0].untrusted_input);
	LAPILLI_CHECK(rig.submitted[0].brief.find("直して") != std::string::npos);
	//予定の前は進めない
	LAPILLI_CHECK(!router.tick());
	//待ちのまま
	rig.now += kDeskWaitMs;
	LAPILLI_CHECK(router.tick());
	LAPILLI_CHECK(rig.repo.find("req-1")->state == DeskState::launching);
	//ランナーが受け取った
	rig.ledger["task-1"] = LedgerSnapshot{LedgerSnapshot::State::leased, std::string("runner-1"), ""};
	rig.now += kDeskWaitMs;
	LAPILLI_CHECK(router.tick());
	r = *rig.repo.find("req-1");
	LAPILLI_CHECK(r.state == DeskState::running && r.delivery == std::optional<std::string>("claimed"));
	LAPILLI_CHECK(state_notice(r) == std::optional<std::string>("依頼 req-1 をランナーが受け取りました (actio:t-req-1)。"));
	//済んだ: 人が確かめる
	rig.ledger["task-1"] = LedgerSnapshot{LedgerSnapshot::State::done, std::string("runner-1"), "PR を出した"};
	rig.now += kDeskWaitMs;
	LAPILLI_CHECK(router.tick());
	r = *rig.repo.find("req-1");
	LAPILLI_CHECK(r.routing_issue == std::optional<std::string>("delivery"));
	//Actio タスクを閉じると finished
	rig.actio_status = "done";
	rig.now += kDeskPollMs;
	LAPILLI_CHECK(router.tick());
	r = *rig.repo.find("req-1");
	LAPILLI_CHECK(r.state == DeskState::finished && !r.routing_issue);
	LAPILLI_CHECK_EQ(rig.submitted.size(), std::size_t{1});
	const std::vector<std::string> expected{"accepted/-", "launching/-", "running/-", "running/delivery", "finished/-"};
	LAPILLI_CHECK(rig.changes == expected);
}

LAPILLI_TEST("外からの依頼は untrusted_input で積み、断られたら積み直せる") {
	RouterRig rig;
	auto router = rig.router();
	rig.add("req-1", "actio の画面を直す", false);
	LAPILLI_CHECK(router.tick());
	LAPILLI_CHECK_EQ(rig.submitted.size(), std::size_t{1});
	LAPILLI_CHECK(rig.submitted[0].untrusted_input);
	LAPILLI_CHECK_EQ(rig.submitted[0].project, std::string("Ac"));
	//断られたら launch の確認、積み直しで再投入
	rig.ledger["task-1"] = LedgerSnapshot{LedgerSnapshot::State::rejected, std::nullopt, "untrusted"};
	rig.now += kDeskWaitMs;
	LAPILLI_CHECK(router.tick());
	auto r = *rig.repo.find("req-1");
	LAPILLI_CHECK(r.state == DeskState::launch_failed && r.routing_issue == std::optional<std::string>("launch"));
	LAPILLI_CHECK(!router.tick());	//確認待ちは進めない
	DeskService service(rig.repo, {[&] { return rig.now; }, [] { return std::string("x"); }, [] { return true; }, [] { return std::vector<DeskProject>{}; }, {}});
	const auto retried = service.retry_launch("req-1");
	LAPILLI_CHECK(retried && retried->state == DeskState::accepted && !retried->spawn_id && !retried->delivery && !retried->routing_issue);
	LAPILLI_CHECK(router.tick());
	LAPILLI_CHECK_EQ(rig.submitted.size(), std::size_t{2});
	LAPILLI_CHECK(rig.repo.find("req-1")->spawn_id == std::optional<std::string>("task-2"));
	//台帳から消えた (管制の再起動): launch の確認
	rig.ledger.clear();
	rig.now += kDeskWaitMs;
	LAPILLI_CHECK(router.tick());
	r = *rig.repo.find("req-1");
	LAPILLI_CHECK(r.routing_issue == std::optional<std::string>("launch") && r.error && r.error->find("見つかりません") != std::string::npos);
}

LAPILLI_TEST("台帳が無い・対象が決まらない・Actio が答えない") {
	RouterRig rig;
	rig.with_ledger = false;
	auto router = rig.router();
	rig.add("req-1", "依頼だけ", true);
	rig.add("req-2", "[Cc] 依頼", true);
	//対象が決まらない: 人が選ぶ
	LAPILLI_CHECK(router.tick());
	LAPILLI_CHECK(router.tick());
	const auto first = *rig.repo.find("req-1");
	LAPILLI_CHECK(first.routing_issue == std::optional<std::string>("project") && first.error == std::optional<std::string>("依頼の対象プロジェクトを選ぶ"));
	//台帳が無い: Actio への登録までで止まる
	const auto second = *rig.repo.find("req-2");
	LAPILLI_CHECK(second.task_reference == std::optional<std::string>("actio:t-req-2"));
	LAPILLI_CHECK(second.state == DeskState::accepted && !second.spawn_id);
	LAPILLI_CHECK(second.error == std::optional<std::string>(std::string(kNoLedgerError)));
	LAPILLI_CHECK_EQ(second.retry_at, rig.now + kDeskPollMs);
	//Actio が答えない: 次の巡回で見直す
	rig.actio_fails = true;
	rig.now += kDeskPollMs;
	LAPILLI_CHECK(router.tick());
	const auto third = *rig.repo.find("req-2");
	LAPILLI_CHECK(third.error == std::optional<std::string>(std::string(kUnreachableError)));
	LAPILLI_CHECK_EQ(third.retry_at, rig.now + kDeskPollMs);
}

// ---- 依頼のカードの同期 ----

LAPILLI_TEST("確認の要る依頼のカードを開け閉めする") {
	TempDb temp;
	{
		auto db = temp.open();
		ensure_desk_schema(db);
		control_cards::ensure_schema(db);
	}
	DeskRepository desk(temp.open());
	control_cards::ControlCardRepository cards(temp.open());
	NewDeskRequest input;
	input.id = "r 1";
	input.request_key = "web:abcdefgh-1";
	input.origin = "web";
	input.requester = "web";
	input.provider = "claude";
	input.body = "依頼";
	auto r = desk.insert(input, 5);
	int seq = 0;
	const auto web_url = [](const std::string& path) { return "https://cc.example.com" + path; };
	const auto new_id = [&] { return "card-" + std::to_string(++seq); };
	LAPILLI_CHECK(sync_desk_cards(cards, desk, web_url, new_id, 10).empty());
	DeskRequestPatch issue;
	issue.routing_issue = std::optional<std::string>("project");
	issue.error = std::optional<std::string>("依頼の対象プロジェクトを選ぶ");
	r = *desk.transition(r, issue, 11);
	auto changes = sync_desk_cards(cards, desk, web_url, new_id, 12);
	LAPILLI_CHECK_EQ(changes.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(changes[0].kind, std::string("opened"));
	LAPILLI_CHECK_EQ(changes[0].card.source_kind, std::string(kProjectSelectionSource));
	LAPILLI_CHECK(changes[0].card.link == std::optional<std::string>("https://cc.example.com/desk?request=r%201"));
	LAPILLI_CHECK_EQ(desk_request_id_of(changes[0].card), std::string("r 1"));
	//2 度目は開き直さない
	LAPILLI_CHECK(sync_desk_cards(cards, desk, web_url, new_id, 13).empty());
	//確認の種類が変わると、前のカードを閉じて新しいカードを開く
	DeskRequestPatch launch;
	launch.routing_issue = std::optional<std::string>("launch");
	launch.error = std::optional<std::string>("失敗");
	r = *desk.transition(r, launch, 14);
	changes = sync_desk_cards(cards, desk, web_url, new_id, 15);
	LAPILLI_CHECK_EQ(changes.size(), std::size_t{2});
	LAPILLI_CHECK(changes[0].kind == "closed" && changes[1].kind == "opened");
	LAPILLI_CHECK(changes[1].card.card_kind == control_cards::CardKind::human_action);
	//確認が済むと閉じる
	DeskRequestPatch clear;
	clear.routing_issue = std::optional<std::string>();
	r = *desk.transition(r, clear, 16);
	changes = sync_desk_cards(cards, desk, web_url, new_id, 17);
	LAPILLI_CHECK_EQ(changes.size(), std::size_t{1});
	LAPILLI_CHECK(changes[0].kind == "closed" && changes[0].card.close_reason == std::optional<std::string>("source_resolved"));
}

// ---- Discord の窓口 ----

namespace {

struct DiscordRig {
	TempDb temp;
	std::unique_ptr<DeskRepository> repo;
	std::unique_ptr<notify::DiscordConfigRepository> config;
	std::unique_ptr<DeskService> service;
	bool enabled = true;
	int seq = 0;
	std::vector<std::string> sent;
	std::vector<std::string> replies;
	std::vector<std::string> threads;
	bool send_ok = true;

	DiscordRig() {
		{
			auto db = temp.open();
			ensure_desk_schema(db);
			notify::ensure_discord_config_schema(db);
		}
		repo = std::make_unique<DeskRepository>(temp.open());
		config = std::make_unique<notify::DiscordConfigRepository>(temp.open());
		service = std::make_unique<DeskService>(*repo, DeskServicePorts{[] { return std::int64_t{100}; },
														   [this] { return "req-" + std::to_string(++seq) + "-0123456789"; }, [this] { return enabled; },
														   [] { return std::vector<DeskProject>{}; }, {}});
	}

	DeskDiscord desk() {
		DeskDiscordPorts ports;
		ports.service = service.get();
		ports.config = config.get();
		ports.guild_id = "1";
		ports.channel_id = "10";
		ports.allowed = [](const std::string& user) { return user == "owner"; };
		ports.send = [this](const std::string& channel, const std::string& content, const std::optional<std::string>& mention) {
			sent.push_back(channel + "|" + mention.value_or("-") + "|" + content);
			return send_ok;
		};
		ports.reply = [this](const std::string& channel, const std::string& message, const std::string& content) {
			replies.push_back(channel + "/" + message + "|" + content);
			return true;
		};
		ports.start_thread = [this](const std::string& channel, const std::string& message, const std::string& name) -> std::optional<std::string> {
			threads.push_back(channel + "/" + message + "|" + name);
			return std::string("th-") + message;
		};
		ports.web_url = [](const std::string& path) { return "https://cc.example.com" + path; };
		return DeskDiscord(std::move(ports));
	}
};

DeskMessage message(const std::string& id, const std::string& author, const std::string& content) {
	DeskMessage m;
	m.id = id;
	m.guild_id = "1";
	m.channel_id = "10";
	m.author_id = author;
	m.content = content;
	return m;
}

} // namespace

LAPILLI_TEST("Discord: 持ち主の依頼だけを受け、知らせは 1 回だけ") {
	DiscordRig rig;
	auto desk = rig.desk();
	//持ち主でない人は断る (TS 版と同じ文)
	desk.on_message(message("100", "someone", "[codex] 直して"));
	LAPILLI_CHECK_EQ(rig.replies.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.replies[0], std::string("10/100|依頼にはセッション起動権限が必要です。"));
	LAPILLI_CHECK(rig.repo->list(10).empty());
	//bot・別のチャンネルは見ない
	auto bot = message("101", "owner", "依頼");
	bot.author_bot = true;
	desk.on_message(bot);
	auto elsewhere = message("102", "owner", "依頼");
	elsewhere.channel_id = "other";
	desk.on_message(elsewhere);
	LAPILLI_CHECK(rig.repo->list(10).empty());
	//持ち主の依頼: 受け付けてスレッドを作り、受付の知らせを 1 回だけ出す
	desk.on_message(message("200", "owner", "[codex] 直して"));
	const auto rows = rig.repo->list(10);
	LAPILLI_CHECK_EQ(rows.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rows[0].request_key, std::string("discord:1:200"));
	LAPILLI_CHECK(rows[0].requester_trusted);
	LAPILLI_CHECK_EQ(rows[0].provider, std::string("codex"));
	LAPILLI_CHECK(rows[0].discord_thread_id == std::optional<std::string>("th-200"));
	LAPILLI_CHECK_EQ(rig.threads.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.threads[0], std::string("10/200|依頼 req-1-01 直して"));
	LAPILLI_CHECK_EQ(rig.sent.size(), std::size_t{1});
	LAPILLI_CHECK(rig.sent[0].rfind("th-200|-|依頼 req-1-01 を受け付けました。", 0) == 0);
	//同じ投稿が 2 度届いても繰り返さない
	desk.on_message(message("200", "owner", "[codex] 直して"));
	LAPILLI_CHECK_EQ(rig.threads.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.sent.size(), std::size_t{1});
	//状態の知らせも 1 回だけ
	auto r = rows[0];
	r.discord_thread_id = "th-200";
	r.task_reference = "actio:t1";
	desk.on_request(r);
	desk.on_request(r);
	LAPILLI_CHECK_EQ(rig.sent.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(rig.sent[1], std::string("th-200|-|依頼 req-1-01 を Actio に登録しました (actio:t1)。"));
	//送れなかった知らせは繰り返さない (結果不明)
	rig.send_ok = false;
	r.state = DeskState::finished;
	desk.on_request(r);
	desk.on_request(r);
	LAPILLI_CHECK_EQ(rig.sent.size(), std::size_t{3});
}

LAPILLI_TEST("Discord: 止めている・本文が長すぎるときは TS 版の文で答える") {
	DiscordRig rig;
	auto desk = rig.desk();
	desk.on_message(message("300", "owner", std::string(16001, 'a')));
	LAPILLI_CHECK_EQ(rig.replies.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(rig.replies[0], std::string("10/300|依頼を受け付けられません: 依頼は 7000 文字以内で書いてください"));
	rig.enabled = false;
	desk.on_message(message("301", "owner", "依頼"));
	LAPILLI_CHECK_EQ(rig.replies.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(rig.replies[1], std::string("10/301|依頼窓口は停止中です (設定 desk.enabled)。"));
	//本文の無い投稿は黙って見送る
	rig.enabled = true;
	desk.on_message(message("302", "owner", "[codex]"));
	LAPILLI_CHECK_EQ(rig.replies.size(), std::size_t{2});
	LAPILLI_CHECK(rig.repo->list(10).empty());
}

LAPILLI_TEST("Discord: カードの知らせと催促は依頼スレッドへ") {
	DiscordRig rig;
	auto desk = rig.desk();
	desk.on_message(message("400", "owner", "依頼"));
	const auto request = rig.repo->list(1).at(0);
	control_cards::ControlCard card;
	card.id = "card-1";
	card.source_kind = std::string(kRoutingIssueSource);
	card.source_key = "desk:" + request.id;
	card.card_kind = control_cards::CardKind::human_action;
	card.summary = "確かめる";
	card.updated_at = 7;
	desk.on_card("opened", card);
	desk.on_card("opened", card);
	LAPILLI_CHECK_EQ(rig.sent.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(rig.sent[1], std::string("th-400|-|🃏 人間のアクションが必要です: 確かめる"));
	const std::string text = "催促";
	const auto delivered = desk.remind(control_cards::ReminderInput{card, text, std::string("u-1")});
	LAPILLI_CHECK(delivered == std::optional<std::string>("desk-thread:th-400"));
	LAPILLI_CHECK_EQ(rig.sent.back(), std::string("th-400|u-1|催促"));
	//依頼のカードでないものは次の届け先へ
	control_cards::ControlCard other = card;
	other.source_kind = "ask-card";
	LAPILLI_CHECK(!desk.remind(control_cards::ReminderInput{other, text, std::nullopt}));
	//MESSAGE_CREATE の読み取り
	const auto parsed = parse_desk_message_create(lapilli::json::parse(
		R"({"id":"1","channel_id":"c","guild_id":"g","content":"x","type":0,"author":{"id":"a","bot":false}})"));
	LAPILLI_CHECK(parsed && parsed->author_id == "a" && !parsed->system && !parsed->webhook);
	const auto system = parse_desk_message_create(lapilli::json::parse(R"({"id":"1","channel_id":"c","type":7,"author":{"id":"a"}})"));
	LAPILLI_CHECK(system && system->system);
	LAPILLI_CHECK(!parse_desk_message_create(lapilli::json::parse(R"({"id":"1","channel_id":"c"})")));
}

LAPILLI_TEST("discord_config の比べて書く操作") {
	auto db = memory_db();
	notify::ensure_discord_config_schema(db);
	notify::DiscordConfigRepository config(std::move(db));
	LAPILLI_CHECK(config.compare_and_swap("k", std::nullopt, std::string("pending")));
	LAPILLI_CHECK(!config.compare_and_swap("k", std::nullopt, std::string("pending")));
	LAPILLI_CHECK(!config.compare_and_swap("k", std::string("done"), std::string("x")));
	LAPILLI_CHECK(config.compare_and_swap("k", std::string("pending"), std::string("done")));
	LAPILLI_CHECK(config.get("k") == std::optional<std::string>("done"));
	LAPILLI_CHECK(config.compare_and_swap("k", std::string("done"), std::nullopt));
	LAPILLI_CHECK(!config.get("k"));
}
