// Domain: data-retention
// P7k: 保存期間の方針・掃除の判定・掃除の繰り返し・成功の時刻・消去の実行記録の期限・空き領域と WAL の判定・人ごとの書き出しと削除・
// /v1/privacy の口。期待値は TS 版 (src/retention/*.ts・src/db/retention-*.ts・nightly-vacuum.ts・wal-guard.ts・personal-data-*.ts・
// src/api/privacy.ts) を native/parity/tools/retention.mjs で動かして書き出したもの (native/parity/fixtures/retention.json)。
// 管理トークンの確認・旗が切のときの 503・incomplete と not_covered の C++ 版の分は C++ 版だけのテスト。
#include "discussion/store.hpp"
#include "knowledge_search/store.hpp"
#include "http/privacy_routes.hpp"
#include "org/store.hpp"
#include "retention/personal_data.hpp"
#include "retention/policy.hpp"
#include "retention/sweep.hpp"
#include "staff/repository.hpp"
#include "web_push/repository.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/retention.json", std::ios::binary);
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

struct TempDb {
	std::string dir;
	std::string path;
	TempDb() {
		char pattern[] = "/tmp/concordia-p7k-XXXXXX";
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

Json rows_of(Database& db, const std::string& sql, const std::vector<std::string>& integer_columns) {
	Json rows = Json::array();
	auto s = db.prepare(sql);
	s.for_each([&](const lapilli::sqlite::Statement& row) {
		Json item = Json::object();
		for (int i = 0; i < row.column_count(); ++i) {
			const auto name = row.column_name(i);
			if (row.column_is_null(i)) item[name] = nullptr;
			else if (std::find(integer_columns.begin(), integer_columns.end(), name) != integer_columns.end()) item[name] = row.column_int64(i);
			else item[name] = row.column_text(i);
		}
		rows.push_back(std::move(item));
	});
	return rows;
}

Json policy_json(const retention::RetentionPolicy& p) {
	return Json{{"logArchiveDays", p.log_archive_days}, {"channelArchiveDays", p.channel_archive_days}, {"humanMessageBodyDays", p.human_message_body_days},
		{"deliveredInputBodyDays", p.delivered_input_body_days}, {"personalMetadataDays", p.personal_metadata_days},
		{"oneShotPromptDays", p.one_shot_prompt_days}, {"oneShotAuditDays", p.one_shot_audit_days}, {"policyViolationBlockDays", p.policy_violation_block_days}};
}

std::optional<std::int64_t> opt_int(const Json& value) { return value.is_null() ? std::nullopt : std::optional<std::int64_t>(value.get<std::int64_t>()); }

//TS 版の移行の名簿と同じ表 (C++ 版は staff::StaffRepository が作る)
void seed_staff(Database& db) {
	db.exec(R"SQL(CREATE TABLE IF NOT EXISTS staff_members (
        platform TEXT NOT NULL, platform_user_id TEXT NOT NULL, display_name TEXT NOT NULL DEFAULT '', profile_name TEXT NOT NULL DEFAULT '',
        role TEXT NOT NULL DEFAULT 'staff', note TEXT NOT NULL DEFAULT '', first_seen_at INTEGER NOT NULL, last_seen_at INTEGER NOT NULL,
        updated_at INTEGER NOT NULL, PRIMARY KEY (platform, platform_user_id)))SQL");
	for (const auto& [platform, id, role, note] : std::vector<std::tuple<std::string, std::string, std::string, std::string>>{
			 {"discord", "111111111111111111", "manager", "メモ"}, {"discord", "222222222222222222", "staff", ""}, {"slack", "U111", "executive", "slack の人"},
			 {"slack", "111111111111111111", "staff", "同じ ID の別の platform"}}) {
		auto s = db.prepare("INSERT INTO staff_members (platform, platform_user_id, display_name, profile_name, role, note, first_seen_at, last_seen_at, updated_at) "
							"VALUES (?, ?, ?, ?, ?, ?, 100, 200, 300)");
		s.bind_all(platform, id, "name-" + id, "profile-" + id, role, note);
		s.run();
	}
}

constexpr std::int64_t kNowMs = 1797217200000;	//2026-12-14T03:00:00Z

} // namespace

LAPILLI_TEST("消去の実行記録と schema_meta の表は TS 版の移行と同じ") {
	TempDb temp;
	auto db = temp.open();
	retention::ensure_privacy_erasure_log_schema(db);
	retention::ensure_privacy_erasure_log_schema(db);
	retention::ensure_schema_meta(db);
	for (const auto* table : {"privacy_erasure_log", "schema_meta"}) {
		const auto& expected = fixture()["schema"][table];
		const auto sql = rows_of(db, std::string("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = '") + table + "'", {});
		LAPILLI_CHECK(same(sql.at(0)["sql"], expected["sql"], table));
		LAPILLI_CHECK(same(rows_of(db, std::string("SELECT cid, name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('") + table + "')", {"cid", "notnull", "pk"}),
			expected["columns"], std::string(table) + " columns"));
		LAPILLI_CHECK(same(rows_of(db, std::string("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = '") + table + "' AND sql IS NOT NULL ORDER BY name", {}),
			expected["indexes"], std::string(table) + " indexes"));
	}
	TempDb broken;
	auto other = broken.open();
	other.exec("CREATE TABLE privacy_erasure_log (id INTEGER PRIMARY KEY)");
	LAPILLI_CHECK_THROWS(retention::ensure_privacy_erasure_log_schema(other));
}

LAPILLI_TEST("保存期間の解決・期限の時刻・掃除の判定は TS 版と同じ") {
	LAPILLI_CHECK(same(policy_json(retention::RetentionPolicy{}), fixture()["policy"]["default"], "default"));
	for (const auto& c : fixture()["policy"]["cases"]) {
		const auto env = c["env"];
		Json actual = Json::object();
		try {
			actual["policy"] = policy_json(retention::resolve_retention_policy([&env](std::string_view name) -> std::optional<std::string> {
				const auto found = env.find(std::string(name));
				if (found == env.end()) return std::nullopt;
				return found->get<std::string>();
			}));
		} catch (const retention::RetentionPolicyError& error) {
			actual["error"] = error.what();
		}
		Json expected = c;
		expected.erase("env");
		LAPILLI_CHECK(same(actual, expected, env.dump()));
	}
	for (const auto& c : fixture()["cutoff"]) {
		LAPILLI_CHECK_EQ(retention::retention_cutoff_ms(c["now"].get<std::int64_t>(), c["days"].get<std::int64_t>()), c["cutoff"].get<std::int64_t>());
	}
	const auto& k = fixture()["schedule_constants"];
	LAPILLI_CHECK_EQ(retention::kRetentionWindowMs, k["window"].get<std::int64_t>());
	LAPILLI_CHECK_EQ(retention::kRetentionCatchUpAfterMs, k["catchUp"].get<std::int64_t>());
	LAPILLI_CHECK_EQ(retention::kRetentionRetryAfterMs, k["retry"].get<std::int64_t>());
	for (const auto& c : fixture()["schedule"]) {
		const auto& in = c["input"];
		const retention::RetentionScheduleInput input{in["nowMs"].get<std::int64_t>(), in["inNightWindow"].get<bool>(), opt_int(in["lastSuccessMs"]),
			opt_int(in["lastAttemptMs"])};
		LAPILLI_CHECK_EQ(retention::should_run_retention_sweep(input), c["run"].get<bool>());
	}
	//夜間窓は JST 01:00–02:59 (C++ 版の時計の読み方)
	LAPILLI_CHECK(!retention::in_retention_night_window(kNowMs));	//JST 12:00
	LAPILLI_CHECK(retention::in_retention_night_window(kNowMs - 11LL * 3600 * 1000));	//JST 01:00
	LAPILLI_CHECK(retention::in_retention_night_window(kNowMs - 9LL * 3600 * 1000 - 1));	//JST 02:59:59.999
	LAPILLI_CHECK(!retention::in_retention_night_window(kNowMs - 9LL * 3600 * 1000));	//JST 03:00
}

LAPILLI_TEST("成功の時刻と消去の実行記録の期限は TS 版と同じ (時計をずらした写し)") {
	{
		TempDb temp;
		auto db = temp.open();
		retention::ensure_schema_meta(db);
		Json steps = Json::array();
		const auto value = [&db] {
			const auto v = retention::read_last_retention_success(db);
			return v ? Json(*v) : Json(nullptr);
		};
		steps.push_back(Json{{"op", "empty"}, {"value", value()}});
		retention::record_retention_success(db, kNowMs);
		steps.push_back(Json{{"op", "record"}, {"value", value()}});
		retention::record_retention_success(db, kNowMs + 5000);
		steps.push_back(Json{{"op", "record-again"}, {"value", value()}});
		db.exec("UPDATE schema_meta SET value = 'abc' WHERE key = 'retention.last_success_at'");
		steps.push_back(Json{{"op", "broken"}, {"value", value()}});
		LAPILLI_CHECK(same(steps, fixture()["state"]["steps"], "state"));
	}
	for (const auto& scenario : fixture()["erasure_log"]) {
		TempDb temp;
		auto db = temp.open();
		retention::ensure_privacy_erasure_log_schema(db);
		std::int64_t index = 0;
		for (const auto& age : scenario["ages"]) {
			const auto days = age.get<std::int64_t>();
			auto s = db.prepare("INSERT INTO privacy_erasure_log (kind, platform, counts_json, created_at) VALUES (?, 'discord', '{}', ?)");
			s.bind_all(std::string(index++ % 2 ? "message_delete" : "person_erase"), kNowMs - days * 86400000 - (days == 180 ? -1 : 0));
			s.run();
		}
		retention::RetentionPolicy policy;
		policy.personal_metadata_days = scenario["days"].get<std::int64_t>();
		Json calls = Json::array();
		const std::vector<retention::RetentionDbStep> steps = {{"erasure-log", [](const retention::RetentionPolicy& p) { return p.personal_metadata_days; },
			[&](std::int64_t cutoff, std::int64_t limit) {
				const auto n = retention::delete_expired_erasure_log(db, cutoff, limit);
				calls.push_back(Json::array({cutoff, limit, n}));
				return n;
			}}};
		const auto result = retention::run_retention_sweep(policy, kNowMs, steps, scenario["chunk"].get<std::int64_t>(), scenario["maxRows"].get<std::int64_t>());
		const auto name = scenario["name"].get<std::string>();
		LAPILLI_CHECK(same(calls, scenario["calls"], "calls " + name));
		LAPILLI_CHECK(same(retention::sweep_result_json(result), scenario["result"], "result " + name));
		LAPILLI_CHECK(same(rows_of(db, "SELECT id, kind, created_at FROM privacy_erasure_log ORDER BY id", {"id", "created_at"}), scenario["remaining"], "remaining " + name));
	}
}

LAPILLI_TEST("空き領域と WAL の判定は TS 版と同じ") {
	LAPILLI_CHECK_EQ(retention::kVacuumRecommendFreeRatio, fixture()["vacuum_threshold"].get<double>());
	for (const auto& c : fixture()["wal_health"]) {
		const auto& r = c["result"];
		const auto health = retention::assess_wal_health({r["busy"].get<std::int64_t>(), r["log"].get<std::int64_t>(), r["checkpointed"].get<std::int64_t>()},
			c["bytes"].get<std::int64_t>());
		LAPILLI_CHECK(same(Json{{"starved", health.starved}, {"oversized", health.oversized}, {"pendingFrames", health.pending_frames}}, c["health"], c.dump()));
	}
	TempDb temp;
	auto db = temp.open();
	db.exec("PRAGMA journal_mode=WAL");
	db.exec("CREATE TABLE t (a)");
	const auto stats = retention::read_free_page_stats(db);
	LAPILLI_CHECK(stats.page_count > 0);
	LAPILLI_CHECK(!retention::vacuum_recommended(stats));
	LAPILLI_CHECK(retention::vacuum_recommended({10, 100, 0.1}));
	const auto checkpoint = retention::wal_checkpoint(db, "PASSIVE");
	LAPILLI_CHECK_EQ(checkpoint.busy, std::int64_t{0});
}

LAPILLI_TEST("人ごとの書き出しと削除は名簿の分で TS 版と同じ (実行記録は 0 件でも残す)") {
	for (const auto& c : fixture()["person_ids"]) {
		LAPILLI_CHECK_EQ(retention::is_person_id(c["platform"].get<std::string>(), c["id"].get<std::string>()), c["valid"].get<bool>());
	}
	for (const auto& c : fixture()["person"]) {
		TempDb temp;
		auto db = temp.open();
		seed_staff(db);
		retention::ensure_privacy_erasure_log_schema(db);
		const auto platform = c["platform"].get<std::string>();
		const auto id = c["id"].get<std::string>();
		const auto exported = retention::export_person(db, platform, id, kNowMs);
		LAPILLI_CHECK_EQ(exported.exported_at, c["exported_at"].get<std::string>());
		LAPILLI_CHECK(same(exported.staff_members, c["staff_members"], "export " + platform));
		LAPILLI_CHECK_EQ(retention::erase_person(db, platform, id, kNowMs + 7).staff_members, c["erased"].get<std::int64_t>());
		LAPILLI_CHECK_EQ(retention::erase_person(db, platform, id, kNowMs + 9).staff_members, c["erased_again"].get<std::int64_t>());
		LAPILLI_CHECK(same(rows_of(db, "SELECT kind, platform, created_at FROM privacy_erasure_log ORDER BY id", {"created_at"}), c["log"], "log " + platform));
		//実行記録の件数は名簿の分が TS 版と同じ (TS 版はほかの保管庫も 0 で並べる)
		const auto counts = rows_of(db, "SELECT counts_json FROM privacy_erasure_log ORDER BY id", {});
		for (std::size_t i = 0; i < counts.size(); ++i) {
			LAPILLI_CHECK_EQ(lapilli::json::parse(counts[i]["counts_json"].get<std::string>())["staff_members"].get<std::int64_t>(),
				c["log_counts"][i]["staff_members"].get<std::int64_t>());
		}
		LAPILLI_CHECK(same(rows_of(db, "SELECT platform, platform_user_id FROM staff_members ORDER BY platform, platform_user_id", {}), c["staff_left"], "left " + platform));
		//C++ 版が触らない保管庫は TS 版の並びの名簿以外
		if (platform != "github") {
			std::vector<std::string> ts = c["stores"].get<std::vector<std::string>>();
			ts.erase(std::remove(ts.begin(), ts.end(), "staff_members"), ts.end());
			LAPILLI_CHECK(ts == retention::ts_only_person_stores());
		}
	}
}

LAPILLI_TEST("/v1/privacy の口は TS 版と同じ検査と答え (管理トークン・旗は C++ 版だけ)") {
	TempDb temp;
	auto db = temp.open();
	seed_staff(db);
	retention::ensure_privacy_erasure_log_schema(db);
	std::mutex mutex;
	std::vector<std::string> changed;
	http::PrivacyRouteDeps deps;
	deps.enabled = true;
	deps.db = &db;
	deps.db_mutex = &mutex;
	deps.now_ms = [] { return kNowMs; };
	deps.staff_changed = [&changed](const std::string& platform) { changed.push_back(platform); };
	http::RequestContext admin;
	admin.admin_actor = web_sso::AdminActor::Allowed;
	const auto send = [&](const std::string& method, const std::string& target, const std::optional<std::string>& body, const http::RequestContext& context) {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = "/v1/privacy" + target;
		request.body = body.value_or("");
		return http::handle_privacy(deps, request, context);
	};
	for (const auto& c : fixture()["routes"]) {
		const auto body = c["body"].is_null() ? std::nullopt : std::optional<std::string>(c["body"].get<std::string>());
		const auto response = send(c["method"], c["target"], body, admin);
		LAPILLI_CHECK(response.has_value());
		const auto parsed = lapilli::json::parse(response->body);
		Json summary = parsed;
		if (parsed.contains("stores")) {
			summary = Json{{"platform", parsed["platform"]}, {"platform_user_id", parsed["platform_user_id"]}, {"staff_members", parsed["stores"]["staff_members"]}};
		} else if (parsed.contains("counts")) {
			summary = Json{{"ok", parsed["ok"]}, {"staff_members", parsed["counts"]["staff_members"]}, {"retained", parsed["retained"]}};
		}
		const auto what = c["method"].get<std::string>() + " " + c["target"].get<std::string>() + " " + c["body"].dump();
		LAPILLI_CHECK_EQ(response->status, c["status"].get<int>());
		LAPILLI_CHECK(same(summary, c["response"], what));
		if (parsed.contains("not_covered")) {
			//C++ 版が返す届かない保管庫は TS 版の一覧の同じ名前の項目と同じ
			for (const auto& item : parsed["not_covered"]) {
				bool found = false;
				for (const auto& ts : fixture()["not_covered"]) found = found || ts == item;
				LAPILLI_CHECK(found);
			}
			LAPILLI_CHECK_EQ(parsed["incomplete"].size(), retention::ts_only_person_stores().size());
		}
	}
	LAPILLI_CHECK(changed == std::vector<std::string>{"discord"});
	//管理トークンが無ければ書き出しも削除も断る
	http::RequestContext anonymous;
	anonymous.admin_actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(send("GET", "/people/discord/222222222222222222", std::nullopt, anonymous)->status, 401);
	anonymous.admin_actor = web_sso::AdminActor::NotConfigured;
	LAPILLI_CHECK_EQ(send("DELETE", "/people/discord/222222222222222222", std::string(R"({"confirm":"222222222222222222"})"), anonymous)->status, 403);
	//cernere は名簿に無いので空で、実行記録も残さない (TS 版と同じ)
	const auto before = rows_of(db, "SELECT COUNT(*) AS n FROM privacy_erasure_log", {"n"});
	const auto cernere = send("DELETE", "/people/cernere/user.1", std::string(R"({"confirm":"user.1"})"), admin);
	LAPILLI_CHECK_EQ(cernere->status, 200);
	LAPILLI_CHECK(lapilli::json::parse(cernere->body)["incomplete"].empty());
	LAPILLI_CHECK(same(rows_of(db, "SELECT COUNT(*) AS n FROM privacy_erasure_log", {"n"}), before, "cernere log"));
	//Web Push を点けていれば、その人の購読を書き出し (購読値は出さない)・消す (計画の決定 55)
	{
		web_push::ensure_web_push_schema(db);
		web_push::WebPushRepository push(temp.open());
		push.upsert({"c1", "https://push.example.test/mine", "p", "a", "user.1"}, 5);
		push.upsert({"c2", "https://push.example.test/other", "p", "a", "user.2"}, 6);
		const auto exported = send("GET", "/people/cernere/user.1", std::nullopt, admin);
		LAPILLI_CHECK_EQ(lapilli::json::parse(exported->body)["stores"].dump(), std::string(R"({"web_push_subscriptions":[{"client_id":"c1","bound_at":5}]})"));
		const auto erased = send("DELETE", "/people/cernere/user.1", std::string(R"({"confirm":"user.1"})"), admin);
		LAPILLI_CHECK_EQ(lapilli::json::parse(erased->body)["counts"].dump(), std::string(R"({"web_push_subscriptions":1})"));
		LAPILLI_CHECK_EQ(push.list_active().size(), std::size_t{1});
		LAPILLI_CHECK(push.list_active("user.1").empty());
		LAPILLI_CHECK_EQ(push.list_active("user.2").size(), std::size_t{1});
	}
	//チームの議論の投稿は、表があれば書き出し、消すときは本文を空にして投稿した人を伏せる (TS 版と同じ)
	{
		org::ensure_schema(db);
		discussion::ensure_discussion_schema(db);
		db.exec("INSERT INTO teams(id,name,slug,created_at,updated_at) VALUES ('t','t','t',1,1)");
		db.exec("INSERT INTO team_discussion_messages(team_id,channel_id,message_id,author_id,content,revision) VALUES ('t','c','m1','333','本文',7),('t','c','m2','444','別の人',8)");
		const auto exported = lapilli::json::parse(send("GET", "/people/discord/333", std::nullopt, admin)->body);
		LAPILLI_CHECK_EQ(exported["stores"]["team_discussion_messages"].dump(), std::string(R"([{"team_id":"t","channel_id":"c","message_id":"m1","content":"本文","revision":7}])"));
		LAPILLI_CHECK_EQ(exported["incomplete"].size() + 1, retention::ts_only_person_stores().size());
		const auto erased = lapilli::json::parse(send("DELETE", "/people/discord/333", std::string(R"({"confirm":"333"})"), admin)->body);
		LAPILLI_CHECK_EQ(erased["counts"]["team_discussion_messages"].get<int>(), 1);
		const auto rows = rows_of(db, "SELECT author_id, content FROM team_discussion_messages ORDER BY message_id", {});
		LAPILLI_CHECK_EQ(rows.dump(), std::string(R"([{"author_id":"redacted","content":""},{"author_id":"444","content":"別の人"}])"));
	}
	//ナレッジ検索の質問は slack の人の分だけ。保存期間が過ぎた物は中身を空にする (TS 版 clearKnowledgeSearchRequests)
	{
		knowledge_search::ensure_schema(db);
		db.exec("INSERT INTO knowledge_search_requests(request_key,channel,user_id,query,state,trial_context,received_at) VALUES ('a','C','U1','質問','answered','資料',100),('b','C','U2','別','no_hits',NULL,100),('c','C','U2','新しい','no_hits',NULL,900)");
		const auto exported = lapilli::json::parse(send("GET", "/people/slack/U1", std::nullopt, admin)->body);
		LAPILLI_CHECK_EQ(exported["stores"]["knowledge_search_requests"].dump(), std::string(R"([{"id":1,"channel":"C","query":"質問","state":"answered","received_at":100}])"));
		LAPILLI_CHECK_EQ(exported["incomplete"].size() + 1, retention::ts_only_person_stores().size());
		const auto erased = lapilli::json::parse(send("DELETE", "/people/slack/U1", std::string(R"({"confirm":"U1"})"), admin)->body);
		LAPILLI_CHECK_EQ(erased["counts"]["knowledge_search_requests"].get<int>(), 1);
		LAPILLI_CHECK_EQ(retention::clear_knowledge_search_requests(db, 500'000, 10), std::int64_t{1});
		LAPILLI_CHECK_EQ(retention::clear_knowledge_search_requests(db, 500'000, 10), std::int64_t{0});
		LAPILLI_CHECK_EQ(rows_of(db, "SELECT user_id, query FROM knowledge_search_requests ORDER BY request_key", {}).dump(), std::string(R"([{"user_id":null,"query":""},{"user_id":null,"query":""},{"user_id":"U2","query":"新しい"}])"));
	}
	deps.enabled = false;
	LAPILLI_CHECK_EQ(send("GET", "/people/discord/222222222222222222", std::nullopt, admin)->status, 503);
}
