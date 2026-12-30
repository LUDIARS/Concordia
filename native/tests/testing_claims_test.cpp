// Domain: testing-traffic
// P7f: テストの占有 (service_test_claims) と /v1/testing の口、交通整備の知らせ、占有と確認待ちのカード。
// 期待値は TS 版 (src/db/testing-claims-repo.ts・api/testing.ts・testing/notify.ts の文面) を
// native/parity/tools/confirm_testing.mjs で動かして書き出したもの (native/parity/fixtures/confirm_testing.json)。
// 同じ入力で C++ 版の答えが同じかを見る。400 の詳細の文面・期限切れの片付け・カードの同期・錠への反映は C++ 版だけのテスト
#include "checkouts/claims.hpp"
#include "checkouts/lock.hpp"
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "http/testing_routes.hpp"
#include "release/confirm.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using namespace concordia::checkouts;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/confirm_testing.json", std::ios::binary);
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
		char pattern[] = "/tmp/concordia-p7f-claims-XXXXXX";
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

Json claims_json(const std::vector<TestClaim>& claims) {
	Json out = Json::array();
	for (const auto& claim : claims) out.push_back(claim_json(claim));
	return out;
}

std::optional<std::string> opt_text(const Json& value, const char* key) {
	if (!value.contains(key) || !value.at(key).is_string()) return std::nullopt;
	return value.at(key).get<std::string>();
}

lapilli::http::ServerRequest request(const std::string& method, const std::string& path, const std::string& body = {}) {
	lapilli::http::ServerRequest r;
	r.method = method;
	r.path = path;
	r.target = path;
	r.body = body;
	r.remote_address = "127.0.0.1";
	return r;
}

Json table_shape(Database& db, const std::string& name) {
	Json out = Json::object();
	{
		auto s = db.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?");
		s.bind_all(name);
		s.for_each([&](const lapilli::sqlite::Statement& row) { out["sql"] = row.column_optional<std::string>(0).value_or(""); });
	}
	Json columns = Json::array();
	{
		auto s = db.prepare("SELECT cid, name, type, \"notnull\", dflt_value, pk FROM pragma_table_info(?)");
		s.bind_all(name);
		s.for_each([&](const lapilli::sqlite::Statement& row) {
			const auto dflt = row.column_optional<std::string>(4);
			columns.push_back(Json{{"cid", row.column_optional<std::int64_t>(0).value_or(0)}, {"name", row.column_optional<std::string>(1).value_or("")},
				{"type", row.column_optional<std::string>(2).value_or("")}, {"notnull", row.column_optional<std::int64_t>(3).value_or(0)},
				{"dflt_value", dflt ? Json(*dflt) : Json(nullptr)}, {"pk", row.column_optional<std::int64_t>(5).value_or(0)}});
		});
	}
	out["columns"] = columns;
	Json indexes = Json::array();
	{
		auto s = db.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = ? AND sql IS NOT NULL ORDER BY name");
		s.bind_all(name);
		s.for_each([&](const lapilli::sqlite::Statement& row) {
			indexes.push_back(Json{{"name", row.column_optional<std::string>(0).value_or("")}, {"sql", row.column_optional<std::string>(1).value_or("")}});
		});
	}
	out["indexes"] = indexes;
	return out;
}

} // namespace

LAPILLI_TEST("表の形は TS 版の移行と同じ (service_test_claims・confirm_runs)") {
	auto db = memory_db();
	ensure_claims_schema(db);
	release::ensure_confirm_schema(db);
	LAPILLI_CHECK(same(table_shape(db, "service_test_claims"), fixture().at("schema").at("service_test_claims"), "service_test_claims"));
	LAPILLI_CHECK(same(table_shape(db, "confirm_runs"), fixture().at("schema").at("confirm_runs"), "confirm_runs"));
	//2 度目は何もしない (列を確かめるだけ)
	ensure_claims_schema(db);
	release::ensure_confirm_schema(db);
	LAPILLI_CHECK(same(table_shape(db, "confirm_runs"), fixture().at("schema").at("confirm_runs"), "confirm_runs again"));
}

LAPILLI_TEST("表の形: 列が足りなければ起動を断り、actio_task_ref だけは足す (TS 版の移行と同じ)") {
	auto db = memory_db();
	db.exec("CREATE TABLE service_test_claims (id INTEGER PRIMARY KEY, service TEXT NOT NULL)");
	bool refused = false;
	try {
		ensure_claims_schema(db);
	} catch (const ClaimsSchemaError& e) {
		refused = std::string(e.what()).find("session_id") != std::string::npos;
	}
	LAPILLI_CHECK(refused);
	auto old = memory_db();
	old.exec("CREATE TABLE confirm_runs (id TEXT PRIMARY KEY, repo_origin TEXT NOT NULL, repo_name TEXT NOT NULL, service_code TEXT, "
			 "pr_number INTEGER NOT NULL, pr_title TEXT NOT NULL DEFAULT '', pr_url TEXT, develop_sha TEXT, start_approved_by TEXT, "
			 "promotion_approved_by TEXT, status TEXT NOT NULL, memoria_task_id INTEGER, error TEXT, created_at INTEGER NOT NULL, "
			 "updated_at INTEGER NOT NULL, UNIQUE(repo_origin, pr_number))");
	release::ensure_confirm_schema(old);
	const auto columns = old.table_columns("confirm_runs");
	LAPILLI_CHECK(!columns.empty() && columns.back() == "actio_task_ref");
	auto broken = memory_db();
	broken.exec("CREATE TABLE confirm_runs (id TEXT PRIMARY KEY)");
	bool confirm_refused = false;
	try {
		release::ensure_confirm_schema(broken);
	} catch (const release::ConfirmSchemaError&) {
		confirm_refused = true;
	}
	LAPILLI_CHECK(confirm_refused);
}

LAPILLI_TEST("占有の読み書きは TS 版 TestingClaimsRepo と同じ (台本)") {
	auto db = memory_db();
	ensure_claims_schema(db);
	ClaimsRepository repo(std::move(db));
	LAPILLI_CHECK_EQ(kTestClaimTtlSec, fixture().at("claims").at("ttl_sec").get<std::int64_t>());
	for (const auto& step : fixture().at("claims").at("steps")) {
		const auto& op = step.at("op").get<std::string>();
		const auto& args = step.at("args");
		Json actual;
		if (op == "claim") {
			const auto result = repo.claim(args.at("service"), args.at("session_id"), opt_text(args, "branch"), opt_text(args, "note").value_or(""),
				args.at("now").get<std::int64_t>());
			actual = Json{{"claim", claim_json(result.claim)}, {"conflicts", claims_json(result.conflicts)}};
		} else if (op == "release") {
			actual = repo.release(args.at("session_id"), opt_text(args, "service"), args.at("now").get<std::int64_t>()).released;
		} else if (op == "listActive") {
			actual = claims_json(*repo.list_active(args.at("now").get<std::int64_t>()));
		} else if (op == "hasActiveClaim") {
			actual = repo.has_active_claim(args.at("session_id"), args.at("now").get<std::int64_t>());
		} else if (op == "listUnreleased") {
			actual = claims_json(repo.list_unreleased());
		}
		LAPILLI_CHECK(same(actual, step.at("result"), op + " " + args.dump()));
	}
}

LAPILLI_TEST("占有: 解放は生きていた行を返し、期限切れの片付けは古い行だけを閉じる (C++ 版の定期の仕事)") {
	auto db = memory_db();
	ensure_claims_schema(db);
	ClaimsRepository repo(std::move(db));
	const std::int64_t n = 1'800'000'000;
	repo.claim("a", "s1", std::nullopt, "", n);
	repo.claim("b", "s1", std::string("br"), "", n + 10);
	repo.claim("a", "s2", std::nullopt, "", n + kTestClaimTtlSec + 5);
	//s1 の a は期限切れ (TTL を過ぎた残骸)、b は生きている
	const auto released = repo.release("s1", std::nullopt, n + kTestClaimTtlSec + 6);
	LAPILLI_CHECK_EQ(released.released, 2);
	LAPILLI_CHECK(released.active.size() == 1u && released.active[0].service == "b");
	repo.claim("c", "s3", std::nullopt, "", n);
	const auto expired = repo.expire(n + kTestClaimTtlSec + 7);
	LAPILLI_CHECK(expired.size() == 1u && expired[0].session_id == "s3");
	LAPILLI_CHECK(repo.list_unreleased().size() == 1u);
	LAPILLI_CHECK(repo.expire(n + kTestClaimTtlSec + 8).empty());
	//表の無い DB は nullopt (錠の口は 503 にする)
	auto empty = memory_db();
	LAPILLI_CHECK(!list_active_claims(empty, n));
}

LAPILLI_TEST("/v1/testing の口は TS 版と同じ答え (交通整備の文面も)") {
	auto db = memory_db();
	ensure_claims_schema(db);
	ClaimsRepository repo(std::move(db));
	std::int64_t now_ms = 0;
	std::vector<Json> injects;
	std::size_t changed = 0;
	http::TestingRouteDeps deps;
	deps.workflow_enabled = true;
	deps.claims = &repo;
	deps.now_ms = [&] { return now_ms; };
	deps.on_changed = [&] { ++changed; };
	deps.on_conflict = [&](const std::string& service, const std::string& claimer, const std::string& note, const std::vector<TestClaim>& conflicts) {
		//TS 版は宣言した本人へ 1 通、相手それぞれへ 1 通 (C++ 版は 1 つの知らせにまとめて Discord に出す)
		injects.push_back(Json{{"target", claimer}, {"text", conflict_text_for_claimer(service, conflicts)}});
		for (const auto& other : conflicts) injects.push_back(Json{{"target", other.session_id}, {"text", conflict_text_for_holder(service, claimer, note)}});
	};
	for (const auto& step : fixture().at("testing_route")) {
		now_ms = step.at("now_sec").get<std::int64_t>() * 1000;
		injects.clear();
		const auto method = step.at("method").get<std::string>();
		const auto path = "/v1/testing" + (step.at("path") == "/" ? std::string() : step.at("path").get<std::string>());
		std::string body;
		if (!step.at("body").is_null()) body = step.at("body") == "<invalid>" ? "{not json" : step.at("body").dump();
		const auto response = http::handle_testing(deps, request(method, path, body), {});
		const std::string what = method + " " + path + " " + body.substr(0, 80);
		LAPILLI_CHECK(response.has_value());
		LAPILLI_CHECK_EQ(response->status, step.at("status").get<int>());
		const auto got = lapilli::json::parse(response->body);
		if (step.contains("error")) {
			LAPILLI_CHECK(same(got.at("error"), step.at("error"), what));
			LAPILLI_CHECK(got.at("detail").contains("fieldErrors") && got.at("detail").contains("formErrors"));
		} else {
			LAPILLI_CHECK(same(got, step.at("response"), what));
		}
		LAPILLI_CHECK(same(Json(injects), step.at("injects"), what + " injects"));
	}
	LAPILLI_CHECK(changed > 0u);
}

LAPILLI_TEST("/v1/testing の口: 400 の詳細 (zod の flatten の形・文字化けの直し方)") {
	auto db = memory_db();
	ensure_claims_schema(db);
	ClaimsRepository repo(std::move(db));
	http::TestingRouteDeps deps;
	deps.workflow_enabled = true;
	deps.claims = &repo;
	deps.now_ms = [] { return std::int64_t{1765681200000}; };
	const auto& moji = fixture().at("mojibake");
	auto response = http::handle_testing(deps, request("POST", "/v1/testing/claim", Json{{"session_id", "s"}, {"service", "x"}, {"note", moji.at("value")}}.dump()), {});
	auto body = lapilli::json::parse(response->body);
	LAPILLI_CHECK_EQ(response->status, 400);
	LAPILLI_CHECK(same(body.at("detail").at("fieldErrors").at("note"), Json::array({moji.at("message")}), "mojibake"));
	LAPILLI_CHECK(moji.at("message").get<std::string>().find("--data-binary") != std::string::npos);
	//拒んだ宣言は残さない
	LAPILLI_CHECK(repo.list_active(1765681200)->empty());
	response = http::handle_testing(deps, request("POST", "/v1/testing/claim", "[]"), {});
	body = lapilli::json::parse(response->body);
	LAPILLI_CHECK(same(body.at("detail"), Json{{"formErrors", Json::array({"Expected object, received array"})}, {"fieldErrors", Json::object()}}, "array"));
	response = http::handle_testing(deps, request("POST", "/v1/testing/claim", Json{{"service", ""}}.dump()), {});
	body = lapilli::json::parse(response->body);
	LAPILLI_CHECK(same(body.at("detail").at("fieldErrors"),
		Json{{"session_id", Json::array({"Required"})}, {"service", Json::array({"String must contain at least 1 character(s)"})}}, "required"));
	response = http::handle_testing(deps, request("POST", "/v1/testing/release", Json{{"session_id", "s"}, {"service", std::string(65, 'a')}}.dump()), {});
	body = lapilli::json::parse(response->body);
	LAPILLI_CHECK(same(body.at("detail").at("fieldErrors"), Json{{"service", Json::array({"String must contain at most 64 character(s)"})}}, "max"));
}

LAPILLI_TEST("/v1/testing の口: 設定で切ってあれば書き込みは 409 (読み取りは開いたまま)・形の違う呼び方は 405") {
	auto db = memory_db();
	ensure_claims_schema(db);
	ClaimsRepository repo(std::move(db));
	http::TestingRouteDeps deps;
	deps.claims = &repo;
	deps.now_ms = [] { return std::int64_t{1765681200000}; };
	auto response = http::handle_testing(deps, request("POST", "/v1/testing/claim", R"({"session_id":"s","service":"x"})"), {});
	LAPILLI_CHECK_EQ(response->status, 409);
	LAPILLI_CHECK(same(lapilli::json::parse(response->body), http::workflow_disabled_body_test(), "disabled"));
	LAPILLI_CHECK(lapilli::json::parse(response->body).at("env_name") == "CONCORDIA_WORKFLOW_TEST_ENABLED");
	LAPILLI_CHECK(repo.list_active(1765681200)->empty());
	response = http::handle_testing(deps, request("POST", "/v1/testing/release", R"({"session_id":"s"})"), {});
	LAPILLI_CHECK_EQ(response->status, 409);
	response = http::handle_testing(deps, request("GET", "/v1/testing"), {});
	LAPILLI_CHECK_EQ(response->status, 200);
	response = http::handle_testing(deps, request("DELETE", "/v1/testing"), {});
	LAPILLI_CHECK_EQ(response->status, 405);
	response = http::handle_testing(deps, request("GET", "/v1/testing/claim"), {});
	LAPILLI_CHECK_EQ(response->status, 405);
	//確認の口は確認の仕組みが無ければ載せない (ほかの口へ回す)
	LAPILLI_CHECK(!http::handle_testing(deps, request("GET", "/v1/confirm"), {}));
	LAPILLI_CHECK(!http::handle_testing(deps, request("GET", "/v1/testingx"), {}));
	http::TestingRouteDeps none;
	LAPILLI_CHECK(!http::handle_testing(none, request("GET", "/v1/testing"), {}));
	//I/O の糸から外す口・確認の列へ回す口
	LAPILLI_CHECK(http::testing_needs_lane(request("GET", "/v1/testing")));
	LAPILLI_CHECK(http::testing_needs_lane(request("POST", "/v1/testing/claim")));
	LAPILLI_CHECK(http::testing_needs_lane(request("GET", "/v1/confirm")));
	LAPILLI_CHECK(!http::testing_needs_lane(request("POST", "/v1/confirm/start")));
	LAPILLI_CHECK(http::is_confirm_action(request("POST", "/v1/confirm/start")));
	LAPILLI_CHECK(http::is_confirm_action(request("POST", "/v1/confirm/ng")));
	LAPILLI_CHECK(!http::is_confirm_action(request("GET", "/v1/confirm/ok")));
	LAPILLI_CHECK(!http::is_confirm_action(request("POST", "/v1/confirm/list")));
}

LAPILLI_TEST("占有のぶつかりはカードになり、解放されれば閉じる (確認待ちのカードも同じ仕組み)") {
	TempDb temp;
	{
		auto db = temp.open();
		control_cards::ensure_schema(db);
		ensure_claims_schema(db);
		release::ensure_confirm_schema(db);
	}
	control_cards::ControlCardRepository cards(temp.open());
	ClaimsRepository claims(temp.open());
	std::int64_t now_ms = 1765681200000;
	int next_id = 0;
	release::ConfirmRunsRepository confirms(temp.open(), [&] { return now_ms; }, [&] { return "run-" + std::to_string(++next_id); });
	int card_id = 0;
	const auto new_card_id = [&] { return "card-" + std::to_string(++card_id); };

	claims.claim("concordia", "s1", std::nullopt, "再起動", now_ms / 1000);
	release::sync_release_cards(cards, &claims, &confirms, new_card_id, now_ms);
	LAPILLI_CHECK(cards.list_open().empty());

	claims.claim("concordia", "s2", std::nullopt, "", now_ms / 1000 + 5);
	release::CreateConfirmRunInput input;
	input.repo_origin = "LUDIARS/Concordia";
	input.repo_name = "Concordia";
	input.service_code = std::string("concordia");
	input.pr_number = 7;
	input.pr_title = "画面の修正";
	confirms.create_if_absent(input);
	release::sync_release_cards(cards, &claims, &confirms, new_card_id, now_ms + 1000);
	const auto conflict = cards.find_by_source(kTestingConflictSource, "testing-conflict:concordia");
	LAPILLI_CHECK(conflict.has_value());
	LAPILLI_CHECK(conflict->card_kind == control_cards::CardKind::human_action);
	LAPILLI_CHECK(conflict->summary.find("concordia") != std::string::npos);
	LAPILLI_CHECK(conflict->raised_at == (now_ms / 1000 + 5) * 1000);
	const auto pending = cards.find_by_source(release::kConfirmPendingSource, "confirm-pending:run-1");
	LAPILLI_CHECK(pending.has_value());
	LAPILLI_CHECK(pending->card_kind == control_cards::CardKind::human_judgment);
	LAPILLI_CHECK_EQ(pending->summary, std::string("起動承認待ち: LUDIARS/Concordia#7 画面の修正"));

	//同期を繰り返しても増えない
	release::sync_release_cards(cards, &claims, &confirms, new_card_id, now_ms + 2000);
	LAPILLI_CHECK_EQ(cards.list_open().size(), 2u);

	//解放と確定で閉じる
	claims.release("s2", std::nullopt, now_ms / 1000 + 10);
	confirms.set_status("run-1", "confirmed", release::ErrorUpdate::set(std::nullopt));
	const auto result_before = cards.list_open().size();
	release::sync_release_cards(cards, &claims, &confirms, new_card_id, now_ms + 3000);
	LAPILLI_CHECK_EQ(result_before, 2u);
	LAPILLI_CHECK(cards.list_open().empty());
	const auto closed = cards.find_by_source(kTestingConflictSource, "testing-conflict:concordia");
	LAPILLI_CHECK(closed && closed->close_reason == std::optional<std::string>("source_resolved"));
}

LAPILLI_TEST("sync_source_cards: 新規は開き、閉じたものは開き直し、破棄したものは触らず、消えたものは閉じる") {
	auto db = memory_db();
	control_cards::ensure_schema(db);
	control_cards::ControlCardRepository cards(std::move(db));
	int id = 0;
	const auto new_id = [&] { return "c" + std::to_string(++id); };
	control_cards::CardSourceItem a;
	a.source_kind = "k";
	a.source_key = "k:a";
	a.card_kind = control_cards::CardKind::human_judgment;
	a.summary = "A";
	a.raised_at = 1;
	auto b = a;
	b.source_key = "k:b";
	b.summary = "B";
	auto r = control_cards::sync_source_cards(cards, "k", {a, b}, new_id, 100);
	LAPILLI_CHECK(r.opened == 2u && r.refreshed == 0u && r.closed == 0u);
	a.summary = "A2";
	r = control_cards::sync_source_cards(cards, "k", {a}, new_id, 200);
	LAPILLI_CHECK(r.opened == 0u && r.refreshed == 1u && r.closed == 1u);
	LAPILLI_CHECK_EQ(cards.find_by_source("k", "k:a")->summary, std::string("A2"));
	r = control_cards::sync_source_cards(cards, "k", {a, b}, new_id, 300);
	LAPILLI_CHECK(r.opened == 1u && r.refreshed == 1u);
	LAPILLI_CHECK(cards.find_by_source("k", "k:b")->state == control_cards::CardState::open);
	//ほかの出所のカードには触らない
	auto other = a;
	other.source_kind = "z";
	other.source_key = "z:a";
	cards.open(new_id(), other, 400);
	r = control_cards::sync_source_cards(cards, "k", {}, new_id, 500, "gone");
	LAPILLI_CHECK(r.closed == 2u);
	LAPILLI_CHECK(cards.find_by_source("z", "z:a")->state == control_cards::CardState::open);
	LAPILLI_CHECK(cards.find_by_source("k", "k:a")->close_reason == std::optional<std::string>("gone"));
}

LAPILLI_TEST("錠の口: 占有が本物になり、同じサービスの占有は持ち主として出る (表が無ければ nullopt のまま)") {
	TempDb temp;
	auto db = temp.open();
	ensure_claims_schema(db);
	ClaimsRepository repo(temp.open());
	const std::int64_t n = 1765681200;
	repo.claim("concordia", "s1", std::string("feat/x"), "t", n);
	auto active = list_active_claims(db, n + 1);
	LAPILLI_CHECK(active && active->size() == 1u && (*active)[0].session_id == "s1" && (*active)[0].branch == std::optional<std::string>("feat/x"));
	repo.release("s1", std::nullopt, n + 2);
	active = list_active_claims(db, n + 3);
	LAPILLI_CHECK(active && active->empty());
}
