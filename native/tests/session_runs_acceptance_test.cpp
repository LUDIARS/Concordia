// Domain: session-runs
// 本物で動かした 1 件の検収 (spec/feature/session-run-acceptance.md)。台帳の一覧は本物の台帳から、結果の写しは本物の git から作る。起動口・ランナー・答えは偽物。
#include "interfaces/run_check_command.hpp"
#include "session_runs/results_clone.hpp"
#include "session_runs_support.hpp"

#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <fstream>
#include <sstream>

using namespace concordia;
using namespace concordia::test;
namespace runs = concordia::session_runs;
using runs::Mark;

namespace {

namespace fs = std::filesystem;

//結果のリポジトリ。枝は作らず、コミットだけを積む (道具が見るのはコミット)
struct ResultsRepo {
	TempDb place;
	ResultsRepo() { git({"init", "--quiet"}); }
	[[nodiscard]] fs::path folder() const { return fs::path(place.dir); }
	std::string git(std::vector<std::string> args) const {
		lapilli::process::Spec spec;
		spec.argv = {"git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false"};
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.cwd = folder();
		const auto result = lapilli::process::run(spec);
		if (!result.ok()) throw lapilli::test::Failure("git " + args.front() + " failed: " + result.err);
		return lapilli::text::js_trim(result.out);
	}
	std::string commit(const std::map<std::string, std::string>& files) const {
		git({"rm", "-r", "--quiet", "--ignore-unmatch", "."});
		for (const auto& [name, text] : files) {
			std::ofstream(folder() / name, std::ios::binary) << text;
			git({"add", "--", name});
		}
		git({"commit", "--quiet", "--allow-empty", "-m", "result"});
		return git({"rev-parse", "HEAD"});
	}
};

struct Trial {
	std::map<std::string, std::string> files = {{"answer.md", "2 と 3 を足すと 5\n"}};
	Json document = Json::object();	//run.json を変える欄
	Json receipt = Json{{"result", "accepted"}, {"remoteId", "remote-1"}};
	bool report = true;
	std::optional<runs::WorkflowAttempt> place;

	RunWorld world;
	ResultsRepo repo;
	std::string request;
	Json view;

	//頼みから結果までを 1 度通し、台帳の一覧を取る
	void run() {
		world.ready();
		auto submission = *runs::parse_submission(world.order("trial-1").dump()).value;
		submission.workflow_attempt = place;
		request = world.ledger->submit(submission).run.at("requestId").get<std::string>();
		const auto row = world.reserved().at(0);
		const auto attempt = row.at("attemptId").get<std::string>();
		LAPILLI_CHECK(world.site("site-a", "POST", "/launch", FakeLauncher::ask_of(row)).body.at("granted").get<bool>());
		LAPILLI_CHECK(world.site("site-a", "POST", "/receipt", merged(Json{{"schemaVersion", 1}, {"attemptId", attempt}}, receipt)).body.at("recorded").get<bool>());
		world.net.now += kRunMinute;
		FakeRunner runner{world, attempt};
		LAPILLI_CHECK_EQ(runner.claim(), std::string());
		if (report) LAPILLI_CHECK(runner.report().body.at("accepted").get<bool>());
		const auto branch = "claude/run-" + lapilli::crypto::sha256_hex(attempt);
		const Json made{{"ref", branch + "-files"}, {"commit", repo.commit(files)}, {"count", files.size()}};
		const auto body = runner.finish_body();
		const auto root = merged(Json{{"contract", "cc-run-branch/1"}, {"attemptId", attempt}, {"finish", Json{{"seq", 1}, {"body", body}, {"files", made}}}}, document);
		const Json evidence{{"repository", "ludiars/runs"}, {"ref", branch}, {"commit", repo.commit({{"run.json", root.dump()}})}, {"files", made}};
		LAPILLI_CHECK_EQ(runner.finish_status(Json{{"evidence", evidence}}), std::string("accepted"));
		view = world.admin_view();
	}
	Json& row() { return view.at("runs").at(0); }
	runs::Acceptance judge(runs::AcceptanceRoute route = runs::AcceptanceRoute::Routine, const Json& steps = nullptr, bool with_results = true) {
		const auto results = runs::open_results_clone(repo.folder());
		LAPILLI_CHECK(results.has_value());
		return *runs::judge_acceptance(view, {request, route}, with_results ? &*results : nullptr, steps);
	}
};

const runs::AcceptanceStage& stage(const runs::Acceptance& value, const std::string& id) {
	for (const auto& each : value.stages) {
		if (each.id == id) return each;
	}
	throw lapilli::test::Failure("no stage " + id);
}
//"S1:passed S2:passed …" のうち、合格でない段だけ
std::string rest(const runs::Acceptance& value) {
	std::string out;
	for (const auto& each : value.stages) {
		if (each.mark != Mark::Passed) out += (out.empty() ? "" : " ") + each.id + ":" + std::string(runs::name_of(each.mark));
	}
	return out;
}
//ある段が不合格で、後の段は見ていない
void breaks_at(const runs::Acceptance& value, const std::string& id) {
	LAPILLI_CHECK(value.mark == Mark::Failed);
	bool after = false;
	for (const auto& each : value.stages) {
		LAPILLI_CHECK_EQ(each.id + std::string(runs::name_of(each.mark)), each.id + (each.id == id ? "failed" : after ? "undetermined" : each.mark == Mark::NotApplicable ? "not_applicable" : "passed"));
		after = after || each.id == id;
	}
	LAPILLI_CHECK(after);
}
Json steps_of(const std::string& request, const Json& kick = Json::object()) {
	return Json{{"run", Json{{"id", "run-1"}}}, {"kicks", Json::array({merged(Json{{"state", "ask"}, {"request", request}, {"finishedAt", "2026-12-29T06:03:00.000Z"}, {"outcome", "finished"}}, kick)})}};
}

} // namespace

LAPILLI_TEST("本物の台帳と git で通した 1 件は、ワークフローの記録まで渡せば全部の段が合格。正式な合格とは言わない") {
	Trial t;
	t.place = runs::WorkflowAttempt{"run-1", "ask", 1};
	t.run();
	const auto judged = t.judge(runs::AcceptanceRoute::Routine, steps_of(t.request));
	LAPILLI_CHECK_EQ(rest(judged), std::string());
	LAPILLI_CHECK(judged.mark == Mark::Passed);
	const auto record = runs::acceptance_json(judged, {t.request, runs::AcceptanceRoute::Routine});
	LAPILLI_CHECK_EQ(record.at("machine").get<std::string>(), std::string("passed"));
	LAPILLI_CHECK_EQ(record.at("formal"), Json(false));
	LAPILLI_CHECK_EQ(record.at("people").size(), std::size_t{4});
}

LAPILLI_TEST("証拠を渡していない段は、合格にせず判定できないにする") {
	Trial t;
	t.place = runs::WorkflowAttempt{"run-1", "ask", 1};
	t.run();
	const auto judged = t.judge(runs::AcceptanceRoute::Routine, nullptr, false);
	LAPILLI_CHECK_EQ(rest(judged), std::string("S8:undetermined S9:undetermined S10:undetermined"));
	LAPILLI_CHECK(judged.mark == Mark::Undetermined);
	//ワークフローからの頼みでなければ、届いたかは人が見る
	Trial direct;
	direct.run();
	LAPILLI_CHECK_EQ(rest(direct.judge()), std::string("S10:undetermined"));
}

LAPILLI_TEST("始まる前に終わった頼みは、起きなかった段で不合格になり、後の段は見ない") {
	RunWorld w;
	w.ready();
	const auto id = w.submit(w.order("late")).body.at("run").at("requestId").get<std::string>();
	const auto look = [&] { return *runs::judge_acceptance(w.admin_view(), {id}, nullptr, nullptr); };
	LAPILLI_CHECK_EQ(stage(look(), "S3").detail, std::string("まだ起きていない。いまは reserved"));
	LAPILLI_CHECK(look().mark == Mark::Undetermined);
	w.net.now += 16 * kRunMinute;
	LAPILLI_CHECK_EQ(w.state(id), std::string("expired"));
	breaks_at(look(), "S3");
	//登録の範囲の外
	const auto denied = w.submit(w.order("other", Json{{"operation", "publish"}})).body.at("run").at("requestId").get<std::string>();
	breaks_at(*runs::judge_acceptance(w.admin_view(), {denied}, nullptr, nullptr), "S1");
	LAPILLI_CHECK(!runs::judge_acceptance(w.admin_view(), {"nobody"}, nullptr, nullptr));
}

LAPILLI_TEST("受付は、ルーティンなら番号が要り、窓の CLI なら unknown が正しい") {
	Trial lost;
	lost.receipt = Json{{"result", "unknown"}};
	lost.run();
	breaks_at(lost.judge(runs::AcceptanceRoute::Routine), "S4");
	LAPILLI_CHECK_EQ(rest(lost.judge(runs::AcceptanceRoute::Window)), std::string("S10:undetermined"));
	lost.row()["receipt"] = nullptr;
	LAPILLI_CHECK_EQ(rest(lost.judge(runs::AcceptanceRoute::Window)), std::string("S4:undetermined S10:undetermined"));
	lost.row()["receipt"] = Json{{"result", "refused"}, {"remoteId", nullptr}};
	breaks_at(lost.judge(runs::AcceptanceRoute::Window), "S4");
}

LAPILLI_TEST("1 度だけの事が 2 度あれば不合格。最初の記録が残っていなければ数えない") {
	Trial t;
	t.run();
	const auto events = t.row().at("events");
	const auto with = [&](const char* kind) {
		auto more = events;
		more.push_back(Json{{"at", "2026-12-29T06:00:00.000Z"}, {"kind", kind}, {"detail", ""}});
		t.row()["events"] = more;
		return t.judge();
	};
	breaks_at(with("reserved"), "S2");
	breaks_at(with("launching"), "S3");
	breaks_at(with("claimed"), "S5");
	auto cut = events;
	cut.erase(cut.size() - 1);	//一覧は新しい順
	t.row()["events"] = cut;
	LAPILLI_CHECK_EQ(rest(t.judge()), std::string("S2:undetermined S3:undetermined S5:undetermined S10:undetermined"));
	t.row()["events"] = events;
	t.row()["claimedAt"] = shared::format_iso_ms(kRunStart + 16 * kRunMinute);
	breaks_at(t.judge(), "S5");
}

LAPILLI_TEST("報告の前に終わった製品は、結果に始めたと書いてあれば動いたと数える") {
	Trial t;
	t.report = false;
	t.run();
	LAPILLI_CHECK_EQ(rest(t.judge()), std::string("S10:undetermined"));
	LAPILLI_CHECK_EQ(rest(t.judge(runs::AcceptanceRoute::Routine, nullptr, false)), std::string("S6:undetermined S8:undetermined S9:undetermined S10:undetermined"));
}

LAPILLI_TEST("成功以外の終わり方・片付け残り・人が書いた結論は、合格にしない") {
	Trial t;
	t.run();
	const auto good = t.row();
	const auto with = [&](const Json& more) {
		t.row() = merged(good, more);
		return t.judge();
	};
	for (const char* state : {"failed", "cancelled", "unknown"}) breaks_at(with(Json{{"state", state}}), "S7");
	breaks_at(with(Json{{"state", "unknown"}, {"resolution", Json{{"conclusion", "succeeded"}}}}), "S7");
	breaks_at(with(Json{{"cleanup", Json{{"state", "leftover"}, {"remaining", 1}}}}), "S7");
	breaks_at(with(Json{{"cleanup", nullptr}}), "S7");
	breaks_at(with(Json{{"evidence", nullptr}}), "S8");
}

LAPILLI_TEST("結果の枝が別の試行の物・違う結果・違うファイルなら不合格。写しに無いコミットは決めつけない") {
	for (const Json& wrong : {Json{{"attemptId", "e1-0.other"}}, Json{{"contract", "other/1"}}, Json{{"finish", Json{{"seq", 1}, {"body", Json{{"outcome", "failed"}}}}}},
			 Json{{"finish", Json{{"seq", 1}, {"body", Json{{"outcome", "succeeded"}}}}}}}) {
		Trial t;
		t.document = wrong;
		t.run();
		breaks_at(t.judge(), "S8");
	}
	Trial t;
	t.run();
	t.row()["evidence"]["commit"] = std::string(40, 'c');
	LAPILLI_CHECK_EQ(rest(t.judge()), std::string("S8:undetermined S10:undetermined"));
}

LAPILLI_TEST("答えが無い・空・秘密らしい文字・数の違いは不合格。値は記録に載せない") {
	const std::string secret = std::string("gh") + "p_" + std::string(36, 'x');
	const std::vector<std::map<std::string, std::string>> bad = {{{"other.md", "x"}}, {{"answer.md", " \n"}}, {{"answer.md", "鍵は " + secret + " です"}}, {{"answer.md", "ok"}, {"log.txt", "token=" + secret}}};
	for (const auto& files : bad) {
		Trial t;
		t.files = files;
		t.run();
		const auto judged = t.judge();
		breaks_at(judged, "S9");
		LAPILLI_CHECK(runs::acceptance_json(judged, {t.request}).dump().find(secret) == std::string::npos);
	}
	Trial t;
	t.run();
	const auto evidence = t.row().at("evidence");
	t.row()["evidence"].erase("files");
	t.row()["evidence"]["filesProblem"] = "none";
	breaks_at(t.judge(), "S8");	//run.json にはファイルの場所がある
	t.row()["evidence"] = evidence;
	LAPILLI_CHECK_EQ(rest(t.judge(runs::AcceptanceRoute::None)), std::string("S4:not_applicable S10:undetermined"));
}

LAPILLI_TEST("段が受けた記録: 別の実行・受け手が無い・二重・失敗・まだ、を分ける") {
	Trial t;
	t.place = runs::WorkflowAttempt{"run-1", "ask", 1};
	t.run();
	const auto look = [&](const Json& steps) { return t.judge(runs::AcceptanceRoute::Routine, steps); };
	auto other = steps_of(t.request);
	other["run"]["id"] = "run-2";
	LAPILLI_CHECK_EQ(rest(look(other)), std::string("S10:undetermined"));
	breaks_at(look(steps_of("another")), "S10");
	breaks_at(look(steps_of(t.request, Json{{"error", "job-failed"}})), "S10");
	LAPILLI_CHECK_EQ(rest(look(steps_of(t.request, Json{{"finishedAt", nullptr}}))), std::string("S10:undetermined"));
	auto twice = steps_of(t.request);
	twice["kicks"].push_back(twice["kicks"][0]);
	breaks_at(look(twice), "S10");
	twice["kicks"][1]["request"] = "another";
	LAPILLI_CHECK_EQ(rest(look(twice)), std::string("S10:undetermined"));
}

LAPILLI_TEST("run-check: ファイルだけを読み、終わり方で合否を分ける。Cc へは何も送らない") {
	Trial t;
	t.place = runs::WorkflowAttempt{"run-1", "ask", 1};
	t.run();
	std::map<std::string, std::string> files = {{"view.json", t.view.dump()}, {"steps.json", steps_of(t.request).dump()}, {"broken.json", "{"}, {"other.json", "{}"}};
	std::ostringstream out;
	std::ostringstream err;
	int sent = 0;
	interfaces::CliDeps deps;
	deps.fetch = [&](const lapilli::http::ClientRequest&) -> lapilli::http::ClientResponse {
		++sent;
		throw std::runtime_error("no network");
	};
	deps.read_file = [&](const std::string& path) { return files.contains(path) ? std::optional(files.at(path)) : std::nullopt; };
	deps.out = &out;
	deps.err = &err;
	const auto run = [&](std::vector<std::string> args) {
		out.str("");
		args.insert(args.begin(), "run-check");
		return interfaces::run_cli(args, deps);
	};
	const std::vector<std::string> base = {"--ledger", "view.json", "--request", t.request, "--route", "routine"};
	const auto with = [&](std::vector<std::string> more) {
		more.insert(more.begin(), base.begin(), base.end());
		return run(more);
	};
	LAPILLI_CHECK_EQ(with({"--results", t.repo.place.dir, "--workflow-run", "steps.json"}), 0);
	LAPILLI_CHECK_EQ(Json::parse(out.str()).at("machine").get<std::string>(), std::string("passed"));
	LAPILLI_CHECK_EQ(with({}), 4);
	LAPILLI_CHECK_EQ(with({"--results", t.repo.place.dir, "--answer", "none.md"}), 1);
	LAPILLI_CHECK_EQ(with({"--results", t.repo.place.dir + "/nowhere"}), 2);
	LAPILLI_CHECK_EQ(with({"--workflow-run", "broken.json"}), 2);
	LAPILLI_CHECK_EQ(with({"--token", "x"}), 2);
	LAPILLI_CHECK_EQ(with({"--answer"}), 2);
	LAPILLI_CHECK_EQ(run({"--ledger", "other.json", "--request", "x", "--route", "none"}), 2);
	LAPILLI_CHECK_EQ(run({"--ledger", "view.json", "--request", "x", "--route", "none"}), 2);
	LAPILLI_CHECK_EQ(run({"--ledger", "view.json", "--request", t.request, "--route", "cloud"}), 2);
	LAPILLI_CHECK_EQ(out.str(), std::string());
	LAPILLI_CHECK_EQ(sent, 0);
}
