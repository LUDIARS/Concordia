// Domain: service-deployed-notify
// P7g: 配備とリリースの知らせ (台帳・本文・宛先・3 つの口・新規プロジェクトの控え・Cc 自身の配備)。
// 期待値は TS 版 (src/deploy/・src/api/service-deployed.ts・release-published.ts・package-updates.ts) を
// native/parity/tools/deploy_notices.mjs で動かして書き出したもの (native/parity/fixtures/deploy_notices.json)。
// 同じ入力で C++ 版の答えと外へ送った中身 (Discord の REST の宛先と本文、webhook の URL と本文、Revisor への要求) が同じかを見る。
// 鍵が無いときの loopback の扱い・公開側の拒否・旗が切のときの 503・確認の結果の本文は C++ 版だけのテスト
#include "deploy/ledgers.hpp"
#include "deploy/notice_desk.hpp"
#include "deploy/notices.hpp"
#include "deploy/runtime.hpp"
#include "http/deploy_routes.hpp"
#include "notify/discord_config.hpp"
#include "notify/discord_rest.hpp"
#include "projects/registry.hpp"
#include "shared/secret_box.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <stdlib.h>
#endif

using namespace concordia;
using namespace concordia::deploy;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/deploy_notices.json", std::ios::binary);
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
		char pattern[] = "/tmp/concordia-p7g-deploy-XXXXXX";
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

std::optional<std::string> opt_text(const Json& value) {
	if (!value.is_string()) return std::nullopt;
	return value.get<std::string>();
}

std::vector<NotifyTarget> targets_of(const Json& list) {
	std::vector<NotifyTarget> out;
	for (const auto& item : list) out.push_back({item.at("kind").get<std::string>(), item.at("target").get<std::string>()});
	return out;
}

ServiceDeployedEvent deploy_event_of(const Json& e) {
	ServiceDeployedEvent event;
	event.code = e.at("code").get<std::string>();
	event.previous_hash = e.at("previousHash").get<std::string>();
	event.current_hash = e.at("currentHash").get<std::string>();
	event.version = e.at("version").get<std::string>();
	event.started_at = e.at("startedAt").get<std::string>();
	event.restart_count = e.at("restartCount").get<double>();
	return event;
}

Json deploy_event_json(const ServiceDeployedEvent& e) {
	return Json{{"code", e.code}, {"previousHash", e.previous_hash}, {"currentHash", e.current_hash}, {"version", e.version}, {"startedAt", e.started_at},
		{"restartCount", e.restart_count}};
}

std::int64_t g_now = 1765681200000;

const std::string kSecretKey(32, 'k');

lapilli::http::ClientResponse respond(int status, const std::string& body = {}) {
	lapilli::http::ClientResponse response;
	response.status = status;
	response.body = body;
	return response;
}

} // namespace

LAPILLI_TEST("台帳の表の形は TS 版の移行と同じ (101・104・105・140)") {
	TempDb temp;
	auto db = temp.open();
	ensure_deploy_ledger_schema(db);
	for (const char* name : {"service_deployment_ledger", "release_notice_ledger", "project_notice_ledger", "package_update_ledger"}) {
		LAPILLI_CHECK(same(table_shape(db, name), fixture().at("schema").at(name), name));
	}
	//2 度目は確かめるだけ
	ensure_deploy_ledger_schema(db);
	LAPILLI_CHECK(same(table_shape(db, "package_update_ledger"), fixture().at("schema").at("package_update_ledger"), "again"));
	//列が足りなければ断る
	auto broken = temp.open();
	broken.exec("DROP TABLE release_notice_ledger");
	broken.exec("CREATE TABLE release_notice_ledger (repository TEXT NOT NULL, tag TEXT NOT NULL)");
	LAPILLI_CHECK_THROWS_AS(ensure_deploy_ledger_schema(broken), DeployLedgerSchemaError);
}

LAPILLI_TEST("本文は TS 版と同じ (配備・リリース・新規プロジェクト)") {
	for (const auto& c : fixture().at("compose_deployment")) {
		std::optional<RevisorChanges> changes;
		if (!c.at("changes").is_null()) changes = RevisorChanges{c.at("changes").at("pullRequests").get<std::size_t>(), c.at("changes").at("notice").get<std::string>()};
		LAPILLI_CHECK(same(Json(compose_deployment_notice(deploy_event_of(c.at("event")), changes)), c.at("text"), "deployment"));
	}
	for (const auto& c : fixture().at("compose_release")) {
		const auto& e = c.at("event");
		ReleasePublishedEvent event{e.at("repository").get<std::string>(), e.at("kind").get<std::string>(), e.at("tag").get<std::string>(),
			opt_text(e.at("previousTag")), e.at("version").get<std::string>(), e.at("title").get<std::string>(), e.at("notice").get<std::string>(),
			e.at("releaseUrl").get<std::string>(), e.at("publishedAt").get<std::string>()};
		LAPILLI_CHECK(same(Json(compose_release_notice(event)), c.at("text"), "release"));
	}
	for (const auto& c : fixture().at("compose_project_created")) {
		const auto& e = c.at("event");
		ProjectCreatedEvent event{e.at("repository").get<std::string>(), e.at("code").get<std::string>(), e.at("project").get<std::string>(),
			e.at("repoUrl").get<std::string>()};
		LAPILLI_CHECK(same(Json(compose_project_created_notice(event)), c.at("text"), "project"));
	}
}

LAPILLI_TEST("メンションの崩し方は TS 版と同じ (パッケージ更新と Slack)") {
	for (const auto& c : fixture().at("neutralize")) {
		LAPILLI_CHECK(same(Json(neutralize_package_update_text(c.at("input").get<std::string>())), c.at("output"), c.at("input").get<std::string>()));
	}
	for (const auto& c : fixture().at("slack_sanitize")) {
		LAPILLI_CHECK(same(Json(sanitize_slack_mentions(c.at("input").get<std::string>())), c.at("output"), c.at("input").get<std::string>()));
	}
}

LAPILLI_TEST("明示の設定・宛先の決め方・登録簿の引き当ては TS 版と同じ") {
	for (const auto& c : fixture().at("policy")) {
		const auto policy = parse_notification_policy(opt_text(c.at("raw")));
		LAPILLI_CHECK(same(policy ? policy_json(*policy) : Json(nullptr), c.at("policy"), c.at("raw").dump()));
	}
	for (const auto& c : fixture().at("targets")) {
		const auto resolution =
			resolve_deployment_targets({"Revisor", targets_of(c.at("hq")), targets_of(c.at("projectTargets")), opt_text(c.at("workflow")), {}, parse_notification_policy(opt_text(c.at("policy")))});
		LAPILLI_CHECK(same(resolution_json(resolution), c.at("resolution"), c.dump()));
	}
	std::vector<ProjectRowLike> rows;
	for (const auto& r : fixture().at("match").at("rows")) rows.push_back({r.at("code").get<std::string>(), r.at("project").get<std::string>(), opt_text(r.at("repo_origin"))});
	for (const auto& c : fixture().at("match").at("cases")) {
		const auto index = match_project_row(rows, c.at("code").get<std::string>());
		LAPILLI_CHECK(same(index ? Json(*index) : Json(nullptr), c.at("index"), c.at("code").get<std::string>()));
	}
}

LAPILLI_TEST("Revisor の差分の引き方は TS 版と同じ (要求の URL と答え)") {
	const Json changes_body{{"from", "a"}, {"to", "b"}, {"commits", Json::array()},
		{"pullRequests", Json::array({Json{{"number", 1}}, Json{{"number", 2}}})}, {"markdown", ""}, {"notice", "直した\n足した"}};
	for (const auto& c : fixture().at("changes")) {
		std::vector<std::string> urls;
		const HttpFetch fetch = [&](const lapilli::http::ClientRequest& request) {
			urls.push_back(request.url);
			LAPILLI_CHECK(lapilli::http::header_value(request.headers, "x-concordia-actor") == std::optional<std::string>("concordia"));
			if (request.url == "http://127.0.0.1:43210/v1/repositories") return respond(c.at("listing_status").get<int>(), c.at("listing").dump());
			return respond(c.at("changes_status").get<int>(), changes_body.dump());
		};
		const auto result = fetch_revisor_changes(fetch, "http://127.0.0.1:43210", c.at("repository").get<std::string>(), "0123456789ab", "fedcba987654");
		Json urls_json = Json::array();
		for (const auto& url : urls) urls_json.push_back(url);
		LAPILLI_CHECK(same(urls_json, c.at("requests"), c.at("name").get<std::string>()));
		LAPILLI_CHECK(same(result ? Json{{"pullRequests", result->pull_requests}, {"notice", result->notice}} : Json(nullptr), c.at("result"), c.at("name").get<std::string>()));
	}
}

namespace {

//3 つの口の台本の舞台: TS 版の設定 (route_settings) と同じ値を discord_config・slack_config・project_codes に入れる
struct RouteStage {
	TempDb temp;
	shared::SecretBox box{kSecretKey};
	std::unique_ptr<notify::DiscordConfigRepository> config;
	std::unique_ptr<projects::ProjectCodesRepository> projects;
	std::unique_ptr<DeployLedgers> ledgers;
	std::unique_ptr<notify::DiscordRest> rest;
	std::unique_ptr<DeployNoticeRuntime> runtime;
	std::string slack_enc;
	Json sent = Json::array();
	bool discord_fail = true;
	std::set<std::string> failing_hosts;

	RouteStage() {
		const auto& settings = fixture().at("route_settings");
		auto config_db = temp.open();
		notify::ensure_discord_config_schema(config_db);
		config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
		config->set(kDeployChannelKey, settings.at("deploy_channel").get<std::string>());
		//暗号化した ID も TS 版 readDiscordSetting と同じく読める
		config->set(kReleaseChannelKey, box.encrypt(settings.at("release_channel").get<std::string>()));
		config->set(kDeployWebhookKey, box.encrypt(settings.at("discord_webhook").get<std::string>()));
		config->set(kDispatchTokenKey, settings.at("token").get<std::string>());
		slack_enc = box.encrypt(settings.at("slack_webhook").get<std::string>());
		auto project_db = temp.open();
		projects::ensure_project_codes_schema(project_db);
		int n = 0;
		for (const auto& row : settings.at("projects")) {
			auto s = project_db.prepare(
				"INSERT INTO project_codes (code, project, repo_path, repo_origin, added_by, created_at, updated_at, deploy_notify, deploy_notification, "
				"release_notification, revisor_workflow) VALUES (?, ?, ?, ?, 'me', 1, 1, ?, ?, ?, ?)");
			s.bind_all(row.at("code").get<std::string>(), row.at("project").get<std::string>(), "/r/" + std::to_string(n++), opt_text(row.at("repo_origin")),
				row.at("deploy_notify").get<std::string>(), opt_text(row.at("deploy_notification")), opt_text(row.at("release_notification")),
				opt_text(row.at("revisor_workflow")));
			s.run();
		}
		projects = std::make_unique<projects::ProjectCodesRepository>(std::move(project_db));
		auto ledger_db = temp.open();
		ensure_deploy_ledger_schema(ledger_db);
		ledgers = std::make_unique<DeployLedgers>(std::move(ledger_db), [] { return g_now; });
		notify::DiscordRestConfig rest_config;
		rest_config.token = "x";
		rest = std::make_unique<notify::DiscordRest>(rest_config, [this](const lapilli::http::ClientRequest& request) {
			const auto body = lapilli::json::parse(request.body);
			const auto content = body.at("content").get<std::string>();
			sent.push_back(Json{{"url", request.url}, {"content", content}});
			if (discord_fail && content.find("FAIL") != std::string::npos) return respond(500, R"({"message":"boom"})");
			return respond(200, R"({"id":"1"})");
		});
		DeployRuntimeOptions options;
		options.discord_config = config.get();
		options.slack_config = [this](const std::string& key) -> std::optional<std::string> {
			if (key == kDeployWebhookKey) return slack_enc;
			return std::nullopt;
		};
		options.box = &box;
		options.rest = rest.get();
		options.projects = projects.get();
		options.ledgers = ledgers.get();
		const int port = settings.at("revisor_port").get<int>();
		options.revisor_base_url = [port] { return "http://127.0.0.1:" + std::to_string(port); };
		options.fetch = [this, port](const lapilli::http::ClientRequest& request) {
			const std::string revisor = "http://127.0.0.1:" + std::to_string(port);
			if (request.url.rfind(revisor, 0) == 0) {
				sent.push_back(Json{{"url", request.url}});
				if (request.url == revisor + "/v1/repositories") return respond(200, R"({"repositories":[{"id":7,"repository":"LUDIARS/Revisor"}]})");
				return respond(200, R"({"pullRequests":[{"number":1},{"number":2}],"notice":"直した\n足した"})");
			}
			LAPILLI_CHECK(request.redirect == lapilli::http::RedirectMode::manual);
			sent.push_back(Json{{"url", request.url}, {"body", lapilli::json::parse(request.body)}});
			if (failing_hosts.count(request.url)) return respond(500, "{}");
			return respond(204);
		};
		runtime = std::make_unique<DeployNoticeRuntime>(std::move(options));
	}
};

lapilli::http::ServerRequest post(const std::string& path, const Json& header, const Json& body) {
	lapilli::http::ServerRequest r;
	r.method = "POST";
	r.path = path;
	r.target = path;
	r.body = body.is_string() && body.get<std::string>() == "<invalid>" ? std::string("{") : body.dump();
	r.remote_address = "127.0.0.1";
	if (header.is_string()) r.headers.emplace_back("x-excubitor-token", header.get<std::string>());
	return r;
}

} // namespace

LAPILLI_TEST("3 つの口は TS 版と同じ答えと同じ送信 (台本: 401・400・重複・宛先・失敗の残し方・パッケージ更新の送り直し)") {
	RouteStage stage;
	http::DeployRouteDeps deps;
	deps.enabled = true;
	deps.runtime = stage.runtime.get();
	const auto& settings = fixture().at("route_settings");
	bool left = false;	//前の知らせに、届かなかった宛先がある
	for (const auto& step : fixture().at("routes")) {
		const auto& opts = step.at("opts");
		stage.sent = Json::array();
		stage.discord_fail = !opts.contains("discord_ok");
		stage.failing_hosts.clear();
		if (opts.contains("slack_fail")) stage.failing_hosts.insert(settings.at("slack_webhook").get<std::string>());
		if (opts.contains("no_channel")) stage.config->set(kDeployChannelKey, "");
		if (opts.contains("no_release_channel")) stage.config->set(kReleaseChannelKey, "");
		g_now += 1000;
		const auto route = step.at("route").get<std::string>();
		const auto send = [&] { return http::handle_deploy_events(deps, post("/v1/events/" + route, step.at("header"), step.at("body")), http::RequestContext{}); };
		const auto response = send();
		if (route == "service-deployed" && step.at("response").value("duplicate", false) && left) {
			//C++ 版だけの違い: 同じ知らせがもう一度来たら、届かなかった宛先にだけ出す (TS 版は何も出さない)
			LAPILLI_CHECK_EQ(response->status, 202);
			LAPILLI_CHECK_EQ(lapilli::json::parse(response->body).at("delivered").dump(), R"([{"target":{"kind":"slack","target":"slack"}}])");
			LAPILLI_CHECK_EQ(stage.sent.back().at("url").get<std::string>(), settings.at("slack_webhook").get<std::string>());
			left = false;
			continue;
		}
		left = step.at("response").contains("failed") && !step.at("response").at("failed").empty();
		stage.config->set(kDeployChannelKey, settings.at("deploy_channel").get<std::string>());
		stage.config->set(kReleaseChannelKey, stage.box.encrypt(settings.at("release_channel").get<std::string>()));
		const auto what = route + " " + step.at("body").dump().substr(0, 120);
		LAPILLI_CHECK(response.has_value());
		if (!response) continue;
		LAPILLI_CHECK_EQ(response->status, step.at("status").get<int>());
		LAPILLI_CHECK(same(lapilli::json::parse(response->body), step.at("response"), what));
		LAPILLI_CHECK(same(stage.sent, step.at("sent"), what + " (sent)"));
	}
}

LAPILLI_TEST("口: 旗が切なら 503、POST 以外は 405、知らない道は答えない (C++ 版)") {
	RouteStage stage;
	http::DeployRouteDeps deps;
	deps.runtime = stage.runtime.get();
	const Json event = fixture().at("routes").at(11).at("body");
	auto off = http::handle_deploy_events(deps, post("/v1/events/service-deployed", "tok", event), http::RequestContext{});
	LAPILLI_CHECK(off && off->status == 503 && off->body.find("deploy_notices_disabled") != std::string::npos);
	deps.enabled = true;
	auto get = post("/v1/events/release-published", "tok", Json::object());
	get.method = "GET";
	const auto got = http::handle_deploy_events(deps, get, http::RequestContext{});
	LAPILLI_CHECK(got && got->status == 405);
	LAPILLI_CHECK(!http::handle_deploy_events(deps, post("/v1/events/other", "tok", Json::object()), http::RequestContext{}).has_value());
	LAPILLI_CHECK(http::deploy_events_need_lane(post("/v1/events/package-updates", "tok", Json::object())));
	LAPILLI_CHECK(!http::deploy_events_need_lane(get));
	LAPILLI_CHECK(stage.sent.empty());
}

LAPILLI_TEST("鍵の確かめ: 鍵があれば一致だけ、無ければ loopback で公開側でないときだけ (C++ 版は公開側を断る)") {
	LAPILLI_CHECK(authorize_excubitor(std::string("tok"), std::string("tok"), true, false));
	LAPILLI_CHECK(authorize_excubitor(std::string("tok"), std::string("tok"), true, true));
	LAPILLI_CHECK(!authorize_excubitor(std::string("tok2"), std::string("tok"), true, false));
	LAPILLI_CHECK(!authorize_excubitor(std::nullopt, std::string("tok"), true, false));
	LAPILLI_CHECK(authorize_excubitor(std::nullopt, std::nullopt, true, false));
	LAPILLI_CHECK(authorize_excubitor(std::string("anything"), std::string(""), true, false));
	LAPILLI_CHECK(!authorize_excubitor(std::nullopt, std::nullopt, false, false));
	LAPILLI_CHECK(!authorize_excubitor(std::nullopt, std::nullopt, true, true));
	//口で: 鍵を消すと鍵無しで通る (loopback)、公開側からは断る
	RouteStage stage;
	stage.config->set(kDispatchTokenKey, "");
	http::DeployRouteDeps deps;
	deps.enabled = true;
	deps.runtime = stage.runtime.get();
	const Json body{{"source", "ergo-watch"}, {"runId", "rx"}, {"messages", Json::array({Json{{"text", "a"}, {"private", false}}})}};
	http::RequestContext public_side;
	public_side.public_side = true;
	auto denied = http::handle_deploy_events(deps, post("/v1/events/package-updates", nullptr, body), public_side);
	LAPILLI_CHECK(denied && denied->status == 401);
	auto local = http::handle_deploy_events(deps, post("/v1/events/package-updates", nullptr, body), http::RequestContext{});
	LAPILLI_CHECK(local && local->status == 202);
}

LAPILLI_TEST("新規プロジェクトの控えは TS 版と同じ (1 回だけ確定、配れなくても戻さない)") {
	TempDb temp;
	auto db = temp.open();
	ensure_deploy_ledger_schema(db);
	DeployLedgers ledgers(temp.open(), [] { return g_now; });
	bool fail = false;
	for (const auto& step : fixture().at("project_notice")) {
		g_now += 1000;
		const auto op = step.at("op").get<std::string>();
		if (op == "arm") {
			const auto& e = step.at("event");
			const ProjectCreatedEvent event{e.at("repository").get<std::string>(), e.at("code").get<std::string>(), e.at("project").get<std::string>(),
				e.at("repoUrl").get<std::string>()};
			LAPILLI_CHECK(same(Json(ledgers.arm_project_notice(event)), step.at("result"), "arm"));
		} else if (op == "fail") {
			fail = true;
		} else {
			const auto repository = step.at("repository").get<std::string>();
			Json posted = Json::array();
			const auto outcome = handle_project_pushed([&] { return ledgers.claim_project_notice(repository); }, step.at("configured").get<bool>(),
				[&](const std::string& content) {
					if (fail) throw std::runtime_error("release Discord channel rejected request (500)");
					posted.push_back(content);
				});
			LAPILLI_CHECK(same(project_notice_outcome_json(outcome), step.at("outcome"), "pushed " + repository));
			LAPILLI_CHECK(same(posted, step.at("posted"), "posted " + repository));
		}
	}
	Json rows = Json::array();
	auto s = db.prepare("SELECT repository, code, project, repo_url, notified_at IS NOT NULL FROM project_notice_ledger ORDER BY repository");
	s.for_each([&](const lapilli::sqlite::Statement& row) {
		rows.push_back(Json{{"repository", row.column_optional<std::string>(0).value_or("")}, {"code", row.column_optional<std::string>(1).value_or("")},
			{"project", row.column_optional<std::string>(2).value_or("")}, {"repo_url", row.column_optional<std::string>(3).value_or("")},
			{"notified", row.column_optional<std::int64_t>(4).value_or(0)}});
	});
	LAPILLI_CHECK(same(rows, fixture().at("project_notice_rows"), "rows"));
}

LAPILLI_TEST("Cc 自身の配備: 版の比べ方と台帳の最後の版は TS 版と同じ") {
	for (const auto& c : fixture().at("self_deployment")) {
		const auto event = self_deployment_event(opt_text(c.at("current")), opt_text(c.at("previous")), "2.0.0", "2026-12-14T03:00:15.000Z");
		LAPILLI_CHECK(same(Json(event.has_value()), c.at("reported"), c.dump()));
		LAPILLI_CHECK(same(event ? deploy_event_json(*event) : Json(nullptr), c.at("event"), c.dump()));
	}
	TempDb temp;
	auto db = temp.open();
	ensure_deploy_ledger_schema(db);
	DeployLedgers ledgers(temp.open(), [] { return g_now; });
	for (const auto& step : fixture().at("deployment_ledger")) {
		g_now += 1000;
		const auto code = step.at("code").get<std::string>();
		if (step.contains("hash")) {
			LAPILLI_CHECK(same(Json(ledgers.claim_deployment(code, step.at("hash").get<std::string>())), step.at("claimed"), "claim"));
			const auto latest = ledgers.latest_deployment_hash("concordia");
			LAPILLI_CHECK(same(latest ? Json(*latest) : Json(nullptr), step.at("latest"), "latest"));
		} else {
			const auto latest = ledgers.latest_deployment_hash(code);
			LAPILLI_CHECK(same(latest ? Json(*latest) : Json(nullptr), step.at("latest"), "latest ghost"));
		}
	}
}

LAPILLI_TEST("知らせの台帳: 届かなかった宛先だけを、送り直しで届ける。送っている途中の同じ知らせは重ねない") {
	TempDb temp;
	auto db = temp.open();
	ensure_deploy_ledger_schema(db);
	DeployLedgers ledgers(std::move(db), [] { return g_now; });
	const std::vector<NotifyTarget> targets{{"discord", "discord"}, {"slack", "slack"}, {"cc-channel", ""}};
	std::set<std::string> down{"slack"};
	std::vector<std::string> sent;
	DeliveryPorts ports;
	const auto send = [&](const std::string& name) {
		if (down.contains(name)) throw std::runtime_error("down");
		sent.push_back(name);
	};
	ports.discord = [&](const std::string&, const std::string&) { send("discord"); };
	ports.slack = [&](const std::string&, const std::string&) { send("slack"); };
	ports.cc_channel = [&](const std::string&) { send("channel"); };
	auto configured = targets;
	const auto publish = [&] {
		sent.clear();
		ReleasePublishedEvent event;
		event.repository = "LUDIARS/Revisor";
		event.tag = "v1";
		return handle_release_published(event, ledgers.release(event.repository, event.tag), [&](const std::string&) { return configured; }, ports);
	};
	auto outcome = publish();
	LAPILLI_CHECK_EQ(outcome.results.failed.size(), std::size_t{1});
	LAPILLI_CHECK(sent == (std::vector<std::string>{"discord", "channel"}));
	//まだ落ちている
	outcome = publish();
	LAPILLI_CHECK(!outcome.duplicate && outcome.results.failed.size() == 1 && sent.empty());
	{
		//送っている途中に同じ知らせが来ても、二重に送らない
		const auto busy = ledgers.release("LUDIARS/Revisor", "v1");
		LAPILLI_CHECK(busy.begin({"slack:slack"}).has_value());
		LAPILLI_CHECK(publish().duplicate);
		busy.end();
	}
	down.clear();
	outcome = publish();
	LAPILLI_CHECK(!outcome.duplicate && outcome.results.failed.empty());
	LAPILLI_CHECK(sent == (std::vector<std::string>{"slack"}));
	LAPILLI_CHECK(publish().duplicate && sent.empty());
}

namespace {

//配る所の代わり。hold の間は、どの知らせも終わらない
struct SlowRun {
	std::mutex mutex;
	std::condition_variable changed;
	bool hold = false;
	int fails = 0;	//この回数だけ、届かなかった宛先を残す
	std::vector<std::string> ran;

	std::optional<NoticeAnswer> operator()(const std::string& kind, const Json& body) {
		std::unique_lock lock(mutex);
		ran.push_back(kind + " " + body.dump());
		changed.notify_all();
		changed.wait(lock, [this] { return !hold; });
		return NoticeAnswer{202, Json{{"ok", true}}, fails-- > 0};
	}
	void release() {
		{
			const std::lock_guard lock(mutex);
			hold = false;
		}
		changed.notify_all();
	}
	bool ran_times(std::size_t count) {
		std::unique_lock lock(mutex);
		return changed.wait_for(lock, std::chrono::seconds(60), [&] { return ran.size() >= count; });
	}
};

} // namespace

LAPILLI_TEST("知らせの受け付け: 1 秒で終わらなければ先に答え、残りは裏で配り、再起動の後も続ける (C++ 版だけの違い)") {
	TempDb temp;
	auto db = temp.open();
	ensure_deploy_ledger_schema(db);
	DeployLedgers ledgers(std::move(db), [] { return g_now; });
	SlowRun run;
	const auto call = [&run](const std::string& kind, const Json& body) { return run(kind, body); };
	NoticeDeskOptions options;
	options.retry_after = {std::chrono::milliseconds(1), std::chrono::milliseconds(1), std::chrono::milliseconds(1)};
	const auto empties = [&ledgers] {
		for (int i = 0; i < 6000 && !ledgers.kept_notices().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
		return ledgers.kept_notices().empty();
	};
	{
		options.wait = std::chrono::seconds(60);
		NoticeDesk desk(options, &ledgers, [] { return g_now; }, call, {});
		//間に合えば、その答え。届かなかった宛先は相手が知るので、こちらから送り直さない
		run.fails = 1;
		const auto answer = desk.submit("a", Json{{"n", 1}});
		LAPILLI_CHECK(answer && answer->left && answer->status == 202);
		LAPILLI_CHECK(empties());
		LAPILLI_CHECK_EQ(run.ran.size(), std::size_t{1});
	}
	{
		options.wait = std::chrono::milliseconds(20);
		NoticeDesk desk(options, &ledgers, [] { return g_now; }, call, {});
		run.hold = true;
		run.fails = 9;
		LAPILLI_CHECK(!desk.submit("b", Json{{"n", 2}}));
		//配っている途中の物があっても、次の知らせを待たせない
		LAPILLI_CHECK(!desk.submit("c", Json{{"n", 3}}));
		LAPILLI_CHECK(run.ran_times(3));
		LAPILLI_CHECK_EQ(ledgers.kept_notices().size(), std::size_t{2});
		run.release();
		//先に答えた知らせは、届かなかった宛先へ 3 回まで送り直す
		LAPILLI_CHECK(empties());
		LAPILLI_CHECK_EQ(run.ran.size(), std::size_t{1 + 2 * 4});
	}
	//配る前に落ちた物は続け、古すぎる物は捨てる
	run.fails = 0;
	run.ran.clear();
	ledgers.keep_notice("old", "{}");
	g_now += options.keep_ms + 1;
	ledgers.keep_notice("d", R"({"n":4})");
	NoticeDesk desk(options, &ledgers, [] { return g_now; }, call, {});
	desk.resume();
	LAPILLI_CHECK(empties());
	desk.stop();
	LAPILLI_CHECK(run.ran == std::vector<std::string>({R"(d {"n":4})"}));
}

LAPILLI_TEST("知らせの口は、裏で配る所があれば、間に合わないときに受け付けたことだけを答える (C++ 版だけの違い)") {
	RouteStage stage;
	SlowRun run;
	run.hold = true;
	NoticeDeskOptions options;
	options.wait = std::chrono::milliseconds(20);
	NoticeDesk desk(options, stage.ledgers.get(), [] { return g_now; },
		[&](const std::string& kind, const Json& body) {
			run(kind, body);
			return run_notice(*stage.runtime, kind, body, {});
		},
		{});
	http::DeployRouteDeps deps;
	deps.enabled = true;
	deps.runtime = stage.runtime.get();
	deps.desk = &desk;
	const Json token = fixture().at("route_settings").at("token");
	const Json body{{"source", "ergo-watch"}, {"runId", "desk-1"}, {"messages", Json::array({Json{{"text", "更新"}, {"private", false}}})}};
	const auto send = [&](const Json& value) { return http::handle_deploy_events(deps, post("/v1/events/package-updates", token, value), http::RequestContext{}); };
	LAPILLI_CHECK_EQ(send(Json::object())->status, 400);
	const auto accepted = send(body);
	LAPILLI_CHECK_EQ(accepted->status, 202);
	LAPILLI_CHECK_EQ(accepted->body, std::string(R"({"pending":true})"));
	run.release();
	desk.stop();
	LAPILLI_CHECK_EQ(stage.sent.size(), std::size_t{1});
	LAPILLI_CHECK(stage.ledgers->kept_notices().empty());
}

LAPILLI_TEST("サービスの知らせ: 鍵の名前で管制のチャンネルへ 1 回だけ出し、届かなければ同じ ID で送り直せる") {
	RouteStage stage;
	http::DeployRouteDeps deps;
	deps.enabled = true;
	deps.runtime = stage.runtime.get();
	http::RequestContext service;
	service.client = "ic-1";
	service.client_name = "genius";
	const auto send = [&](const http::RequestContext& context, const Json& body) { return http::handle_deploy_events(deps, post("/v1/notices", nullptr, body), context)->status; };
	const Json notice{{"notice_id", "run-1"}, {"text", "取り込みが FAIL @everyone"}};
	LAPILLI_CHECK_EQ(send({}, notice), 401);
	LAPILLI_CHECK_EQ(send(service, Json{{"text", "x"}}), 400);
	LAPILLI_CHECK_EQ(send(service, notice), 503);	//チャンネルが決まっていない
	stage.config->set(kSystemChannelKey, "123456789012345678");
	stage.sent = Json::array();
	LAPILLI_CHECK_EQ(send(service, notice), 502);
	stage.discord_fail = false;
	LAPILLI_CHECK_EQ(send(service, notice), 202);
	LAPILLI_CHECK_EQ(send(service, notice), 200);
	LAPILLI_CHECK_EQ(stage.sent.size(), std::size_t{2});
	const auto content = stage.sent.at(1).at("content").get<std::string>();
	LAPILLI_CHECK(content.find("genius") != std::string::npos && content.find("@everyone") == std::string::npos);
	service.client = "ic-2";	//別のサービスの同じ ID は別の知らせ
	LAPILLI_CHECK_EQ(send(service, notice), 202);
}

LAPILLI_TEST("checkout の配備の待ち: 再起動の後も続き、途中だった物はやり直さない") {
	TempDb temp;
	{
		auto db = temp.open();
		ensure_deploy_ledger_schema(db);
		DeployLedgers ledgers(std::move(db), [] { return g_now; });
		ledgers.queue_checkout("LUDIARS/Revisor", std::string("aaa"));
		ledgers.queue_checkout("LUDIARS/Revisor", std::string("aaa"));
		ledgers.queue_checkout("LUDIARS/Actio", std::nullopt);
		LAPILLI_CHECK_EQ(ledgers.start_checkout()->repository, std::string("LUDIARS/Revisor"));
	}
	DeployLedgers again(temp.open(), [] { return g_now; });
	const auto interrupted = again.take_interrupted_checkouts();
	LAPILLI_CHECK(interrupted.size() == 1 && interrupted[0].sha == std::optional<std::string>("aaa"));
	const auto next = again.start_checkout();
	LAPILLI_CHECK(next && next->repository == "LUDIARS/Actio" && !next->sha);
	again.finish_checkout(next->id);
	LAPILLI_CHECK(!again.start_checkout() && again.take_interrupted_checkouts().empty());
}

LAPILLI_TEST("Cc 自身の配備の知らせは台帳の前の版と比べ、同じ道で 1 回だけ配る (C++ 版の組み立て)") {
	RouteStage stage;
	LAPILLI_CHECK(!stage.runtime->report_self_deployment(std::string("abcdef123456"), "2.0.0", "2026-12-14T03:00:15.000Z"));	//前の版が無い
	stage.ledgers->claim_deployment("concordia", "1234567");
	g_now += 1000;
	LAPILLI_CHECK(stage.runtime->report_self_deployment(std::string("abcdef123456"), "2.0.0", "2026-12-14T03:00:15.000Z"));
	LAPILLI_CHECK(stage.sent.size() >= 1);
	LAPILLI_CHECK(stage.sent.at(0).at("content").get<std::string>() == "[concordia] デプロイ反映 1234567→abcdef1 / 2.0.0\n反映のみ（Revisor の差分情報を取得できませんでした）");
	stage.sent = Json::array();
	g_now += 1000;
	LAPILLI_CHECK(!stage.runtime->report_self_deployment(std::string("abcdef123456"), "2.0.0", "2026-12-14T03:00:15.000Z"));	//同じ版
	LAPILLI_CHECK(stage.sent.empty());
	LAPILLI_CHECK(read_package_version("/nonexistent/package.json") == "dev");
}

LAPILLI_TEST("確認の結果の本文 (C++ 版で足したもの): OK・NG だけ、メンションの並びを崩す") {
	LAPILLI_CHECK(!compose_confirm_result_notice("start", "revisor", "web-admin", "started").has_value());
	LAPILLI_CHECK(compose_confirm_result_notice("ok", "revisor", "s-1", "  main へ反映しました  ") ==
		std::optional<std::string>("【動作確認 OK】revisor (s-1)\nmain へ反映しました"));
	LAPILLI_CHECK(compose_confirm_result_notice("ng", "revisor", "web-admin", "") == std::optional<std::string>("【動作確認 NG】revisor (web-admin)"));
	const auto neutral = compose_confirm_result_notice("ok", "x", "y", "@everyone <@1>");
	LAPILLI_CHECK(neutral && neutral->find("@everyone") == std::string::npos && neutral->find("<@1>") == std::string::npos);
	//デプロイ通知のチャンネルへ送る。チャンネルが無ければ throw
	RouteStage stage;
	stage.runtime->post_deploy_channel("hello");
	LAPILLI_CHECK(stage.sent.size() == 1 && stage.sent.at(0).at("url").get<std::string>() == "https://discord.com/api/v10/channels/111111111111111111/messages");
	stage.config->set(kDeployChannelKey, "");
	LAPILLI_CHECK_THROWS(stage.runtime->post_deploy_channel("hello"));
	//system のチャンネル (checkout 前進の記録) は無ければ送らずに false
	LAPILLI_CHECK(!stage.runtime->post_system_channel("line"));
	stage.config->set(kSystemChannelKey, "999999999999999999");
	LAPILLI_CHECK(stage.runtime->post_system_channel("line"));
	LAPILLI_CHECK(stage.sent.back().at("url").get<std::string>() == "https://discord.com/api/v10/channels/999999999999999999/messages");
}
