// Domain: nexus-intake
// 機械の一覧の「不明」(計画の決定 68) と、全員の Nexus の使用量の集計 (計画の §9)。
//   TS 版と形を保つ所は native/parity/fixtures/machines.json (native/parity/tools/machines.mjs) と照らす。
//   処理を作り直した所 (再送・日の境・見せる範囲・値の検査・配った仕事との重なり) はここで確かめる。
#include "ai/budget.hpp"
#include "app/nexus_usage.hpp"
#include "http/cost_routes.hpp"
#include "http/monitor_routes.hpp"
#include "http/nexus_routes.hpp"
#include "http/not_ported_routes.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

std::int64_t at(const std::string& iso) { return *shared::parse_iso_ms(iso); }

struct Fixture {
	Json data = load_fixture("machines.json");
	std::int64_t now = data.at("now").get<std::int64_t>();
	TempDb files;
	nexus::ObservationStore observations;
	nexus::UsageStore usage{files.open()};
	federation::SitesRepo sites{files.open(), box(), [this] { return now / 1000; }};
	http::NexusRouteDeps nexus;
	http::MonitorRouteDeps monitor;
	std::map<std::string, std::string> tokens;

	Fixture() {
		for (const auto& site : data.at("sites")) register_site(site.at("id").get<std::string>(), site.at("name").get<std::string>());
		monitor.observations = &observations;
		monitor.accepts_observations = true;
		monitor.owners = {{"site-a", "user-a"}, {"site-b", "user-b"}};
		monitor.now_ms = [this] { return now; };
		monitor.sites = [this] { return app::machine_sites(sites.list(), {"site-a"}); };
		nexus.sites = &sites;
		nexus.observations = &observations;
		nexus.owners = monitor.owners;
		nexus.now_ms = monitor.now_ms;
		nexus.usage = {&usage, monitor.owners, monitor.sites, monitor.now_ms};
		nexus.usage_write_enabled = true;
	}
	void register_site(const std::string& id, const std::string& name) { tokens[id] = *sites.create(id, name); }

	static http::RequestContext admin() {
		http::RequestContext context;
		context.viewer.is_admin = true;
		return context;
	}
	static http::RequestContext user(const std::string& id) {
		http::RequestContext context;
		context.viewer.user_id = id;
		return context;
	}
	static lapilli::http::ServerRequest request(const std::string& method, const std::string& target, std::string body = {}) {
		lapilli::http::ServerRequest out;
		out.method = method;
		out.path = target.substr(0, target.find('?'));
		if (const auto mark = target.find('?'); mark != std::string::npos) out.query = target.substr(mark + 1);
		out.body = std::move(body);
		out.remote_address = "127.0.0.1";
		return out;
	}
	lapilli::http::ServerResponse post(const std::string& site, const std::string& body) {
		auto out = request("POST", "/v1/nexus/usage", body);
		out.headers.emplace_back("x-concordia-site-id", site);
		out.headers.emplace_back("authorization", "Bearer " + tokens[site]);
		return *http::handle_nexus(nexus, out, {});
	}
	Json send(const std::string& site, const Json& runs) {
		const auto got = post(site, Json{{"schemaVersion", 1}, {"runs", runs}}.dump());
		return Json{{"status", got.status}, {"body", Json::parse(got.body)}};
	}
	Json summary(const http::RequestContext& who, const std::string& query = "") {
		const auto got = http::handle_nexus(nexus, request("GET", "/v1/nexus/usage" + query), who);
		LAPILLI_CHECK_EQ(got->status, 200);
		return Json::parse(got->body);
	}
	Json cost(const http::RequestContext& who, const std::string& target) {
		const auto got = http::handle_cost(nexus.usage, request("GET", target), who);
		LAPILLI_CHECK_EQ(got->status, 200);
		LAPILLI_CHECK_EQ(std::string(lapilli::http::header_value(got->headers, "cache-control").value_or("")), std::string("private, no-store"));
		return Json::parse(got->body);
	}
	Json machines(const http::RequestContext& who) { return Json::parse(http::handle_monitor(monitor, request("GET", "/v1/machines"), who)->body).at("machines"); }
	void observe(const std::string& site, const Json& list, std::int64_t received, bool complete = false) {
		const Json body{{"schemaVersion", 1}, {"snapshot", Json{{"snapshotId", "s"}, {"complete", complete}, {"observedAt", "2026-12-24T00:00:00Z"}}}, {"observations", list}};
		const auto parsed = nexus::parse_observation_report(body.dump());
		LAPILLI_CHECK_EQ(parsed.error, std::string());
		observations.apply(site, *parsed.value, received);
	}
	//org_budget_ledger (TS 版と同じ形) に Cc 自身の行を置く
	void self_row(const std::string& id, const std::string& day, std::int64_t input, std::int64_t output, std::int64_t micro_usd, bool estimated = false, const std::string& subject = "self") {
		auto db = files.open();
		ai::ensure_budget_schema(db);
		db.exec("INSERT INTO org_budget_ledger (id, at, reserved_at, launch_kind, vendor, model, org_tier, company_tier, subject_tier, day_key, month_key, input_tokens, output_tokens, micro_usd, turns, "
				"reserved_micro_usd, price_version, estimated) VALUES ('" + id + "', 1, 1, 'self', 'anthropic', 'm', 'org:anthropic', 'company:hq', '" + subject + "', '" + day + "', '" + day.substr(0, 7) +
			"', " + std::to_string(input) + ", " + std::to_string(output) + ", " + std::to_string(micro_usd) + ", 1, 1, 'v', " + (estimated ? "1" : "0") + ")");
	}
};

Json run(const std::string& id, std::int64_t input, std::int64_t output, const Json& more = Json::object()) {
	Json out{{"runId", id}, {"revision", 1}, {"provider", "claude"}, {"contract", "subscription"}, {"outcome", "done"}, {"usedAt", "2026-12-24T00:00:00.000Z"}, {"inputTokens", input}, {"outputTokens", output}};
	out.update(more);
	return out;
}

const Json* row_of(const Json& rows, const char* key, const Json& value) {
	for (const auto& row : rows) {
		if (row.at(key) == value) return &row;
	}
	return nullptr;
}

federation::FinishedAssignment assignment(const std::string& id, std::optional<federation::TaskUsage> usage, federation::TaskOutcome outcome = federation::TaskOutcome::Done) {
	return {id, "site-a", "Concordia", "claude", federation::TaskContract::Subscription, outcome, usage};
}

} // namespace

LAPILLI_TEST("機械の一覧: 報告の届いている機械の行と並びは TS 版と同じ、途絶えた機械は不明") {
	Fixture f;
	for (const auto& o : f.data.at("observations")) f.observe(o.at("site").get<std::string>(), Json::array({o.at("observation")}), at(o.at("received").get<std::string>()));
	const auto got = f.machines(Fixture::admin());
	const auto& expected = f.data.at("machines").at("machines");
	LAPILLI_CHECK_EQ(got.size(), expected.size());
	for (std::size_t i = 0; i < expected.size(); ++i) {
		Json fields = Json::object();
		for (const auto& [key, value] : expected[i].items()) fields[key] = got[i].at(key);
		auto wanted = expected[i];
		//TS 版は途絶えた機械も「動いている物は 0」と書く。C++ 版は言い切らない
		const bool stale = wanted.at("host") == "site-b";
		if (stale) wanted["active"] = nullptr;
		LAPILLI_CHECK(same(fields, wanted, wanted.at("host").get<std::string>()));
		LAPILLI_CHECK_EQ(got[i].at("state"), Json(stale ? "unknown" : "reporting"));
		LAPILLI_CHECK_EQ(got[i].at("reason"), stale ? Json("report_stale") : Json(nullptr));
	}
	LAPILLI_CHECK_EQ(row_of(got, "host", "site-a")->at("name"), Json("本社PC"));
	LAPILLI_CHECK_EQ(row_of(got, "host", "site-a")->at("connected"), Json(true));
}

LAPILLI_TEST("機械の一覧: 1 度も報告の無い機械は数を null に、走行 0 件の報告は動いていないと分かる") {
	Fixture f;
	f.observe("site-a", Json::array(), f.now - 1000, true);
	auto got = f.machines(Fixture::admin());
	const auto& idle = *row_of(got, "host", "site-a");
	LAPILLI_CHECK_EQ(idle.at("state"), Json("reporting"));
	LAPILLI_CHECK_EQ(idle.at("active"), Json(0));
	LAPILLI_CHECK_EQ(idle.at("last_seen_at"), Json(f.now / 1000 - 1));
	const auto& silent = *row_of(got, "host", "site-b");
	LAPILLI_CHECK_EQ(silent.at("state"), Json("unknown"));
	LAPILLI_CHECK_EQ(silent.at("reason"), Json("never_reported"));
	for (const char* key : {"active", "lost", "ended", "abandoned", "last_seen_at", "last_report_at"}) LAPILLI_CHECK(silent.at(key).is_null());
	//15 分ちょうどまでは届いている
	f.now += nexus::kStaleAfterMs - 1000;
	LAPILLI_CHECK_EQ(row_of(f.machines(Fixture::admin()), "host", "site-a")->at("state"), Json("reporting"));
	f.now += 1;
	LAPILLI_CHECK_EQ(row_of(f.machines(Fixture::admin()), "host", "site-a")->at("state"), Json("unknown"));
	//連合の接続だけが見えている機械は、見えた時刻だけ出す
	f.sites.touch_seen("site-c");
	LAPILLI_CHECK_EQ(row_of(f.machines(Fixture::admin()), "host", "site-c")->at("last_seen_at"), Json(f.now / 1000));
	LAPILLI_CHECK_EQ(row_of(f.machines(Fixture::admin()), "host", "site-c")->at("state"), Json("unknown"));
	//持ち主は自分の機械だけ、ほかの人は空。失効した拠点は出さない
	LAPILLI_CHECK_EQ(f.machines(Fixture::user("user-b")).size(), std::size_t{1});
	LAPILLI_CHECK(f.machines(Fixture::user("someone")).empty());
	LAPILLI_CHECK(f.machines({}).empty());
	f.sites.revoke("site-c");
	f.observations.forget("site-c");
	LAPILLI_CHECK_EQ(f.machines(Fixture::admin()).size(), std::size_t{2});
	LAPILLI_CHECK_EQ(http::handle_monitor(f.monitor, Fixture::request("POST", "/v1/machines"), Fixture::admin())->status, 405);
	LAPILLI_CHECK(!http::handle_monitor(f.monitor, Fixture::request("GET", "/v1/machines-old"), Fixture::admin()).has_value());
	LAPILLI_CHECK(!http::not_ported_reason("/v1/machines").has_value());
}

LAPILLI_TEST("費用の画面の口: 同じ使用量を渡したときの形と足し方が TS 版と同じ") {
	Fixture f;
	for (const auto& item : f.data.at("usage")) LAPILLI_CHECK_EQ(f.send(item.at("site").get<std::string>(), Json::array({item.at("run")})).at("status"), Json(200));
	int n = 0;
	for (const auto& row : f.data.at("self")) f.self_row("s" + std::to_string(++n), row.at("day").get<std::string>(), row.at("input").get<std::int64_t>(), row.at("output").get<std::int64_t>(), 10);
	auto got = f.cost(Fixture::admin(), "/v1/cost/overview");
	for (const char* window : {"daily", "weekly"}) {
		auto& report = got["windows"][window];
		LAPILLI_CHECK_EQ(report["headOffice"].at("source"), Json("cc_ai"));
		report["headOffice"].erase("source");
		for (auto& row : report["subsidiaries"]) {
			LAPILLI_CHECK_EQ(row.at("state"), Json("reported"));
			row.erase("source");
			row.erase("state");
		}
	}
	LAPILLI_CHECK(same(got, f.data.at("overview"), "overview"));
	for (const auto& step : f.data.at("series")) {
		const auto target = step.at("target").get<std::string>();
		LAPILLI_CHECK(same(f.cost(Fixture::admin(), target), step.at("body"), target));
	}
	LAPILLI_CHECK(same(f.cost(Fixture::admin(), "/v1/cost/limit-timeseries"), f.data.at("limitSeries"), "limit-timeseries"));
	LAPILLI_CHECK(same(f.cost({}, "/v1/cost/limits/latest"), f.data.at("quotas"), "quotas"));
}

LAPILLI_TEST("報告の無い拠点は 0 ではなく不明。空の報告を送れば 0") {
	Fixture f;
	const auto tokens = [&](const std::string& site) {
		return row_of(f.cost(Fixture::admin(), "/v1/cost/overview").at("windows").at("daily").at("subsidiaries"), "id", site)->at("tokens");
	};
	LAPILLI_CHECK(tokens("site-a").is_null());
	LAPILLI_CHECK(f.summary(Fixture::admin()).at("total").is_null());
	LAPILLI_CHECK(row_of(f.summary(Fixture::admin()).at("sites"), "site_id", "site-a")->at("total").is_null());
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array()).at("body"), (Json{{"ok", true}, {"accepted", 0}, {"ignored", 0}}));
	LAPILLI_CHECK_EQ(tokens("site-a"), Json(0));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total"), (Json{{"runs", 0}, {"unknownRuns", 0}, {"inputTokens", 0}, {"outputTokens", 0}, {"cacheReadTokens", nullptr}, {"cacheCreationTokens", nullptr}, {"costUsd", nullptr}}));
	LAPILLI_CHECK(tokens("site-b").is_null());
	const auto sites = f.summary(Fixture::admin()).at("sites");
	LAPILLI_CHECK_EQ(row_of(sites, "site_id", "site-a")->at("state"), Json("reported"));
	LAPILLI_CHECK_EQ(row_of(sites, "site_id", "site-a")->at("lastReportedAt"), Json(shared::format_iso_ms(f.now)));
	LAPILLI_CHECK_EQ(row_of(sites, "site_id", "site-b")->at("state"), Json("unreported"));
	//報告が 2 時間より長く途絶えたら、行の無い拠点はまた不明
	f.now += 2 * 3'600'000 + 1;
	LAPILLI_CHECK(tokens("site-a").is_null());
	LAPILLI_CHECK_EQ(row_of(f.summary(Fixture::admin()).at("sites"), "site_id", "site-a")->at("state"), Json("stale"));
	//Cc 自身の AI の台帳が無ければ、本社の行も不明
	LAPILLI_CHECK(f.cost(Fixture::admin(), "/v1/cost/overview").at("windows").at("daily").at("headOffice").at("tokens").is_null());
}

LAPILLI_TEST("再送しても二重に数えない: 同じ走行は revision が大きい報告だけが置き換える") {
	Fixture f;
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({run("r1", 100, 10), run("r2", 5, 5)})).at("body").at("accepted"), Json(2));
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({run("r1", 100, 10), run("r2", 5, 5)})).at("body"), (Json{{"ok", true}, {"accepted", 0}, {"ignored", 2}}));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("inputTokens"), Json(105));
	//置き換え。足さない。古い報告が後から届いても戻らない
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({run("r1", 300, 30, {{"revision", 3}})})).at("body").at("accepted"), Json(1));
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({run("r1", 200, 20, {{"revision", 2}})})).at("body").at("ignored"), Json(1));
	const auto total = f.summary(Fixture::admin()).at("total");
	LAPILLI_CHECK_EQ(total.at("inputTokens"), Json(305));
	LAPILLI_CHECK_EQ(total.at("outputTokens"), Json(35));
	LAPILLI_CHECK_EQ(total.at("runs"), Json(2));
	//走行 ID は拠点ごと。ほかの拠点の同じ ID は別の走行
	f.send("site-b", Json::array({run("r1", 1, 1)}));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("runs"), Json(3));
	//DB を開き直しても残る
	nexus::UsageStore again(f.files.open());
	LAPILLI_CHECK_EQ(again.points(0).size(), std::size_t{3});
	LAPILLI_CHECK_EQ(again.last_reports().size(), std::size_t{2});
}

LAPILLI_TEST("動いている走行は、数の変わらない送り直しで受けた時刻だけが新しくなる") {
	Fixture f;
	const Json running{{"outcome", "running"}, {"revision", 2}};
	const auto alive = [&] { return f.usage.running(f.now - nexus::kStaleAfterMs).size(); };
	f.send("site-a", Json::array({run("long", 100, 10, running)}));
	f.now += nexus::kStaleAfterMs + 1;
	LAPILLI_CHECK_EQ(alive(), std::size_t{0});
	LAPILLI_CHECK_EQ(f.send("site-a", Json::array({run("long", 999, 99, running)})).at("body").at("ignored"), Json(1));
	LAPILLI_CHECK_EQ(alive(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("inputTokens"), Json(100));	//数は前のまま
	//古い報告と、もう終わった走行は動いている扱いに戻さない
	f.send("site-a", Json::array({run("long", 100, 10, {{"outcome", "done"}, {"revision", 3}})}));
	f.send("site-a", Json::array({run("long", 100, 10, {{"outcome", "running"}, {"revision", 3}})}));
	LAPILLI_CHECK_EQ(alive(), std::size_t{0});
}

LAPILLI_TEST("Cc が配った仕事: 結果の使用量は割り当て 1 件 1 行、同じ割り当ての Nexus の報告があればそちらだけ") {
	Fixture f;
	LAPILLI_CHECK(f.usage.record_task(assignment("asg-1", federation::TaskUsage{100, 10}), f.now));
	LAPILLI_CHECK(!f.usage.record_task(assignment("asg-1", federation::TaskUsage{100, 10}), f.now));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("inputTokens"), Json(100));
	LAPILLI_CHECK_EQ(row_of(f.summary(Fixture::admin()).at("sites"), "site_id", "site-a")->at("state"), Json("tasks_only"));
	//結果 → 報告の順
	f.send("site-a", Json::array({run("r1", 90, 9, {{"assignmentId", "asg-1"}, {"projectKey", "Concordia"}})}));
	auto total = f.summary(Fixture::admin()).at("total");
	LAPILLI_CHECK_EQ(total.at("runs"), Json(1));
	LAPILLI_CHECK_EQ(total.at("inputTokens"), Json(90));
	//報告 → 結果の順
	LAPILLI_CHECK(total.at("cacheReadTokens").is_null());	//送ってこなかった数は 0 と書かない
	f.send("site-a", Json::array({run("r2", 7, 0, {{"assignmentId", "asg-2"}, {"cacheReadTokens", 40}})}));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("cacheReadTokens"), Json(40));
	LAPILLI_CHECK(!f.usage.record_task(assignment("asg-2", federation::TaskUsage{500, 0}), f.now));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("inputTokens"), Json(97));
	//ほかの拠点は、名前が同じでも消せない
	LAPILLI_CHECK(f.usage.record_task(assignment("asg-3", federation::TaskUsage{1000, 0}), f.now));
	f.send("site-b", Json::array({run("r3", 1, 0, {{"assignmentId", "asg-3"}})}));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("inputTokens"), Json(1098));
	//使用量の無い結果は「分からない」と数える。断った仕事は動いていないので残さない。桁の違う値は足さない
	LAPILLI_CHECK(f.usage.record_task(assignment("asg-4", std::nullopt, federation::TaskOutcome::Failed), f.now));
	LAPILLI_CHECK(!f.usage.record_task(assignment("asg-5", std::nullopt, federation::TaskOutcome::Declined), f.now));
	LAPILLI_CHECK(f.usage.record_task(assignment("asg-6", federation::TaskUsage{nexus::kMaxRunTokens + 1, 0}), f.now));
	total = f.summary(Fixture::admin()).at("total");
	LAPILLI_CHECK_EQ(total.at("unknownRuns"), Json(2));
	LAPILLI_CHECK_EQ(total.at("inputTokens"), Json(1098));
}

LAPILLI_TEST("台帳は受け付けた結果を 1 度だけ、鍵を放してから渡す。契約は配った先の種類で決まる") {
	std::vector<federation::FinishedAssignment> seen;
	std::optional<std::string> assigned;
	federation::TaskLedgerDeps deps;
	deps.send = [&](const std::string&, const federation::Frame& frame) {
		if (const auto* assign = std::get_if<federation::TaskAssignFrame>(&frame); assign && !assign->assignments.empty()) assigned = assign->assignments[0].assignment_id;
		return true;
	};
	deps.now = [] { return std::int64_t{1000}; };
	federation::TaskLedger ledger(deps);
	ledger.observe_results([&](const federation::FinishedAssignment& task) {
		seen.push_back(task);
		LAPILLI_CHECK_EQ(ledger.list().size(), std::size_t{1});	//鍵を持ったままなら、ここで止まる
	});
	federation::TaskClaimFrame claim;
	claim.request_id = "c1";
	claim.capacity = 1;
	claim.capabilities.runner_kind = federation::RunnerKind::Personal;
	claim.capabilities.providers = {"claude"};
	claim.capabilities.projects = {"Concordia"};
	claim.capabilities.contracts = {federation::TaskContract::Subscription};
	claim.capabilities.data_class_max = federation::TaskDataClass::Internal;
	ledger.handle_frame("site-a", claim);
	federation::SubmitTaskInput input;
	input.project = "Concordia";
	input.provider = "claude";
	input.brief = "x";
	input.stage = federation::TaskStage::Work;
	ledger.submit(input);
	LAPILLI_CHECK(assigned.has_value());
	federation::TaskResultFrame result;
	result.assignment_id = *assigned;
	result.summary = "済";
	result.usage = federation::TaskUsage{3, 4};
	ledger.handle_frame("site-b", result);	//持ち主でない拠点の結果は断る
	LAPILLI_CHECK(seen.empty());
	ledger.handle_frame("site-a", result);
	ledger.handle_frame("site-a", result);
	LAPILLI_CHECK_EQ(seen.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(seen[0].runner_id, std::string("site-a"));
	LAPILLI_CHECK_EQ(seen[0].project, std::string("Concordia"));
	LAPILLI_CHECK(seen[0].contract == federation::TaskContract::Subscription);
	LAPILLI_CHECK_EQ(seen[0].usage->output_tokens, std::int64_t{4});
}

LAPILLI_TEST("日の境は日本時間の 0 時。日・週・プロジェクト・契約ごとに足す") {
	Fixture f;
	LAPILLI_CHECK_EQ(nexus::jst_date(nexus::jst_day(at("2026-12-23T14:59:59.999Z"))), std::string("2026-12-23"));
	LAPILLI_CHECK_EQ(nexus::jst_date(nexus::jst_day(at("2026-12-23T15:00:00.000Z"))), std::string("2026-12-24"));
	LAPILLI_CHECK_EQ(nexus::jst_date(nexus::jst_week_start(nexus::jst_day(at("2026-12-24T00:00:00Z")))), std::string("2026-12-21"));
	LAPILLI_CHECK_EQ(nexus::jst_week_start(4), std::int64_t{4});	//1970-01-05 は月曜
	LAPILLI_CHECK_EQ(nexus::jst_week_start(0), std::int64_t{-3});
	f.send("site-a", Json::array({run("a", 1, 0, {{"usedAt", "2026-12-23T23:59:59.999+09:00"}, {"projectKey", "Lapilli"}}), run("b", 10, 0, {{"usedAt", "2026-12-24T00:00:00+09:00"}}),
		run("c", 100, 0, {{"usedAt", "2026-12-17T23:59:59+09:00"}}), run("d", 1000, 5, {{"usedAt", "2026-12-20T12:00:00+09:00"}, {"projectKey", "Lapilli"}, {"contract", "org-key"}, {"costUsd", 1.25}})}));
	const auto days = f.summary(Fixture::admin());
	LAPILLI_CHECK_EQ(days.at("from"), Json("2026-12-18"));
	LAPILLI_CHECK_EQ(days.at("to"), Json("2026-12-24"));
	LAPILLI_CHECK_EQ(days.at("periods").size(), std::size_t{3});	//使った日だけ
	LAPILLI_CHECK_EQ(row_of(days.at("periods"), "from", "2026-12-23")->at("inputTokens"), Json(1));
	LAPILLI_CHECK_EQ(row_of(days.at("periods"), "from", "2026-12-24")->at("inputTokens"), Json(10));
	LAPILLI_CHECK_EQ(row_of(days.at("projects"), "projectKey", "Lapilli")->at("inputTokens"), Json(1001));
	LAPILLI_CHECK_EQ(days.at("projects").back().at("projectKey"), Json(nullptr));
	LAPILLI_CHECK_EQ(row_of(days.at("contracts"), "contract", "org-key")->at("costUsd"), Json(1.25));
	LAPILLI_CHECK(row_of(days.at("contracts"), "contract", "subscription")->at("costUsd").is_null());
	const auto weeks = f.summary(Fixture::admin(), "?unit=week&days=7");
	LAPILLI_CHECK_EQ(weeks.at("from"), Json("2026-12-14"));	//頭を月曜へ広げる
	LAPILLI_CHECK_EQ(row_of(weeks.at("periods"), "from", "2026-12-14")->at("inputTokens"), Json(1100));
	LAPILLI_CHECK_EQ(row_of(weeks.at("periods"), "from", "2026-12-21")->at("inputTokens"), Json(11));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin(), "?days=1").at("total").at("inputTokens"), Json(10));
	for (const char* query : {"?unit=month", "?days=0", "?days=367", "?days=-1", "?days=1.5", "?days=", "?days=99999999999999999999"}) {
		LAPILLI_CHECK_EQ(http::handle_nexus(f.nexus, Fixture::request("GET", std::string("/v1/nexus/usage") + query), Fixture::admin())->status, 400);
	}
}

LAPILLI_TEST("見せる範囲: 個人契約のトークン数は管理者と本人だけ。他人の分は合計にも名前にも出ない") {
	Fixture f;
	f.send("site-a", Json::array({run("mine", 11, 0, {{"outcome", "running"}, {"projectKey", "Alpha"}})}));
	f.send("site-b", Json::array({run("theirs", 700, 0, {{"outcome", "running"}, {"projectKey", "Beta"}, {"provider", "codex"}})}));
	f.send("site-c", Json::array({run("unmapped", 9000, 0, {{"outcome", "running"}, {"projectKey", "Gamma"}})}));
	f.self_row("s1", "2026-12-24", 5, 5, 2'000'000);
	f.self_row("s2", "2026-12-24", 0, 0, 500'000, true);
	f.self_row("s3", "2026-12-24", 999, 0, 1, false, "person:x");	//Cc 自身でない行は数えない
	const auto all = f.summary(Fixture::admin());
	LAPILLI_CHECK_EQ(all.at("total").at("inputTokens"), Json(9711));
	LAPILLI_CHECK_EQ(all.at("ccAi"), (Json{{"runs", 2}, {"unknownRuns", 1}, {"inputTokens", 5}, {"outputTokens", 5}, {"cacheReadTokens", 0}, {"cacheCreationTokens", 0}, {"costUsd", 2.5}}));
	const auto mine = f.summary(Fixture::user("user-a"));
	LAPILLI_CHECK_EQ(mine.at("total").at("inputTokens"), Json(11));
	LAPILLI_CHECK_EQ(mine.at("sites").size(), std::size_t{1});
	LAPILLI_CHECK(mine.at("ccAi").is_null());
	for (const char* path : {"/v1/cost/overview", "/v1/cost/timeseries"}) {
		const auto text = f.cost(Fixture::user("user-a"), path).dump() + mine.dump();
		for (const char* secret : {"theirs", "unmapped", "Beta", "Gamma", "codex", "site-b", "site-c", "ノート", "700", "9000", "9711"}) LAPILLI_CHECK(text.find(secret) == std::string::npos);
	}
	LAPILLI_CHECK_EQ(f.cost(Fixture::user("user-a"), "/v1/cost/overview").at("windows").at("daily").at("totalTokens"), Json(11));
	//誰でもない人 (手元の loopback も同じ) と、持ち主でない人には空
	for (const auto& who : {http::RequestContext{}, Fixture::user("someone")}) {
		LAPILLI_CHECK(f.summary(who).at("sites").empty());
		LAPILLI_CHECK(f.summary(who).at("total").is_null());
		LAPILLI_CHECK(f.cost(who, "/v1/cost/overview").at("windows").at("weekly").at("totalTokens").is_null());
		LAPILLI_CHECK(f.cost(who, "/v1/cost/overview").at("channels").empty());
		LAPILLI_CHECK(f.cost(who, "/v1/cost/timeseries").at("points").empty());
	}
	//動いている走行は、報告が 15 分途絶えたら載せない
	LAPILLI_CHECK_EQ(f.cost(Fixture::admin(), "/v1/cost/overview").at("channels").size(), std::size_t{3});
	f.now += nexus::kStaleAfterMs + 1;
	LAPILLI_CHECK(f.cost(Fixture::admin(), "/v1/cost/overview").at("channels").empty());
}

LAPILLI_TEST("本文の検査: 負の数・大きすぎる値・プラン名や残量・会話の本文は断り、1 件でも違えば何も残さない") {
	Fixture f;
	const auto rejected = [&](const Json& more, const std::string& reason) {
		const auto got = f.send("site-a", Json::array({run("ok", 1, 1), run("bad", 1, 1, more)}));
		LAPILLI_CHECK_EQ(got.at("status"), Json(400));
		LAPILLI_CHECK_EQ(got.at("body").at("error"), Json("invalid_body"));
		const auto detail = got.at("body").at("detail").get<std::string>();
		if (detail != "body.runs[1]." + reason) std::cerr << detail << "\n";
		LAPILLI_CHECK(detail == "body.runs[1]." + reason);
	};
	const std::string range = ": expected integer 0..1000000000000";
	rejected({{"inputTokens", -1}}, "inputTokens" + range);
	rejected({{"outputTokens", nexus::kMaxRunTokens + 1}}, "outputTokens" + range);
	rejected({{"inputTokens", 18446744073709551615ULL}}, "inputTokens" + range);
	rejected({{"inputTokens", 1e300}}, "inputTokens" + range);
	rejected({{"inputTokens", 1.5}}, "inputTokens" + range);
	rejected({{"inputTokens", "5"}}, "inputTokens" + range);
	rejected({{"inputTokens", nullptr}}, "inputTokens" + range);
	rejected({{"cacheReadTokens", -5}}, "cacheReadTokens" + range);
	rejected({{"revision", -1}}, "revision: expected integer 0..9007199254740991");
	for (const char* key : {"plan", "planName", "usedWeeklyPct", "remaining", "resetWeeklyAt", "prompt", "transcript", "summary", "host"}) rejected({{key, "Max 20x"}}, std::string(key) + ": unknown key");
	rejected({{"runId", "この会話の本文です"}}, "runId: only letters, digits and ._:/@[]- are allowed");
	rejected({{"model", "please fix it"}}, "model: only letters, digits and ._:/@[]- are allowed");
	rejected({{"projectKey", "a\nb"}}, "projectKey: must be one line");
	rejected({{"contract", "max"}}, "contract: unexpected value");
	rejected({{"outcome", "ok"}}, "outcome: unexpected value");
	rejected({{"usedAt", "2026-12-24"}}, "usedAt: expected ISO 8601 time with offset");
	rejected({{"usedAt", shared::format_iso_ms(f.now + nexus::kFutureSlackMs + 1)}}, "usedAt: out of range");
	rejected({{"startedAt", "2026-12-24T00:00:00.001Z"}}, "startedAt: must not be after usedAt");
	rejected({{"costUsd", 1}}, "costUsd: only for org-key runs");
	rejected({{"contract", "org-key"}, {"costUsd", -0.01}}, "costUsd: out of range");
	rejected({{"contract", "org-key"}, {"costUsd", 100001}}, "costUsd: out of range");
	rejected({{"runId", "ok"}}, "runId: duplicated");
	LAPILLI_CHECK(f.summary(Fixture::admin()).at("total").is_null());
	LAPILLI_CHECK_EQ(row_of(f.summary(Fixture::admin()).at("sites"), "site_id", "site-a")->at("state"), Json("unreported"));
	for (const std::string body : {"", "[]", "{", R"({"schemaVersion":2,"runs":[]})", R"({"schemaVersion":1})", R"({"schemaVersion":1,"runs":[],"plan":"x"})", R"({"schemaVersion":1,"runs":{}})"}) {
		LAPILLI_CHECK_EQ(f.post("site-a", body).status, 400);
	}
	Json many = Json::array();
	for (int i = 0; i < 201; ++i) many.push_back(run("r" + std::to_string(i), nexus::kMaxRunTokens, nexus::kMaxRunTokens, {{"contract", "org-key"}, {"model", "claude-opus-5-5[1m]"}}));
	LAPILLI_CHECK_EQ(f.send("site-a", many).at("status"), Json(400));
	many.erase(200);
	//上限の値を 200 件足しても溢れない
	LAPILLI_CHECK_EQ(f.send("site-a", many).at("status"), Json(200));
	LAPILLI_CHECK_EQ(f.summary(Fixture::admin()).at("total").at("inputTokens"), Json(200 * nexus::kMaxRunTokens));
}

LAPILLI_TEST("口の守り: 拠点のトークンが要る。旗が切なら受けず、読む口は動く。DB が無ければ 503") {
	Fixture f;
	const std::string body = Json{{"schemaVersion", 1}, {"runs", Json::array({run("r1", 1, 1)})}}.dump();
	auto request = Fixture::request("POST", "/v1/nexus/usage", body);
	LAPILLI_CHECK_EQ(http::handle_nexus(f.nexus, request, Fixture::admin())->status, 401);	//管理者でも、拠点を名乗らなければ書けない
	request.headers.emplace_back("x-concordia-site-id", "site-b");
	request.headers.emplace_back("authorization", "Bearer " + f.tokens["site-a"]);
	LAPILLI_CHECK_EQ(http::handle_nexus(f.nexus, request, {})->status, 401);	//ほかの拠点を名乗れない
	request.headers[0].second = "site-a";
	http::RequestContext tunnel;
	tunnel.public_side = true;
	LAPILLI_CHECK_EQ(http::handle_nexus(f.nexus, request, tunnel)->status, 403);
	LAPILLI_CHECK_EQ(http::handle_nexus(f.nexus, Fixture::request("PUT", "/v1/nexus/usage"), Fixture::admin())->status, 405);
	f.nexus.usage_write_enabled = false;
	const auto off = http::handle_nexus(f.nexus, request, {});
	LAPILLI_CHECK_EQ(off->status, 503);
	LAPILLI_CHECK_EQ(Json::parse(off->body), (Json{{"error", "nexus_usage_disabled"}}));
	LAPILLI_CHECK(f.summary(Fixture::admin()).at("total").is_null());
	f.sites.revoke("site-a");
	f.nexus.usage_write_enabled = true;
	LAPILLI_CHECK_EQ(http::handle_nexus(f.nexus, request, {})->status, 401);
	f.nexus.usage.store = nullptr;
	LAPILLI_CHECK_EQ(http::handle_nexus(f.nexus, Fixture::request("GET", "/v1/nexus/usage"), Fixture::admin())->status, 503);
	LAPILLI_CHECK_EQ(http::handle_cost(f.nexus.usage, Fixture::request("GET", "/v1/cost/overview"), Fixture::admin())->status, 503);
	//写さない口は理由付き 404 へ回る
	LAPILLI_CHECK(!http::handle_cost(f.nexus.usage, Fixture::request("GET", "/v1/cost/one-shots"), Fixture::admin()).has_value());
	LAPILLI_CHECK(!http::handle_cost(f.nexus.usage, Fixture::request("POST", "/v1/cost/overview"), Fixture::admin()).has_value());
	LAPILLI_CHECK(!http::handle_cost(f.nexus.usage, Fixture::request("GET", "/v1/cost-feed"), Fixture::admin()).has_value());
	LAPILLI_CHECK(http::not_ported_reason("/v1/cost/one-shots").has_value());
}

LAPILLI_TEST("組み立て: 旗を立てたのに DB が無ければ起動を断る。切なら台帳の結果もためない") {
	Fixture f;
	http::RouteDeps deps;
	bool refused = false;
	try {
		app::connect_nexus_usage(deps, nullptr, nullptr, true, {});
	} catch (const std::runtime_error&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
	app::connect_nexus_usage(deps, &f.usage, nullptr, false, {});
	LAPILLI_CHECK(deps.nexus.usage.store == &f.usage);
	LAPILLI_CHECK(!deps.nexus.usage_write_enabled);
	const auto rows = f.sites.list();
	LAPILLI_CHECK_EQ(app::machine_sites(rows, {}).size(), std::size_t{3});
}
