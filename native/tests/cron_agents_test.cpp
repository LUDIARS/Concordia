// Domain: parttimer-review-scheduling
// P9 の 17 段め (計画の決定 71): 定時ジョブの予定・材料・指令の口・結果の文が TS 版 (native/parity/tools/cron-agents.mjs) と同じかを見る。
#include "cron/instructions.hpp"
#include "cron/jobs.hpp"
#include "cron/schedule.hpp"
#include "cron/sources.hpp"
#include "http/admin_settings_routes.hpp"
#include "http/cron_job_routes.hpp"
#include "http/instruction_routes.hpp"
#include "http/not_ported_routes.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;
namespace fs = std::filesystem;

namespace {

const Json& data() {
	static const Json kData = load_fixture("cron-agents.json");
	return kData;
}
std::string text(const Json& value) { return value.get<std::string>(); }
std::int64_t ms(const Json& iso) { return *shared::parse_iso_ms(text(iso)); }

service_status::StatusSnapshot snapshot() {
	service_status::StatusSnapshot out;
	for (const auto& site : data().at("snapshot").at("sites")) out.sites.push_back({text(site.at("id")), text(site.at("name")), site.at("self").get<bool>()});
	for (const auto& row : data().at("snapshot").at("services")) {
		service_status::StatusService service;
		service.site_id = text(row.at("siteId"));
		service.code = text(row.at("code"));
		service.name = text(row.at("name"));
		if (row.at("project").is_string()) service.project = text(row.at("project"));
		using service_status::Health;
		for (const auto health : {Health::up, Health::down, Health::unknown, Health::unmonitored}) {
			if (text(row.at("state")) == service_status::health_name(health)) service.state = health;
		}
		out.services.push_back(std::move(service));
	}
	return out;
}

struct Work {
	TempDb temp;
	std::string root = fs::canonical(temp.dir).string();
	Work() {
		for (const auto& [path, body] : data().at("files").items()) {
			fs::create_directories((fs::path(root) / path).parent_path());
			std::ofstream(fs::path(root) / path, std::ios::binary) << text(body);
		}
	}
	[[nodiscard]] cron::GitRead git() const {
		return [this](const std::string& path, const std::vector<std::string>& args) -> std::optional<std::string> {
			auto key = path.substr(root.size() + 1);
			for (const auto& arg : args) key += " " + arg;
			const auto& known = data().at("git");
			return known.contains(key) ? std::optional(text(known.at(key))) : std::nullopt;
		};
	}
};

lapilli::http::ServerRequest request_of(const std::string& method, const std::string& target, const Json& step) {
	lapilli::http::ServerRequest request;
	request.method = method;
	request.target = target;
	const auto mark = target.find('?');
	request.path = target.substr(0, mark);
	if (mark != std::string::npos) request.query = target.substr(mark + 1);
	request.remote_address = "127.0.0.1";
	request.body = step.at("raw") == Json(true) ? text(step.at("body")) : step.at("body").is_null() ? std::string() : lapilli::json::stringify(step.at("body"));
	if (step.contains("headers")) {
		for (const auto& [name, value] : step.at("headers").items()) request.headers.emplace_back(name, text(value));
	}
	return request;
}

} // namespace

LAPILLI_TEST("ジョブの一覧と予定の時刻 (日本時間) は TS 版と同じ") {
	const auto& expected = data().at("jobs");
	LAPILLI_CHECK_EQ(cron::jobs().size(), expected.size());
	const auto from = data().at("window").at(0).get<std::int64_t>();
	const auto until = data().at("window").at(1).get<std::int64_t>();
	for (std::size_t i = 0; i < expected.size(); ++i) {
		const auto& job = cron::jobs()[i];
		const Json got{{"name", job.name}, {"cron", job.cron}, {"kind", job.kind}, {"title", job.title}, {"body", job.body}};
		LAPILLI_CHECK(same(got, expected[i], std::string(job.name)));
		const auto schedule = cron::parse_schedule(job.cron);
		Json fires = Json::array();
		//見回りと同じく、間を細かく刻んで順に見る (7 分ごと。同じ予定を 2 度見ない)
		for (auto at = from - 1; at < until - 1;) {
			const auto next = std::min(at + 7 * 60'000, until - 1);
			if (const auto fired = cron::last_fire(schedule, at, next)) fires.push_back(shared::format_iso_ms(*fired));
			at = next;
		}
		LAPILLI_CHECK(same(fires, data().at("fires").at(std::string(job.name)), std::string(job.name)));
	}
	LAPILLI_CHECK(same(Json(cron::known_job_names()), data().at("allJobs"), "TS 版のジョブ"));
	for (const char* bad : {"* * * *", "60 * * * *", "*/5 * * * *", "0 0 L * *", "a b c d e"}) {
		bool refused = false;
		try {
			cron::parse_schedule(bad);
		} catch (const std::invalid_argument&) {
			refused = true;
		}
		LAPILLI_CHECK(refused);
	}
}

LAPILLI_TEST("伏せる・収める・並べる・崩す決まりは TS 版と同じ") {
	for (const auto& [index, row] : data().at("scrub").items()) LAPILLI_CHECK_EQ(cron::scrub_text(text(row.at(0))), text(row.at(1)));
	for (const auto& row : data().at("lines")) LAPILLI_CHECK_EQ(cron::neutralize_line(text(row.at(0)), row.at(1).get<std::size_t>()), text(row.at(2)));
	for (const auto& row : data().at("labels")) LAPILLI_CHECK_EQ(cron::agent_label(text(row.at(0))), text(row.at(1)));
	for (const auto& row : data().at("canonical")) LAPILLI_CHECK_EQ(cron::canonical_json(row.at(0)), text(row.at(1)));
	for (const auto& row : data().at("agents")) {
		const auto choice = cron::parse_agent(row.at(0));
		const Json got = choice.error.empty() ? Json{{"ok", true}, {"agent", org::or_null(choice.agent)}} : Json{{"ok", false}, {"error", choice.error}};
		LAPILLI_CHECK(same(got, row.at(1), row.at(0).dump()));
	}
	for (const auto& row : data().at("fit")) {
		Json got;
		try {
			got = cron::fit_params(row.at("envelope"), row.at("data"), row.at("limit").get<std::size_t>());
			LAPILLI_CHECK_EQ(lapilli::json::stringify(got), lapilli::json::stringify(row.at("result")));
		} catch (const std::exception& error) {
			LAPILLI_CHECK_EQ(std::string(error.what()), text(row.at("error")));
		}
	}
	for (const auto& row : data().at("views")) {
		const auto& view = row.at("view");
		LAPILLI_CHECK_EQ(cron::result_post(text(row.at("kind")), {text(view.at("title")), text(view.at("agent")), text(view.at("status")), text(view.at("summary")), view.at("detail"), text(view.at("instructionId")), view.contains("application")}),
			text(row.at("post")));
	}
}

LAPILLI_TEST("ジョブごとの題・本文・材料は TS 版と同じ") {
	Work work;
	const auto map = cron::read_service_map(work.root);
	cron::Sources sources;
	sources.services = snapshot;
	sources.review_targets = [&] { return cron::read_review_targets(work.root, map, work.git()); };
	sources.articles = [&] { return cron::read_articles(work.root); };
	sources.dependency_repos = [&] { return cron::read_dependency_repos(work.root, map, " ludiars ", work.git()); };
	sources.last_summary = [](const std::string& job) { return job == "deps-sweep-daily" ? std::nullopt : std::optional("前回 " + job); };
	sources.mail_sweep = [](const std::string&) { return std::optional(data().at("sweep")); };
	sources.kaizen_facts = [](const cron::KaizenDay& day) {
		auto out = data().at("facts");
		out["days"] = {shared::format_iso_ms(day.start), shared::format_iso_ms(day.end)};
		return out;
	};
	sources.project_codes = [] { return std::vector<std::string>{"Cc", "Al", "Ge"}; };
	for (const auto& row : data().at("instructions")) {
		const auto* job = cron::find_job(text(row.at("name")));
		const auto params = cron::build_params(*job, ms(row.at("firedAt")), sources);
		LAPILLI_CHECK_EQ(std::string(job->title), text(row.at("title")));
		LAPILLI_CHECK_EQ(std::string(job->body), text(row.at("body")));
		LAPILLI_CHECK_EQ(lapilli::json::stringify(*params), lapilli::json::stringify(row.at("params")));
	}
	sources.mail_sweep = [](const std::string&) { return std::optional<Json>(); };
	LAPILLI_CHECK(!cron::build_params(*cron::find_job("quaestor-mail-sweep"), 0, sources));	//同じ回をほかが動かしている
	LAPILLI_CHECK(same(cron::parse_numstat(text(data().at("numstat").at(0))), data().at("numstat").at(1), "numstat"));
	for (const auto& row : data().at("origins")) LAPILLI_CHECK(same(org::or_null(cron::github_url(text(row.at(0)), "LUDIARS")), row.at(1), text(row.at(0))));
}

LAPILLI_TEST("Quaestor のメールの取り込みは 1 回だけ頼み、渡してよい欄だけにする") {
	for (const auto& scene : data().at("mailScenes")) {
		Json calls = Json::array();
		std::size_t at = 0;
		const auto result = cron::sweep_mail([&] { return scene.at("port").is_null() ? std::nullopt : std::optional(scene.at("port").get<int>()); }, [&](const lapilli::http::ClientRequest& request) {
			calls.push_back(request.method + " " + request.url);
			const auto reply = at < scene.at("replies").size() ? scene.at("replies").at(at++) : Json(nullptr);
			if (reply.is_null()) throw std::runtime_error("down");
			lapilli::http::ClientResponse response;
			response.status = reply.at(0).get<int>();
			response.body = lapilli::json::stringify(reply.at(1));
			return response;
		});
		LAPILLI_CHECK_EQ(lapilli::json::stringify(result), lapilli::json::stringify(scene.at("result")));
		LAPILLI_CHECK(same(calls, scene.at("calls"), text(scene.at("name"))));
	}
}

LAPILLI_TEST("提案と人の判断のカードへの分け方と、その報告は TS 版と同じ") {
	for (const auto& row : data().at("applications")) {
		const auto* job = cron::find_job(text(row.at("job")));
		const Json instruction{{"id", "inst:dots:20261224T000000Z:abcdef"}, {"agent", "dots"}, {"title", "題"}, {"result_summary", "まとめ"}, {"params", lapilli::json::stringify(row.at("params"))},
			{"result_detail", row.at("detail").is_null() ? Json(nullptr) : Json(lapilli::json::stringify(row.at("detail")))}};
		Json proposed = Json::array();
		Json cards = Json::array();
		cron::ProposalPorts ports;
		ports.propose = [&](const cron::ProposalPlan::Fix& fix) {
			if (row.at("broken") == Json(true)) throw std::runtime_error("db");
			proposed.push_back(Json{{"kind", "kaizen-fix"}, {"sourceKey", fix.key}, {"project", fix.project}, {"title", fix.title}, {"body", fix.body}, {"originRef", instruction.at("id")}, {"issuer", "dots"}});
		};
		ports.card = [&](const std::string& key, const std::string& project, const std::string& summary) { cards.push_back(Json{{"key", key}, {"project", project}, {"summary", summary}}); };
		const auto report = cron::apply_proposals(*job, instruction, {"Cc", "Al", "Ge"}, ports);
		LAPILLI_CHECK_EQ(report, text(row.at("report")));
		LAPILLI_CHECK(same(proposed, row.at("proposed"), "提案"));
		LAPILLI_CHECK(same(cards, row.at("cards"), "カード"));
	}
}

LAPILLI_TEST("指令の口 (受け取り・受領・結果・一覧・公開側の鍵) と表は TS 版と同じ") {
	TempDb temp;
	auto db = temp.open();
	cron::ensure_schema(db);
	org::Store store(temp.open(), cron::integer_columns());
	auto now = data().at("start").get<std::int64_t>();
	int serial = 0;
	cron::Instructions instructions(store, [&] { return now; }, [&] {
		char out[8];
		std::snprintf(out, sizeof out, "%06x", ++serial);
		return std::string(out);
	});
	http::InstructionRouteDeps deps;
	deps.instructions = &instructions;
	deps.public_host = "cc.example.com";
	deps.token = [] { return std::optional<std::string>("key-1"); };
	for (const auto& step : data().at("flow")) {
		now += step.at("after").get<std::int64_t>() * 1000;
		if (step.contains("add")) {
			const auto& params = step.at("add").at("params");
			const auto made = instructions.register_once({text(step.at("add").at("agent")), "題 " + text(params.at("job")), "本文", params, text(params.at("job"))});
			LAPILLI_CHECK(same(Json{{"kind", made.created ? "registered" : "duplicate"}, {"id", made.id}}, step.at("made"), "登録"));
			continue;
		}
		auto path = text(step.at("path"));
		if (path == "/" || path.starts_with("/?")) path = path.substr(1);
		const auto name = text(step.at("method")) + " " + path + " " + step.at("body").dump().substr(0, 120) + step.at("headers").dump();
		const auto answer = http::handle_instructions(deps, request_of(text(step.at("method")), "/v1/instructions" + path, step));
		LAPILLI_CHECK_EQ(name + std::to_string(answer->status), name + std::to_string(step.at("status").get<int>()));
		if (step.at("answer") == Json{{"error", "not_found"}}) continue;	//突き合わせの側に無い道の答え
		auto body = lapilli::json::parse(answer->body);
		if (body.contains("data") && body.at("data").contains("instructions")) {
			for (auto& row : body.at("data").at("instructions")) row.erase("delivery");	//C++ 版だけの欄
		}
		LAPILLI_CHECK_EQ(name + lapilli::json::stringify(body), name + lapilli::json::stringify(step.at("answer")));
	}
	for (const auto& [job, summary] : data().at("lastSummaries").items()) LAPILLI_CHECK(same(org::or_null(instructions.last_done_summary(job)), summary, job));
	for (const auto& [table, shape] : data().at("columns").items()) LAPILLI_CHECK(same(table_shape(db, table), shape, table));

	// TLS終端からの転送を手元の操作と誤認しない。本文の解釈より先に拒否。
	for (const auto* header : {"Forwarded", "X-Forwarded-For", "x-forwarded-proto", "x-real-ip", "via", "cf-ray", "cloudfront-viewer-address", "origin", "sec-fetch-site"}) {
		for (const auto* suffix : {"?agent=muse", "/example/ack", "/example/result", "/history"}) {
			const std::string path = suffix;
			auto proxy = request_of(path == "/history" || path.front() == '?' ? "GET" : "POST", "/v1/instructions" + path, Json{{"raw", false}, {"body", nullptr}});
			proxy.headers.emplace_back(header, "test");
			LAPILLI_CHECK_EQ(http::handle_instructions(deps, proxy)->status, path == "/history" ? 403 : 401);
		}
	}
	auto screen = request_of("GET", "/v1/instructions/history?limit=50", Json{{"raw", false}, {"body", nullptr}});
	screen.headers.emplace_back("sec-fetch-site", "same-origin");
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, screen)->status, 200);
	screen.headers.emplace_back("via", "gateway");
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, screen)->status, 403);
	auto signed_poll = request_of("GET", "/v1/instructions?agent=dots", Json{{"raw", false}, {"body", nullptr}});
	signed_poll.headers.emplace_back("forwarded", "test");
	signed_poll.headers.emplace_back("authorization", "key-1");
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, signed_poll)->status, 200);
	signed_poll.headers.emplace_back("Authorization", "key-1");
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, signed_poll)->status, 401);
	signed_poll.headers.back().first = "x-excubitor-token";
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, signed_poll)->status, 401);

	//持ち主の機械でも、ほかの機械から来た要求は鍵が要る。依頼の口は横取りしない
	auto far = request_of("GET", "/v1/instructions?agent=dots", Json{{"raw", false}, {"body", nullptr}});
	far.remote_address = "192.168.0.9";
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, far)->status, 401);
	deps.token = [] { return std::optional<std::string>(); };	//鍵が無ければ、何を持ってきても通さない
	far.headers.emplace_back("x-excubitor-token", "");
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, far)->status, 401);
	LAPILLI_CHECK(!http::handle_instructions(deps, request_of("POST", "/v1/instructions/desk-requests", Json{{"raw", false}, {"body", nullptr}})));
	auto large = request_of("POST", "/v1/instructions/x/ack", Json{{"raw", false}, {"body", nullptr}});
	large.body = std::string(64 * 1024 + 1, ' ');
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, large)->status, 413);
	LAPILLI_CHECK_EQ(http::handle_instructions(deps, request_of("POST", "/v1/instructions", Json{{"raw", false}, {"body", nullptr}}))->status, 404);	//登録の口は無い
}

LAPILLI_TEST("カイゼンの集計は TS 版と同じ件数で、表が無ければ空にする") {
	TempDb temp;
	auto db = temp.open();
	cron::ensure_schema(db);
	org::Store store(temp.open(), {"count"});
	const cron::KaizenDay day{text(data().at("day").at("date")), data().at("day").at("start").get<std::int64_t>(), data().at("day").at("end").get<std::int64_t>()};
	LAPILLI_CHECK_EQ(cron::previous_day(day.end + 9 * 3'600'000).start, day.start);
	const auto facts = [&] { return store.read([&](org::Tx& tx) { return cron::kaizen_facts(tx, day); }); };
	LAPILLI_CHECK_EQ(lapilli::json::stringify(facts()), std::string(R"({"failed_runs":[],"failed_cron_jobs":[],"human_waiting":0,"instruction_requeues":null,"hook_denials":[]})"));
	db.exec("CREATE TABLE delegation_runs(id TEXT, call_name TEXT, status TEXT, error TEXT, finished_at INTEGER, triggered_by TEXT);"
			"CREATE TABLE session_events(kind TEXT, ts INTEGER, payload TEXT);"
			"CREATE TABLE control_cards(id TEXT, source_key TEXT, raised_at INTEGER, closed_at INTEGER, discarded_at INTEGER);"
			"CREATE TABLE schema_migrations(name TEXT, applied_at INTEGER);");
	store.write([&](org::Tx& tx) {
		for (const auto& entry : data().at("factSql")) {
			std::string columns;
			std::string marks;
			std::vector<Json> values;
			for (const auto& [column, value] : entry.at(1).items()) {
				columns += (columns.empty() ? "" : ", ") + column;
				marks += marks.empty() ? "?" : ", ?";
				values.push_back(value);
			}
			tx.exec("INSERT INTO " + text(entry.at(0)) + "(" + columns + ") VALUES (" + marks + ")", values);
		}
		return tx.exec("INSERT INTO schema_migrations VALUES ('cron-agent-job-evidence', ?)", {day.start + 1});
	});
	LAPILLI_CHECK_EQ(lapilli::json::stringify(facts()), lapilli::json::stringify(data().at("factsNew")));
	store.write([&](org::Tx& tx) { return tx.exec("UPDATE schema_migrations SET applied_at = ?", {day.start}); });
	LAPILLI_CHECK_EQ(lapilli::json::stringify(facts()), lapilli::json::stringify(data().at("factsOld")));
}

LAPILLI_TEST("宛先の設定の口は TS 版と同じで、旗が切なら書けない") {
	TempDb temp;
	settings::ConfigTables tables(temp.open(), box());
	http::CronJobRouteDeps deps{true, &tables};
	http::RequestContext admin;
	admin.admin_actor = web_sso::AdminActor::Allowed;
	for (const auto& step : data().at("adminFlow")) {
		const auto name = text(step.at("method")) + " " + text(step.at("path")) + " " + step.at("body").dump();
		const auto answer = http::handle_cron_jobs(deps, request_of(text(step.at("method")), text(step.at("path")), step), admin);
		LAPILLI_CHECK_EQ(name + std::to_string(answer->status), name + std::to_string(step.at("status").get<int>()));
		LAPILLI_CHECK_EQ(name + answer->body, name + lapilli::json::stringify(step.at("answer")));
	}
	const Json none{{"raw", false}, {"body", nullptr}};
	deps.enabled = false;
	LAPILLI_CHECK_EQ(http::handle_cron_jobs(deps, request_of("GET", "/v1/admin/cron-jobs", none), admin)->status, 200);
	const auto refused = http::handle_cron_jobs(deps, request_of("PUT", "/v1/admin/cron-jobs/kaizen-daily/agent", none), admin);
	LAPILLI_CHECK_EQ(refused->status, 503);
	LAPILLI_CHECK(refused->body.find("cron_agents_disabled") != std::string::npos);
	deps.enabled = true;
	const auto anonymous = http::handle_cron_jobs(deps, request_of("PUT", "/v1/admin/cron-jobs/kaizen-daily/agent", none), {});
	LAPILLI_CHECK(anonymous->status >= 400 && anonymous->status != 404);
	LAPILLI_CHECK(!http::handle_cron_jobs({}, request_of("GET", "/v1/admin/cron-jobs", none), admin));
	LAPILLI_CHECK(!http::not_ported_reason("/v1/admin/cron-jobs-agent-fallback"));
}
