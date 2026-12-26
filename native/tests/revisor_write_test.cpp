// Domain: revisor-local-pr
// P7e: Revisor の書く側 (マージ・取り下げ・提出・直指定の提出)・Revisor の知らせ (checkout の公開と終局の見出し・巡回の代わり)。
// 期待値は TS 版 (src/pr/revisor-merge-outcome.ts・project-merge-authorization.ts・api/prs.ts の POST /local/:id/merge・/close・
// local-pr-submission.ts・submission-reconcile.ts・deploy/notice.ts) を native/parity/tools/revisor_write.mjs で動かして書き出したもの
// (native/parity/fixtures/revisor_write.json)。同じ入力で C++ 版の答えが同じかを見る (口の本文は一字一句)。
// 巡回の代わり・workspace roots・直指定の提出 (/tmp の使い捨ての git リポジトリ)・口の要求者と知らせの鍵は C++ 版だけのテスト
#include "http/revisor_write_routes.hpp"
#include "web_sso/policy.hpp"
#include "pr/merge.hpp"
#include "pr/notices.hpp"
#include "pr/revisor_work.hpp"
#include "pr/revisor_write.hpp"
#include "pr/submission.hpp"
#include "shared/number_text.hpp"
#include "support/test_paths.hpp"

#include <lapilli/json.hpp>
#include <lapilli/process.hpp>
#include <lapilli/test/check.hpp>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <unistd.h>
#endif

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

LAPILLI_TEST("the code of Revisor's answer decides, whatever the text says") {
	const auto classify = [](int status, const char* code, const char* text) {
		const RevisorMergeError error("m", status, std::string(text), false, code ? std::optional<std::string>(code) : std::nullopt);
		return classify_merge_failure(&error);
	};
	const std::vector<std::pair<const char*, MergeFailureReason>> known = {
		{"REVISOR_PR_ALREADY_MERGED", MergeFailureReason::already_merged}, {"REVISOR_PR_NOT_OPEN", MergeFailureReason::not_open},
		{"REVISOR_MERGE_CONFLICT", MergeFailureReason::conflict}, {"REVISOR_GATE_NOT_PASSED", MergeFailureReason::gate_not_passed},
		{"REVISOR_FORBIDDEN", MergeFailureReason::unauthorized}, {"REVISOR_LOCAL_PR_NOT_FOUND", MergeFailureReason::not_found},
		{"REVISOR_REPOSITORY_NOT_FOUND", MergeFailureReason::not_found}, {"REVISOR_STALE_REVIEW", MergeFailureReason::review_outdated},
		{"REVISOR_REVIEW_IN_PROGRESS", MergeFailureReason::in_progress}, {"REVISOR_MERGE_IN_PROGRESS", MergeFailureReason::in_progress},
		{"REVISOR_SECURITY_BLOCKED", MergeFailureReason::security_blocked}, {"REVISOR_SCAN_FAILED", MergeFailureReason::security_blocked},
	};
	for (const auto& [code, reason] : known) {
		//文は別の理由に読める物にしておく
		const auto failure = classify(400, code, "please rebase: already merged");
		LAPILLI_CHECK(failure.reason == reason);
		LAPILLI_CHECK(failure.refused);
		LAPILLI_CHECK(!failure.detail.empty());
	}
	//push の失敗は、届いた後で答えだけを失ったこともある
	for (const char* code : {"REVISOR_BASE_MOVED", "REVISOR_PUSH_REJECTED"}) {
		LAPILLI_CHECK(classify(400, code, "x").reason == MergeFailureReason::publish_failed);
		LAPILLI_CHECK(!classify(400, code, "x").refused);
	}
	//知らない code と、code の無い答えは今の文で読む。5xx の code は信用しない
	LAPILLI_CHECK(classify(409, "REVISOR_SOMETHING_NEW", "merge conflict").reason == MergeFailureReason::conflict);
	LAPILLI_CHECK(classify(409, nullptr, "merge conflict").refused);
	LAPILLI_CHECK(classify(400, nullptr, "merge conflict").reason == MergeFailureReason::unknown);
	LAPILLI_CHECK(!classify(400, nullptr, "merge conflict").refused);
	LAPILLI_CHECK(classify(502, "REVISOR_PR_ALREADY_MERGED", "x").reason == MergeFailureReason::unknown);
}

LAPILLI_TEST("the writer reads the code from the answer, and a close failure names it") {
	RevisorWriterOptions options;
	options.token = [] { return std::string("made-up-token"); };
	options.resolve_port = [] { return 1; };
	std::string answer = R"({"error":"文面は何でもよい","code":"REVISOR_REVIEW_IN_PROGRESS"})";
	options.fetch = [&answer](const lapilli::http::ClientRequest&) {
		lapilli::http::ClientResponse response;
		response.status = 400;
		response.body = answer;
		return response;
	};
	const RevisorWriter writer(options);
	LocalPrActionDeps deps;
	deps.close = [&writer](const std::string& id, const std::optional<std::string>& reason) { writer.close_local_pr(id, reason); };
	const auto named = run_local_pr_close(deps, "lp-2", LocalPrRequester{"admin-token"}, std::nullopt, std::string("不要"));
	LAPILLI_CHECK_EQ(named.status, 502);
	LAPILLI_CHECK(same(named.body, Json{{"error", "local_pr_close_failed"}, {"detail", "Revisor local PR close failed"}, {"reason", "in_progress"}}));
	answer = R"({"error":"文面は何でもよい","code":7})";
	const auto unnamed = run_local_pr_close(deps, "lp-2", LocalPrRequester{"admin-token"}, std::nullopt, std::string("不要"));
	LAPILLI_CHECK(same(unnamed.body, Json{{"error", "local_pr_close_failed"}, {"detail", "Revisor local PR close failed"}}));
}

// ---- サービス間の通信で頼むとき (C++ 版だけ) ----

LAPILLI_TEST("with a work port, the merge names the head that was read, and nothing is posted over HTTP") {
	struct FakeWork final : RevisorWork {
		std::vector<std::string> asked;
		bool continues = false;
		void merge(const std::string& id, const std::string& head_sha) override {
			asked.push_back("merge " + id + " " + head_sha);
			if (continues) throw RevisorWorkContinues("続いています");
		}
		LocalPrSummary submit(const SubmitLocalPrInput& input) override {
			asked.push_back("submit " + input.head_ref);
			LocalPrSummary out;
			out.id = "lp-9";
			return out;
		}
		void review(const std::string& id, const std::optional<std::string>& session_id) override { asked.push_back("review " + id + " " + session_id.value_or("-")); }
	} work;
	RevisorWriterOptions options;
	options.now = [] { return std::int64_t{0}; };
	options.resolve_port = [] { return 1; };
	options.work = &work;
	std::vector<std::string> methods;
	bool down = false;
	options.fetch = [&](const lapilli::http::ClientRequest& request) {
		methods.push_back(request.method);
		lapilli::http::ClientResponse response;
		response.status = down ? 500 : request.url.ends_with("/lp-none") ? 404 : 200;
		response.body = R"({"pullRequest":{"id":"lp-1","number":3,"repository":"LUDIARS/Concordia","status":"open","headSha":"abc123","headRef":"feat/x"}})";
		return response;
	};
	const RevisorWriter writer(options);
	writer.merge_local_pr("lp-1");
	LAPILLI_CHECK_EQ(writer.submit_local_pull_request({.repository = "r", .title = "t", .body = "b", .author = "a", .session_id = {}, .head_ref = "feat/x", .base_ref = {}}).id,
		std::string("lp-9"));
	LAPILLI_CHECK_EQ(writer.retry_local_pull_request("lp-1", std::string("s-1")).number, 3.0);
	LAPILLI_CHECK(work.asked == std::vector<std::string>({"merge lp-1 abc123", "submit feat/x", "review lp-1 s-1"}));
	LAPILLI_CHECK(std::ranges::all_of(methods, [](const std::string& method) { return method == "GET"; }));

	const auto reason_of = [&writer](const std::string& id) {
		try {
			writer.merge_local_pr(id);
		} catch (const RevisorMergeError& error) {
			const auto failure = classify_merge_failure(&error);
			return std::string(merge_failure_reason_name(failure.reason)) + (failure.refused ? " refused" : "");
		}
		return std::string("merged");
	};
	LAPILLI_CHECK_EQ(reason_of("lp-none"), std::string("not_found refused"));
	down = true;	//読めなければ、マージは頼まない
	LAPILLI_CHECK_EQ(reason_of("lp-1"), std::string("unreachable refused"));
	LAPILLI_CHECK_EQ(work.asked.size(), std::size_t{3});

	//続いているマージは 202
	down = false;
	work.continues = true;
	LocalPrActionDeps deps;
	deps.get_local_pr = [](const std::string& id) { return LocalPrTarget{id, "LUDIARS/Concordia", "open"}; };
	deps.merge = [&writer](const std::string& id) { writer.merge_local_pr(id); };
	deps.is_registered_project = [](const std::string&) { return true; };
	const auto result = run_local_pr_merge(deps, "lp-1", LocalPrRequester{"admin-token"}, std::nullopt);
	LAPILLI_CHECK_EQ(result.status, 202);
	LAPILLI_CHECK(same(result.body, Json{{"merged", false}, {"pending", true}, {"local_pr_id", "lp-1"}, {"detail", "続いています"}}, "pending"));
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
		//C++ 版だけの違い: 理由の無い取り下げは、Revisor へ送らずに断る
		if (!reason) {
			LAPILLI_CHECK_EQ(result.status, 400);
			LAPILLI_CHECK_EQ(result.body.at("error").get<std::string>(), std::string("close_reason_required"));
			LAPILLI_CHECK(!received.has_value());
			continue;
		}
		const auto& want = scenario.at("response");
		LAPILLI_CHECK_EQ(result.status, want.at("status").get<int>());
		LAPILLI_CHECK(same(result.body, want.at("body"), scenario.at("name").get<std::string>()));
		LAPILLI_CHECK(received.has_value());
		if (!received) continue;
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
		p.number = shared::require_integer<int>(id.substr(3));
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

LAPILLI_TEST("workspace roots from the environment are joined and deduplicated") {
	const auto env = [](const char* key) -> std::optional<std::string> {
		if (std::string(key) == "CONCORDIA_WORKSPACE_ROOTS") return std::string("/a; /b ;/a");
		if (std::string(key) == "LUDIARS_ROOT") return std::string("/c");
		return std::nullopt;
	};
	LAPILLI_CHECK(configured_workspace_roots(env) == (std::vector<std::string>{"/a", "/b", "/c"}));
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
	LAPILLI_CHECK(same(direct(root.root_path().string(), std::nullopt),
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
	//受け入れの証拠: 文書だけなら通し、ソースが変わっていれば止める (テストの対応表は読まない)
	LAPILLI_CHECK(!code_acceptance_gap(deps.git, repo.string(), std::string("feat/direct")).has_value());
	{
		std::ofstream(repo / "README.md") << "doc\n";
	}
	LAPILLI_CHECK(!code_acceptance_gap(deps.git, repo.string(), std::nullopt).has_value());
	fs::create_directories(repo / "src");
	{
		std::ofstream(repo / "src" / "a.test.ts") << "test\n";
	}
	LAPILLI_CHECK(!code_acceptance_gap(deps.git, repo.string(), std::nullopt).has_value());
	{
		std::ofstream(repo / "src" / "a.ts") << "code\n";
	}
	LAPILLI_CHECK(code_acceptance_gap(deps.git, repo.string(), std::nullopt) == std::optional<std::string>("Changed files or acceptance evidence unavailable"));
	LAPILLI_CHECK(code_acceptance_gap(deps.git, repo.string(), std::string("other")).has_value());
	LAPILLI_CHECK(is_acceptance_source("native/src/x.cpp") == false);
	LAPILLI_CHECK(is_acceptance_source("src/X.TSX"));
	LAPILLI_CHECK(!is_acceptance_source("tests/x.ts"));
	LAPILLI_CHECK(!is_safe_git_ref("-x"));
	LAPILLI_CHECK(is_safe_git_ref("feat/x_1.2"));
	fs::remove_all(root);
}

// ---- 口 (http/revisor_write_routes) ----

namespace {

lapilli::http::ServerRequest post(const std::string& path, const std::string& body) {
	lapilli::http::ServerRequest request;
	request.method = "POST";
	request.path = path;
	request.target = path;
	request.body = body;
	request.remote_address = "127.0.0.1";
	return request;
}

Json body_of(const lapilli::http::ServerResponse& response) { return lapilli::json::parse(response.body); }

} // namespace

LAPILLI_TEST("merge and close need the admin token or the owner's SSO, never bare loopback") {
	std::vector<std::string> merged;
	std::vector<std::string> closed;
	http::RevisorWriteRouteDeps deps;
	deps.mode.mode = config::Mode::solo;
	deps.mode.owner_cernere_user_id = "owner-1";
	LocalPrActionDeps actions;
	actions.get_local_pr = [](const std::string& id) { return std::optional<LocalPrTarget>(LocalPrTarget{id, "LUDIARS/Concordia", "open"}); };
	actions.merge = [&](const std::string& id) { merged.push_back(id); };
	actions.close = [&](const std::string& id, const std::optional<std::string>&) { closed.push_back(id); };
	actions.is_registered_project = [](const std::string& origin) { return origin == "LUDIARS/Concordia"; };
	actions.is_team_repo = [](const std::string&) { return false; };
	actions.log = [](const std::string&, const std::string&, const Json&) {};

	//Revisor の口が無い構成は 503
	auto unavailable = http::handle_revisor_write(deps, post("/v1/prs/local/lp-1/merge", "{}"), http::RequestContext{});
	LAPILLI_CHECK_EQ(unavailable->status, 503);
	LAPILLI_CHECK(same(body_of(*unavailable), Json{{"error", "local_pr_merge_unavailable"}}));
	deps.actions = actions;

	const auto loopback = http::handle_revisor_write(deps, post("/v1/prs/local/lp-1/merge", R"({"session_id":"s-1"})"), http::RequestContext{});
	LAPILLI_CHECK_EQ(loopback->status, 403);
	LAPILLI_CHECK(same(body_of(*loopback), Json{{"error", "merge_authorizer_unknown"}}));
	const auto close_loopback = http::handle_revisor_write(deps, post("/v1/prs/local/lp-1/close", "{}"), http::RequestContext{});
	LAPILLI_CHECK(same(body_of(*close_loopback), Json{{"error", "close_authorizer_unknown"}}));

	http::RequestContext admin;
	admin.admin_actor = web_sso::AdminActor::Allowed;
	const auto ok = http::handle_revisor_write(deps, post("/v1/prs/local/lp-1/merge", "not json"), admin);
	LAPILLI_CHECK_EQ(ok->status, 200);
	LAPILLI_CHECK(same(body_of(*ok), Json{{"merged", true}, {"local_pr_id", "lp-1"}}));
	const auto blank = http::handle_revisor_write(deps, post("/v1/prs/local/%20/merge", "{}"), admin);
	LAPILLI_CHECK(same(body_of(*blank), Json{{"error", "local_pr_id required"}}));

	//持ち主の SSO は同じオリジンの画面からだけ
	http::RequestContext owner;
	owner.web_identity = web_sso::EnterpriseSession{"owner-1", "concordia", "org-1", "member", 0};
	auto request = post("/v1/prs/local/lp-2/close", R"({"reason":"  不要  "})");
	const auto cross = http::handle_revisor_write(deps, request, owner);
	LAPILLI_CHECK_EQ(cross->status, 403);
	LAPILLI_CHECK_EQ(body_of(*cross).at("error").get<std::string>(), std::string("close_not_authorized"));
	lapilli::http::set_header(request.headers, "host", "cc.example.com");
	lapilli::http::set_header(request.headers, "origin", "https://cc.example.com");
	lapilli::http::set_header(request.headers, "sec-fetch-site", "same-origin");
	const auto same_origin = http::handle_revisor_write(deps, request, owner);
	LAPILLI_CHECK_EQ(same_origin->status, 200);
	LAPILLI_CHECK(same(body_of(*same_origin), Json{{"closed", true}, {"local_pr_id", "lp-2"}}));
	//持ち主でない SSO の人
	http::RequestContext stranger;
	stranger.web_identity = web_sso::EnterpriseSession{"someone", "concordia", "org-1", "admin", 0};
	const auto denied = http::handle_revisor_write(deps, request, stranger);
	LAPILLI_CHECK_EQ(denied->status, 403);
	LAPILLI_CHECK_EQ(body_of(*denied).at("error").get<std::string>(), std::string("close_not_authorized"));
	LAPILLI_CHECK(merged == (std::vector<std::string>{"lp-1"}));
	LAPILLI_CHECK(closed == (std::vector<std::string>{"lp-2"}));

	//組織モードは管理の役割の SSO
	deps.mode.mode = config::Mode::org;
	deps.mode.owner_cernere_user_id.reset();
	LAPILLI_CHECK(http::local_pr_requester(deps.mode, stranger).has_value() == web_sso::role_allowed("admin"));
	//GET は読み口へ回す。セッションの提出と fast lane は C++ 版に無い
	auto get = post("/v1/prs/local/lp-1/merge", "");
	get.method = "GET";
	LAPILLI_CHECK(!http::handle_revisor_write(deps, get, admin).has_value());
	LAPILLI_CHECK(same(body_of(*http::handle_revisor_write(deps, post("/v1/prs/local", "{}"), admin)), Json{{"error", "local_pr_submission_unavailable"}}));
	LAPILLI_CHECK(same(body_of(*http::handle_revisor_write(deps, post("/v1/prs/local/lp-1/fast-lane", "{}"), admin)),
		Json{{"error", "local_pr_fast_lane_unavailable"}}));
}

LAPILLI_TEST("direct submission route validates the body like api/prs.ts") {
	http::RevisorWriteRouteDeps deps;
	const auto call = [&](const std::string& body) { return http::handle_revisor_write(deps, post("/v1/prs/local/direct", body), http::RequestContext{}); };
	LAPILLI_CHECK(same(body_of(*call("{}")), Json{{"error", "local_pr_submission_unavailable"}}));
	std::vector<DirectLocalPrRequest> seen;
	deps.submit_direct = [&](const DirectLocalPrRequest& request) {
		seen.push_back(request);
		LocalPrSubmissionResult result;
		result.reason = "no_commits";
		return result;
	};
	LAPILLI_CHECK(same(body_of(*call(R"({"repo_path":"  "})")), Json{{"error", "repo_path (string) required"}}));
	LAPILLI_CHECK(same(body_of(*call(R"({"repo_path":"/w/x","pr_content":1})")), Json{{"error", "pr_content (string) required when provided"}}));
	LAPILLI_CHECK(same(body_of(*call(R"({"repo_path":"/w/x","fast_lane":"yes"})")), Json{{"error", "fast_lane (boolean) required when provided"}}));
	LAPILLI_CHECK(same(body_of(*call(R"({"repo_path":"/w/x","fast_lane":true})")), Json{{"error", "session_id required for fast_lane"}}));
	LAPILLI_CHECK(same(body_of(*call(R"({"repo_path":"/w/x","fast_lane":true,"session_id":"s"})")), Json{{"error", "local_pr_fast_lane_unavailable"}}));
	const auto ok = call(R"({"repo_path":" /w/x ","branch":" feat/a ","pr_content":"  ","session_id":" s-1 ","fast_lane":false})");
	LAPILLI_CHECK_EQ(ok->status, 200);
	LAPILLI_CHECK(same(body_of(*ok), Json{{"submitted", false}, {"reason", "no_commits"}}));
	LAPILLI_CHECK_EQ(seen.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(seen[0].repo_path, std::string("/w/x"));
	LAPILLI_CHECK(seen[0].branch == std::optional<std::string>("feat/a"));
	LAPILLI_CHECK(seen[0].session_id == std::optional<std::string>("s-1"));
	LAPILLI_CHECK(!seen[0].pr_content.has_value());
}

LAPILLI_TEST("revisor notices need the hub token and reach the gen5 driver") {
	std::vector<std::pair<std::string, std::int64_t>> notices;
	int merged = 0;
	http::RevisorWriteRouteDeps deps;
	deps.now_ms = [] { return std::int64_t{1797217200000}; };
	deps.on_notice = [&](const std::string& text, std::int64_t ts) { notices.emplace_back(text, ts); };
	deps.on_merged_notice = [&] { ++merged; };
	const std::string text = revisor_terminal_headline("merged", "LUDIARS/Concordia", 12) + "\n詳細";
	auto request = post("/v1/revisor/notices", Json{{"text", text}, {"ts", 1797217100000}}.dump());
	LAPILLI_CHECK_EQ(http::handle_revisor_write(deps, request, http::RequestContext{})->status, 401);	//鍵の設定が無い
	deps.notice_token = "hub-secret";
	LAPILLI_CHECK_EQ(http::handle_revisor_write(deps, request, http::RequestContext{})->status, 401);	//鍵が無い
	lapilli::http::set_header(request.headers, "x-hub-token", "wrong");
	LAPILLI_CHECK_EQ(http::handle_revisor_write(deps, request, http::RequestContext{})->status, 401);
	LAPILLI_CHECK(notices.empty());
	lapilli::http::set_header(request.headers, "x-hub-token", "hub-secret");
	const auto accepted = http::handle_revisor_write(deps, request, http::RequestContext{});
	LAPILLI_CHECK_EQ(accepted->status, 202);
	LAPILLI_CHECK(same(body_of(*accepted), Json{{"accepted", true}, {"checkout_published", nullptr}}));
	LAPILLI_CHECK_EQ(notices.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(notices[0].second, std::int64_t{1797217100000});
	LAPILLI_CHECK_EQ(merged, 1);
	//checkout の公開は読んで返すだけ。ts が無ければ今の時刻
	auto published = post("/v1/revisor/notices", Json{{"text", "checkout_published LUDIARS/Concordia#12 abcdef1"}}.dump());
	lapilli::http::set_header(published.headers, "x-hub-token", "hub-secret");
	const auto read = http::handle_revisor_write(deps, published, http::RequestContext{});
	LAPILLI_CHECK(same(body_of(*read).at("checkout_published"), Json{{"repository", "LUDIARS/Concordia"}, {"sha", "abcdef1"}, {"prNumber", 12}}));
	LAPILLI_CHECK_EQ(notices.back().second, std::int64_t{1797217200000});
	LAPILLI_CHECK_EQ(merged, 1);
	auto bad = post("/v1/revisor/notices", R"({"text":"  "})");
	lapilli::http::set_header(bad.headers, "x-hub-token", "hub-secret");
	LAPILLI_CHECK_EQ(http::handle_revisor_write(deps, bad, http::RequestContext{})->status, 400);
	LAPILLI_CHECK(http::is_merged_notice(text));
	LAPILLI_CHECK(!http::is_merged_notice(revisor_terminal_headline("failed", "o/r", 1)));
}

LAPILLI_TEST("a merge past the review is a merge notice, read from the text or from the event field") {
	std::vector<std::string> notices;
	int merged = 0;
	http::RevisorWriteRouteDeps deps;
	deps.notice_token = "hub-secret";
	deps.on_notice = [&](const std::string& text, std::int64_t) { notices.push_back(text); };
	deps.on_merged_notice = [&] { ++merged; };
	const auto send = [&](const Json& body) {
		auto request = post("/v1/revisor/notices", body.dump());
		lapilli::http::set_header(request.headers, "x-hub-token", "hub-secret");
		return http::handle_revisor_write(deps, request, http::RequestContext{})->status;
	};
	//今の Revisor の文 (題と理由が続く)
	const std::string text = "⚠️ Revisor バイパスマージ: LUDIARS/Concordia#12\n題\n理由: 復旧\n審査を通していません。";
	LAPILLI_CHECK_EQ(send(Json{{"text", text}}), 202);
	LAPILLI_CHECK_EQ(notices.back(), text);
	LAPILLI_CHECK_EQ(merged, 1);
	//項目で来れば、文は見ない
	const auto event = [](const char* name) {
		return Json{{"text", "文面は何でもよい"}, {"event", name}, {"repository", "LUDIARS/Concordia"}, {"prNumber", 12}};
	};
	LAPILLI_CHECK_EQ(send(event("bypass_merged")), 202);
	LAPILLI_CHECK_EQ(notices.back(), revisor_terminal_headline("bypass_merged", "LUDIARS/Concordia", 12));
	LAPILLI_CHECK_EQ(send(event("merged")), 202);
	LAPILLI_CHECK_EQ(merged, 3);
	LAPILLI_CHECK_EQ(send(event("failed")), 202);
	LAPILLI_CHECK_EQ(notices.back(), revisor_terminal_headline("failed", "LUDIARS/Concordia", 12));
	LAPILLI_CHECK_EQ(merged, 3);
	//知らない種類は文で読む
	auto later = event("something_new");
	later["text"] = text;
	LAPILLI_CHECK_EQ(send(later), 202);
	LAPILLI_CHECK_EQ(notices.back(), text);
	LAPILLI_CHECK_EQ(merged, 4);
	//項目の形が違えば受けない
	const auto count = notices.size();
	for (const auto& [key, value] : std::vector<std::pair<std::string, Json>>{
			 {"event", 1}, {"repository", "a b"}, {"repository", nullptr}, {"prNumber", "12"}, {"prNumber", 0}, {"prNumber", 1.5}}) {
		auto bad = event("merged");
		bad[key] = value;
		LAPILLI_CHECK_EQ(send(bad), 400);
	}
	LAPILLI_CHECK_EQ(notices.size(), count);
}
