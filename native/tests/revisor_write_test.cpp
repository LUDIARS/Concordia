// P7e: Revisor の書く側 (マージ・取り下げ・提出・直指定の提出)・Revisor の知らせ (checkout の公開と終局の見出し・巡回の代わり)。
// 期待値は TS 版 (src/pr/revisor-merge-outcome.ts・project-merge-authorization.ts・api/prs.ts の POST /local/:id/merge・/close・
// local-pr-submission.ts・submission-reconcile.ts・deploy/notice.ts) を native/parity/tools/revisor_write.mjs で動かして書き出したもの
// (native/parity/fixtures/revisor_write.json)。同じ入力で C++ 版の答えが同じかを見る (口の本文は一字一句)。
// 巡回の代わり・workspace roots・直指定の提出 (/tmp の使い捨ての git リポジトリ) は C++ 版だけのテスト
#include "pr/merge.hpp"
#include "pr/notices.hpp"
#include "pr/revisor_write.hpp"
#include "pr/submission.hpp"

#include <lapilli/json.hpp>
#include <lapilli/process.hpp>
#include <lapilli/test/check.hpp>

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace concordia;
using namespace concordia::pr;
using lapilli::json::Json;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/revisor_write.json", std::ios::binary);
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

std::optional<std::string> opt_text(const Json& value, const char* key) {
	if (!value.is_object() || !value.contains(key) || !value.at(key).is_string()) return std::nullopt;
	return value.at(key).get<std::string>();
}

Json opt_json(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

LocalPrSummary summary_of(const Json& value) {
	auto parsed = as_local_pr_summary(value);
	if (!parsed) throw std::runtime_error("bad summary in fixture: " + value.dump());
	return *parsed;
}

RepositoryRegistration registration(const std::string& repository, const std::string& root, const std::string& base) {
	return RepositoryRegistration{repository, root, base};
}

std::vector<RepositoryRegistration> fixture_registrations() {
	return {registration("LUDIARS/Concordia", "/w/Concordia", "main"), registration("LUDIARS/Revisor", "/w/Revisor", "Develop")};
}

bool contains(const std::set<std::string>& set, const std::string& value) { return set.count(value) > 0; }

} // namespace

// ---- マージの失敗の分け方 ----

LAPILLI_TEST("merge failures are classified like the TS edition") {
	for (const auto& item : fixture().at("merge_failures")) {
		const auto& input = item.at("input");
		MergeFailure failure;
		if (input.at("kind") == "plain") {
			const std::runtime_error error("x");
			failure = classify_merge_failure(&error);
		} else {
			std::optional<int> status;
			if (input.contains("status") && input.at("status").is_number()) status = input.at("status").get<int>();
			const RevisorMergeError error("m", status, opt_text(input, "revisorError"), input.value("timedOut", false));
			failure = classify_merge_failure(&error);
		}
		LAPILLI_CHECK(same(Json{{"reason", merge_failure_reason_name(failure.reason)}, {"detail", failure.detail}}, item.at("result"), input.dump()));
	}
	LAPILLI_CHECK(classify_merge_failure(nullptr).reason == MergeFailureReason::unknown);
}

// ---- プロジェクトの範囲 ----

LAPILLI_TEST("merge project scope matches project-merge-authorization.ts") {
	const std::set<std::string> registered{"LUDIARS/Concordia", "ludiars/revisor"};
	const std::set<std::string> team{"LUDIARS/Teamed"};
	for (const auto& item : fixture().at("merge_projects")) {
		const auto repository = item.at("repository").is_string() ? std::optional<std::string>(item.at("repository").get<std::string>()) : std::nullopt;
		const auto decision = decide_project_merge_authorization(repository, [&](const std::string& o) { return contains(registered, o); },
			[&](const std::string& o) { return contains(team, o); });
		Json actual = decision.allowed ? Json{{"allowed", true}, {"project", decision.project}, {"via", decision.via}}
									   : Json{{"allowed", false}, {"reason", decision.reason}, {"detail", decision.detail}};
		LAPILLI_CHECK(same(actual, item.at("result"), item.at("repository").dump()));
	}
}

// ---- マージと取り下げの口の手順 ----

LAPILLI_TEST("merge route steps and bodies match api/prs.ts") {
	const std::set<std::string> registered{"LUDIARS/Concordia", "ludiars/revisor"};
	const std::set<std::string> team{"LUDIARS/Teamed"};
	for (const auto& scenario : fixture().at("merge_route")) {
		bool merged = false;
		LocalPrActionDeps deps;
		deps.get_local_pr = [&](const std::string& id) -> std::optional<LocalPrTarget> {
			const auto& target = scenario.at("target");
			if (target.is_string()) throw std::runtime_error("lookup failed");
			if (target.is_null()) return std::nullopt;
			auto status = target.at("status").get<std::string>();
			if (merged && scenario.contains("after")) status = scenario.at("after").get<std::string>();
			return LocalPrTarget{target.value("id", id), target.at("repository").get<std::string>(), status};
		};
		deps.merge = [&](const std::string&) {
			merged = true;
			const auto& merge = scenario.at("merge");
			if (merge == "ok") return;
			if (merge == "plain") throw std::runtime_error("boom");
			std::optional<int> status;
			if (merge.contains("status") && merge.at("status").is_number()) status = merge.at("status").get<int>();
			throw RevisorMergeError("x", status, opt_text(merge, "revisorError"), merge.value("timedOut", false));
		};
		deps.is_registered_project = [&](const std::string& o) { return contains(registered, o); };
		deps.is_team_repo = [&](const std::string& o) { return contains(team, o); };
		std::vector<std::string> logs;
		deps.log = [&](const std::string& level, const std::string& message, const Json&) { logs.push_back(level + " " + message); };
		const auto result = run_local_pr_merge(deps, "lp-1", LocalPrRequester{"admin-token"}, std::string("s-1"));
		const auto& want = scenario.at("response");
		LAPILLI_CHECK_EQ(result.status, want.at("status").get<int>());
		LAPILLI_CHECK(same(result.body, want.at("body"), scenario.at("name").get<std::string>()));
		LAPILLI_CHECK(!logs.empty());	//監査はログに残す
	}
}

LAPILLI_TEST("close route trims the reason to 500 UTF-16 units and keeps the TS bodies") {
	for (const auto& scenario : fixture().at("close_route")) {
		std::optional<Json> received;
		LocalPrActionDeps deps;
		deps.close = [&](const std::string& id, const std::optional<std::string>& reason) {
			received = Json{{"id", id}, {"reason", opt_json(reason)}};
			if (scenario.at("fail").get<bool>()) throw std::runtime_error("Revisor local PR close failed (500) at http://127.0.0.1:1");
		};
		deps.log = [](const std::string&, const std::string&, const Json&) {};
		const auto reason = normalize_close_reason(scenario.at("reason"));
		const auto result = run_local_pr_close(deps, "lp-2", LocalPrRequester{"admin-token"}, std::nullopt, reason);
		const auto& want = scenario.at("response");
		LAPILLI_CHECK_EQ(result.status, want.at("status").get<int>());
		LAPILLI_CHECK(same(result.body, want.at("body"), scenario.at("name").get<std::string>()));
		LAPILLI_CHECK(received.has_value());
		LAPILLI_CHECK(same(*received, scenario.at("received"), "received " + scenario.at("name").get<std::string>()));
	}
	LAPILLI_CHECK(!normalize_close_reason(Json(12)).has_value());
}

LAPILLI_TEST("platform merge requester goes through the staff roster and the owner") {
	LocalPrMergeDeps deps;
	std::vector<std::string> merged;
	std::vector<Json> audits;
	deps.role_of = [](staff::Platform, const std::string& id) -> std::optional<staff::StaffRole> {
		if (id == "admin-1") return staff::StaffRole::executive;
		return std::nullopt;
	};
	deps.input_authority = [](staff::Platform, std::string_view id) { return id == "owner-1" ? staff::InputAuthority::owner : staff::InputAuthority::other; };
	deps.merge = [&](const std::string& id) {
		if (id == "bad") throw RevisorMergeError("Revisor local PR merge failed (409) at http://x", 409, std::string("conflict"));
		merged.push_back(id);
	};
	deps.audit = [&](const Json& audit) { audits.push_back(audit); };
	deps.log_error = [](const std::string&) {};
	auto request = LocalPrMergeRequest{"lp-1", "s-1", staff::Platform::discord, "owner-1", "discord:owner-1"};
	const auto owner = merge_local_pr_for_requester(deps, request);
	LAPILLI_CHECK(owner.merged);
	request.user_id = "admin-1";	//役職があっても持ち主でなければ断る
	LAPILLI_CHECK(!merge_local_pr_for_requester(deps, request).merged);
	request.user_id = "stranger";
	const auto stranger = merge_local_pr_for_requester(deps, request);
	LAPILLI_CHECK(!stranger.merged);
	LAPILLI_CHECK_EQ(stranger.reason, std::string("not_authorized"));
	request.user_id = "owner-1";
	request.local_pr_id = "bad";
	const auto failed = merge_local_pr_for_requester(deps, request);
	LAPILLI_CHECK_EQ(failed.reason, std::string("merge_failed"));
	LAPILLI_CHECK_EQ(failed.detail, std::string(kLocalPrMergeFailureDetail));
	LAPILLI_CHECK_EQ(merged.size(), std::size_t{1});
}

// ---- 提出の判断と提出 ----

LAPILLI_TEST("submission plans match planLocalPrSubmission") {
	for (const auto& item : fixture().at("plan")) {
		const auto& input = item.at("input");
		LocalPrPlanInput plan;
		plan.repository = opt_text(input, "repository");
		plan.branch = opt_text(input, "branch");
		plan.session_id = opt_text(input, "sessionId");
		plan.registrations = fixture_registrations();
		if (input.contains("open")) for (const auto& pr : input.at("open")) plan.open_pull_requests.push_back(summary_of(pr));
		plan.has_commits = input.value("hasCommits", false);
		plan.fast_lane = input.value("fastLane", false);
		LAPILLI_CHECK(same(local_pr_plan_json(plan_local_pr_submission(plan)), item.at("result"), input.dump()));
	}
}

LAPILLI_TEST("session-less submission matches submitSessionLocalPr (calls, input, result, notices)") {
	for (const auto& scenario : fixture().at("submit")) {
		const auto name = scenario.at("name").get<std::string>();
		Json calls = Json::array();
		std::vector<std::string> notified;
		int list_count = 0;
		LocalPrSubmissionDeps deps;
		deps.revisor.list_repositories = [&] {
			calls.push_back(Json{{"op", "listRepositories"}});
			if (scenario.value("failRepositories", false)) throw RevisorRequestError("Revisor /v1/repositories failed (500)", "http_error", 500);
			return fixture_registrations();
		};
		deps.revisor.list_local_pull_requests = [&](const std::optional<std::string>& repository) {
			calls.push_back(Json{{"op", "listLocalPullRequests"}, {"filter", repository ? Json{{"repository", *repository}} : Json(nullptr)}});
			list_count += 1;
			std::vector<LocalPrSummary> out;
			const char* key = list_count == 1 ? "open" : "reconcile";
			if (scenario.contains(key)) for (const auto& pr : scenario.at(key)) out.push_back(summary_of(pr));
			return out;
		};
		deps.revisor.submit = [&](const SubmitLocalPrInput& input) {
			Json in{{"repository", input.repository}, {"title", input.title}, {"body", input.body}, {"author", input.author}};
			if (input.session_id) in["sessionId"] = *input.session_id;
			in["headRef"] = input.head_ref;
			if (input.base_ref) in["baseRef"] = *input.base_ref;
			in["sourceLinks"] = Json::array();
			if (input.fast_lane) in["fastLane"] = true;
			calls.push_back(Json{{"op", "submit"}, {"input", in}});
			if (scenario.contains("submitError")) throw std::runtime_error(scenario.at("submitError").get<std::string>());
			LocalPrSummary pr;
			pr.id = "lp-new";
			pr.number = 42;
			pr.repository = input.repository;
			pr.head_ref = input.head_ref;
			pr.status = scenario.value("submitStatus", std::string("open"));
			pr.check_status = "queued";
			pr.session_id = input.session_id;
			pr.review_lane = input.fast_lane ? "fast" : "standard";
			return pr;
		};
		deps.revisor.retry = [&](const std::string& id, const std::optional<std::string>& session_id) {
			calls.push_back(Json{{"op", "retry"}, {"id", id}, {"sessionId", opt_json(session_id)}});
			return summary_of(Json{{"id", id}, {"number", 5}, {"repository", "LUDIARS/Concordia"}, {"headRef", scenario.at("request").at("branch")},
				{"status", "open"}, {"checkStatus", "queued"}, {"sessionId", "s-1"}, {"reviewLane", "standard"}});
		};
		deps.revisor.promote = [&](const std::string& id, const std::string& session_id) {
			calls.push_back(Json{{"op", "promote"}, {"id", id}, {"sessionId", session_id}});
			return summary_of(Json{{"id", id}, {"number", 5}, {"repository", "LUDIARS/Concordia"}, {"headRef", scenario.at("request").at("branch")},
				{"status", "open"}, {"checkStatus", "queued"}, {"sessionId", session_id}, {"reviewLane", "fast"}});
		};
		deps.list_branch_commits = [&](const std::string& repo_path, const std::string& base_ref, const std::string& branch) {
			calls.push_back(Json{{"op", "listBranchCommits"}, {"repoPath", repo_path}, {"baseRef", base_ref}, {"branch", branch}});
			return scenario.at("commits").get<std::vector<std::string>>();
		};
		deps.on_review_submitted = [&](const LocalPrSummary& pr, const std::string&) { notified.push_back(pr.id); };
		deps.log.info = [](const std::string&, const Json&) {};
		deps.log.warn = [](const std::string&, const Json&) {};
		const auto& request = scenario.at("request");
		LocalPrSubmissionRequest req;
		req.session_id = opt_text(request, "sessionId");
		req.repo_path = "/w/Concordia";
		req.repository = opt_text(request, "repository");
		req.branch = opt_text(request, "branch");
		req.pr_content = opt_text(request, "prContent");
		req.fast_lane = request.value("fastLane", false);
		const auto result = submit_local_pr(deps, req);
		LAPILLI_CHECK(same(local_pr_submission_json(result), scenario.at("result"), name));
		LAPILLI_CHECK(same(calls, scenario.at("calls"), "calls " + name));
		LAPILLI_CHECK(same(Json(notified), scenario.at("notified"), "notified " + name));
	}
}

LAPILLI_TEST("inconclusive submission errors match submission-reconcile.ts") {
	for (const auto& item : fixture().at("inconclusive")) {
		const auto message = item.at("message").get<std::string>();
		bool result = false;
		if (item.value("lookup", false)) {
			result = is_inconclusive_submission_error(RevisorRequestError(message, "lookup_failed"));
		} else {
			result = is_inconclusive_submission_error(std::runtime_error(message));
		}
		LAPILLI_CHECK_EQ(result, item.at("result").get<bool>());
	}
}

// ---- Revisor の知らせ ----

LAPILLI_TEST("checkout_published notices parse like deploy/notice.ts") {
	for (const auto& item : fixture().at("checkout_notices")) {
		LAPILLI_CHECK(same(checkout_published_json(parse_checkout_published_notice(item.at("text").get<std::string>())), item.at("result"),
			item.at("text").get<std::string>()));
	}
}

LAPILLI_TEST("terminal headlines are the first lines gen5 review expects") {
	LAPILLI_CHECK_EQ(revisor_terminal_headline("merged", "LUDIARS/Concordia", 12),
		std::string("✅ Revisor レビュー完了: LUDIARS/Concordia#12 は Test OK で自動マージされました。"));
	LAPILLI_CHECK_EQ(revisor_terminal_headline("failed", "LUDIARS/Concordia", 3),
		std::string("⚠️ Revisor レビュー失敗: LUDIARS/Concordia#3 は審査を完了できませんでした。"));
	LAPILLI_CHECK_EQ(revisor_terminal_headline("action_required", "o/r", 1), std::string("🔴 Revisor レビュー完了: o/r#1 はマージできません。"));
}

LAPILLI_TEST("notice watcher seeds first and then reports only changes to a terminal state") {
	std::vector<LocalPr> rows;
	const auto pr = [](const std::string& id, const std::string& status, const std::string& check, const std::string& updated) {
		LocalPr p;
		p.id = id;
		p.number = std::stod(id.substr(3));
		p.repository = "LUDIARS/Concordia";
		p.status = status;
		p.check_status = check;
		p.updated_at = updated;
		return p;
	};
	std::int64_t now = 1797217200000;	//2026-12-14T03:00:00Z
	std::vector<std::pair<std::string, std::int64_t>> sent;
	RevisorNoticeWatcher watcher(NoticeWatcherDeps{[&] { return rows; }, [&](const std::string& text, std::int64_t ts) { sent.emplace_back(text, ts); },
		[&] { return now; }});
	rows = {pr("lp-1", "merged", "passed", "2026-12-14T02:00:00.000Z"), pr("lp-2", "open", "running", "2026-12-14T02:00:00.000Z")};
	LAPILLI_CHECK_EQ(watcher.poll(), std::size_t{0});	//最初は覚えるだけ
	now += 60000;
	rows = {pr("lp-1", "merged", "passed", "2026-12-14T02:00:00.000Z"), pr("lp-2", "open", "failed", "2026-12-14T03:00:30.000Z"),
		pr("lp-3", "merged", "passed", "2026-12-14T03:00:40.000Z"), pr("lp-4", "open", "action_required", "2026-12-14T01:00:00.000Z")};
	LAPILLI_CHECK_EQ(watcher.poll(), std::size_t{2});
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(sent[0].first, std::string("⚠️ Revisor レビュー失敗: LUDIARS/Concordia#2 は審査を完了できませんでした。"));
	LAPILLI_CHECK_EQ(sent[0].second, std::int64_t{1797217230000});
	LAPILLI_CHECK_EQ(sent[1].first, std::string("✅ Revisor レビュー完了: LUDIARS/Concordia#3 は Test OK で自動マージされました。"));
	now += 60000;
	rows.clear();	//読めなかった回は前の値を残す
	LAPILLI_CHECK_EQ(watcher.poll(), std::size_t{0});
	now += 60000;
	rows = {pr("lp-2", "open", "failed", "2026-12-14T03:00:30.000Z"), pr("lp-3", "merged", "passed", "2026-12-14T03:00:40.000Z")};
	LAPILLI_CHECK_EQ(watcher.poll(), std::size_t{0});
	LAPILLI_CHECK_EQ(terminal_kind_of(pr("lp-9", "closed", "failed", "")).has_value(), false);
}

// ---- workspace roots と直指定の提出 ----

LAPILLI_TEST("workspace roots come from schema_meta before the environment") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	const auto env = [](const char* key) -> std::optional<std::string> {
		if (std::string(key) == "CONCORDIA_WORKSPACE_ROOTS") return std::string("/a; /b ;/a");
		if (std::string(key) == "LUDIARS_ROOT") return std::string("/c");
		return std::nullopt;
	};
	LAPILLI_CHECK(resolve_workspace_roots(&db, env) == (std::vector<std::string>{"/a", "/b", "/c"}));
	LAPILLI_CHECK(resolve_workspace_roots(nullptr, env) == (std::vector<std::string>{"/a", "/b", "/c"}));
	db.exec("CREATE TABLE schema_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
	db.exec("INSERT INTO schema_meta (key, value) VALUES ('admin.workspace_root', '/single')");
	LAPILLI_CHECK(resolve_workspace_roots(&db, env) == (std::vector<std::string>{"/single"}));
	db.exec("INSERT INTO schema_meta (key, value) VALUES ('admin.workspace_roots', '[\" /x \",\"/y\",\"/x\",\"\"]')");
	LAPILLI_CHECK(resolve_workspace_roots(&db, env) == (std::vector<std::string>{"/x", "/y"}));
}

LAPILLI_TEST("direct submission checks the workspace, the branch and code acceptance before submitting") {
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / ("concordia-p7e-direct-" + std::to_string(::getpid()));
	fs::remove_all(root);
	const auto repo = root / "Concordia";
	fs::create_directories(repo);
	const auto run = [&](const std::vector<std::string>& args) {
		lapilli::process::Spec spec;
		spec.argv = {"git", "-C", repo.string()};
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.timeout = std::chrono::milliseconds(10000);
		const auto result = lapilli::process::run(spec);
		if (result.exit_code != 0) throw std::runtime_error("git failed");
	};
	run({"init", "-q", "-b", "main"});
	run({"-c", "user.name=t", "-c", "user.email=t@example.com", "commit", "-q", "--allow-empty", "-m", "init"});
	run({"checkout", "-q", "-b", "feat/direct"});
	run({"-c", "user.name=t", "-c", "user.email=t@example.com", "commit", "-q", "--allow-empty", "-m", "直接の変更"});
	run({"remote", "add", "origin", "https://github.com/LUDIARS/Concordia.git"});

	std::vector<std::string> submitted_titles;
	DirectLocalPrDeps deps;
	deps.workspace_roots = [&] { return std::vector<std::string>{root.string()}; };
	deps.git = git_cli_runner();
	deps.submission.revisor.list_repositories = [&] {
		return std::vector<RepositoryRegistration>{registration("LUDIARS/Concordia", repo.string(), "main")};
	};
	deps.submission.revisor.list_local_pull_requests = [](const std::optional<std::string>&) { return std::vector<LocalPrSummary>{}; };
	deps.submission.revisor.submit = [&](const SubmitLocalPrInput& input) {
		submitted_titles.push_back(input.title);
		LocalPrSummary pr;
		pr.id = "lp-direct";
		pr.number = 7;
		pr.repository = input.repository;
		pr.head_ref = input.head_ref;
		pr.status = "open";
		pr.check_status = "queued";
		return pr;
	};
	deps.submission.list_branch_commits = [&](const std::string& path, const std::string& base, const std::string& branch) {
		return list_branch_commits(deps.git, path, base, branch);
	};
	deps.submission.log.info = [](const std::string&, const Json&) {};
	deps.submission.log.warn = [](const std::string&, const Json&) {};
	const auto direct = [&](const std::string& path, std::optional<std::string> branch) {
		DirectLocalPrRequest request;
		request.repo_path = path;
		request.branch = std::move(branch);
		return local_pr_submission_json(submit_direct_local_pr(deps, request));
	};
	LAPILLI_CHECK(same(direct("relative/path", std::nullopt), Json{{"submitted", false}, {"reason", "error"}, {"detail", "repo_path must be an absolute path"}}));
	LAPILLI_CHECK(same(direct("/", std::nullopt),
		Json{{"submitted", false}, {"reason", "error"}, {"detail", "repo_path is outside the configured workspace roots"}}));
	LAPILLI_CHECK(same(direct(repo.string(), std::string("bad:ref")),
		Json{{"submitted", false}, {"reason", "error"}, {"detail", "branch contains unsafe characters"}}));
	LAPILLI_CHECK(same(direct(repo.string(), std::string("nope")),
		Json{{"submitted", false}, {"reason", "error"}, {"detail", "branch 'nope' does not exist in " + fs::canonical(repo).string()}}));
	//受け入れの証拠を求めるプロジェクトは止める
	deps.acceptance_gap = [](const std::string&, const std::optional<std::string>&) {
		return std::optional<std::string>("Changed files or acceptance evidence unavailable");
	};
	LAPILLI_CHECK(same(direct(repo.string(), std::nullopt),
		Json{{"submitted", false}, {"reason", "error"}, {"detail", "code_acceptance_incomplete: Changed files or acceptance evidence unavailable"}}));
	deps.acceptance_gap = nullptr;
	const auto ok = direct(repo.string(), std::nullopt);
	LAPILLI_CHECK(ok.value("submitted", false));
	LAPILLI_CHECK(submitted_titles == (std::vector<std::string>{"直接の変更"}));
	LAPILLI_CHECK(!is_safe_git_ref("-x"));
	LAPILLI_CHECK(is_safe_git_ref("feat/x_1.2"));
	fs::remove_all(root);
}
