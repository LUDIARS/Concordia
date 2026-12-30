// Domain: ana-engine
#include "ana/evidence/completion.hpp"
#include "ana/evidence/revisor_provider.hpp"

#include <lapilli/process.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <chrono>
#include <map>

using namespace concordia::ana;
namespace fs = std::filesystem;

namespace {

const std::string kHead(40, 'a');
const std::string kBase(40, 'b');
const std::string kSquash(40, 'c');

//Revisor の GET /v1/local-prs/:id の pullRequest (5def65e3 の state-store.mjs と local-reporter.mjs が書く項目のうち、読む所)
Json merged_pr() {
	return Json{{"id", "pr-1"}, {"number", 7}, {"repository", "ludiars/Concordia"}, {"headRef", "feat/x"}, {"baseRef", "main"}, {"headSha", kHead}, {"baseSha", kBase},
		{"status", "merged"}, {"checkStatus", "test_ok"}, {"reviewedHeadSha", kHead}, {"mergeCommitSha", kSquash}, {"mergeError", nullptr},
		{"mergedAt", "2026-12-23T10:00:00.000Z"}, {"publication", "published"}, {"publishedAt", "2026-12-23T10:00:01.000Z"},
		{"reviewPlan", {{"stages", Json::array({{{"id", "security_review"}, {"run", true}, {"reason", "x"}}, {{"id", "anatomia_code_analysis"}, {"run", false}, {"reason", "x"}}})}}},
		{"ci", Json::array({{{"name", "npm test"}, {"status", "passed"}, {"exitCode", 0}}, {{"name", "体験ブロック"}, {"status", "skipped"}}})},
		{"security", {{"status", "passed"}}}, {"anatomiaGate", nullptr}, {"leakage", {{"findings", Json::array()}, {"totalFindings", 0}}}, {"reasons", Json::array()},
		{"reviewReport", {{"version", 1}, {"attemptId", "review-2"}, {"headSha", kHead}, {"entries", Json::array({{{"id", "final"}, {"status", "passed"}}})}}},
		{"autoMerge", {{"attempted", true}, {"merged", true}}}, {"decision", {{"state", "merged"}, {"blockers", Json::array()}}}};
}

PublicationTarget target() { return {"target-1", "repo-1", "LUDIARS/Concordia", "remote-1", "refs/heads/main"}; }

Verdict verdict_of(const ReviewReading& reading, const std::string& label) {
	for (const auto& [id, known] : reading.record["labels"].items()) {
		if (known != label) continue;
		return std::ranges::find(reading.evidence->items, id, &ReviewItem::name)->verdict;
	}
	throw lapilli::test::Failure("no item: " + label);
}

//偽の Revisor と、記録用の callback を付けた提供者
struct Bench {
	Bench() { provider.emplace(options()); }

	RevisorProviderOptions options() {
		return {.target_of = [this](const std::string& work) -> std::optional<RegisteredRemote> {
					if (work != "work-1") return std::nullopt;
					return remote;
				},
			.source = {.base_url = [] { return std::string("http://127.0.0.1:1"); },
				.fetch = [this](const lapilli::http::ClientRequest& request) {
					LAPILLI_CHECK_EQ(request.method, std::string("GET"));
					LAPILLI_CHECK_EQ(request.url, std::string("http://127.0.0.1:1/v1/local-prs/pr-1"));
					++fetches;
					if (status == 0) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "refused");
					lapilli::http::ClientResponse response;
					response.status = status;
					response.body = Json{{"pullRequest", pr}}.dump();
					return response;
				}},
			.git = {.store_dir = store, .allowed_protocols = "file", .git = "git", .now = [this] { return now; }},
			.on_evidence = [this](const std::string& work, const Json& part) {
				LAPILLI_CHECK_EQ(work, std::string("work-1"));
				if (fail_evidence) throw std::runtime_error("ledger is down");
				evidence.push_back(part);
			},
			.on_record = [this](const std::string& id, const Json& value) { records[id] = value; },
			.now = [this] { return now; }};
	}

	ExecuteRequest request(const std::string& subject, const std::string& kick, Json args = Json{{"work", "work-1"}, {"pr", "pr-1"}, {"review", "review-2"}}) const {
		const auto catalog = parse_catalog(revisor_catalog_json());
		ExecuteRequest out;
		out.ctx = {"tenant-1", "project-1", "chain-1", "call-1", std::nullopt};
		out.target = {{"revisor", subject, {1, 0, 0}, 1, catalog->decl_rev, 1}, kick, 1};
		out.origin.root = "root-1";
		out.origin.run = "run-1";
		out.origin.step = "step-1";
		out.origin.flow = "ship";
		out.idem = "idem-" + kick;
		out.input_hash = std::string(64, '1');
		out.args = std::move(args);
		out.accept_by = now + 60000;
		out.deadline = now + 120000;
		out.wait_ms = 15000;
		return out;
	}
	//実行し、契約どおりの応答かも確かめる
	Result run(const ExecuteRequest& r) {
		const auto reply = provider->execute(r, {});
		if (!reply) throw lapilli::test::Failure("refused: " + reply.error().message);
		const auto catalog = parse_catalog(revisor_catalog_json());
		const auto parsed = parse_execute_reply(to_json(reply->data));
		if (!parsed) throw lapilli::test::Failure(parsed.error().text());
		const auto error = check_result(*reply->data.result, reply->data.snapshot, r.target, *catalog->action(r.target.pin.subject));
		if (error) throw lapilli::test::Failure(error->text());
		LAPILLI_CHECK(reply->trace.size() == 1 && reply->trace[0].observed && reply->trace[0].call == "call-1");
		return *reply->data.result;
	}
	ErrorCode refusal(const ExecuteRequest& r) {
		const auto reply = provider->execute(r, {});
		if (reply || reply.error().kind != CallFailure::Kind::refused) throw lapilli::test::Failure("expected a refusal");
		return reply.error().code;
	}

	Json pr = merged_pr();
	int status = 200;
	int fetches = 0;
	bool fail_evidence = false;
	std::int64_t now = 1766484060000;
	RegisteredRemote remote{target(), "file:///nowhere/LUDIARS/Concordia"};
	fs::path store = fs::temp_directory_path() / "ana-evidence-revisor-unused";
	std::vector<Json> evidence;
	std::map<std::string, Json> records;
	std::optional<RevisorProvider> provider;
};

}

LAPILLI_TEST("review evidence keeps what Revisor returned and names what it did not") {
	const auto reading = read_review(merged_pr(), target(), "review-2");
	LAPILLI_CHECK(reading && reading->evidence && reading->state == ReviewState::eligible);
	const auto& e = *reading->evidence;
	LAPILLI_CHECK(e.pr_id == "pr-1" && e.review_revision == "review-2" && e.submitted_head_sha == kHead && e.reviewed_head_sha == kHead && is_id(e.plan_ref));
	LAPILLI_CHECK(verdict_of(*reading, "npm test") == Verdict::passed && verdict_of(*reading, "体験ブロック") == Verdict::not_applicable);
	LAPILLI_CHECK(verdict_of(*reading, "Anatomia のゲート") == Verdict::not_applicable);	//計画が走らせないと決めている
	LAPILLI_CHECK(verdict_of(*reading, "審査の結論") == Verdict::passed);
	//取り込み直前の最終検査の結果は返ってこない
	LAPILLI_CHECK(!e.items_complete && reading->missing == std::vector<std::string>{"final-scan"});
}

LAPILLI_TEST("test_ok on a merged PR does not hide a bypass, a manual merge or missing checks") {
	auto bypassed = merged_pr();
	bypassed["bypassMerge"] = Json{{"reason", "down"}, {"actor", "cli"}};
	bypassed["reviewReport"]["entries"] = Json::array();
	const auto reading = read_review(bypassed, target(), "review-2");
	LAPILLI_CHECK(reading->state == ReviewState::blocked);
	LAPILLI_CHECK(verdict_of(*reading, "審査を迂回したマージ") == Verdict::open && verdict_of(*reading, "審査の結論") == Verdict::pending);
	PublicationBundle bundle{.work_id = "work-1", .target = target(), .transfer = {}, .review = reading->evidence, .publication = {}, .remote = {}};
	LAPILLI_CHECK(judge_publication(bundle).has("review-bypassed"));

	auto manual = merged_pr();
	manual["autoMerge"] = nullptr;
	LAPILLI_CHECK(verdict_of(*read_review(manual, target(), "review-2"), "人の操作によるマージの許可") == Verdict::pending);

	auto unchecked = merged_pr();
	unchecked["security"] = nullptr;
	unchecked["ci"][0]["status"] = "error";
	unchecked["leakage"]["totalFindings"] = 2;
	const auto weak = read_review(unchecked, target(), "review-2");
	LAPILLI_CHECK(verdict_of(*weak, "脆弱性診断") == Verdict::pending && verdict_of(*weak, "npm test") == Verdict::failed);
	LAPILLI_CHECK(verdict_of(*weak, "情報流出の検査") == Verdict::failed);
}

LAPILLI_TEST("the review state is Revisor's own decision") {
	const auto state = [](const char* decision, const char* check) {
		auto pr = merged_pr();
		pr["status"] = "open";
		pr["checkStatus"] = check;
		pr["decision"] = Json{{"state", decision}, {"blockers", Json::array({"人の確認が要る"})}};
		return read_review(pr, target(), "review-2")->state;
	};
	LAPILLI_CHECK(state("in_review", "running") == ReviewState::checking);
	LAPILLI_CHECK(state("auto_ok", "test_ok") == ReviewState::eligible);
	LAPILLI_CHECK(state("needs_human", "test_ok") == ReviewState::waiting_person);
	LAPILLI_CHECK(state("failed", "action_required") == ReviewState::changes_required);
	LAPILLI_CHECK(state("failed", "failed") == ReviewState::blocked);
	LAPILLI_CHECK(state("closed", "test_ok") == ReviewState::blocked);

	//審査が終わるまで、証跡は作らない
	auto running = merged_pr();
	running["status"] = "open";
	running["reviewedHeadSha"] = nullptr;
	const auto reading = read_review(running, target(), "review-2");
	LAPILLI_CHECK(reading && !reading->evidence && std::ranges::contains(reading->missing, "reviewed-head"));
}

LAPILLI_TEST("only the publication field decides published") {
	const auto read = [](const std::function<void(Json&)>& change) {
		auto pr = merged_pr();
		change(pr);
		return read_publication(pr, target(), "review-2")->evidence;
	};
	const auto published = read([](Json&) {});
	LAPILLI_CHECK(published.push_state == PushState::published && published.merge_commit_sha == kSquash);
	LAPILLI_CHECK(published.pushed_at == parse_time("2026-12-23T10:00:01.000Z"));
	//Revisor が返さない項目は埋めない
	LAPILLI_CHECK(!published.pushed_sha && !published.publication_id && !published.integration_base_sha && !published.merge_parent_sha);

	const auto deferred = read([](Json& pr) { pr["publication"] = "deferred"; pr["publishedAt"] = nullptr; });
	LAPILLI_CHECK(deferred.push_state == PushState::pending && deferred.reason == "publication-deferred" && !deferred.pushed_at);
	LAPILLI_CHECK(read([](Json& pr) { pr["publication"] = nullptr; }).push_state == PushState::unknown);
	LAPILLI_CHECK(read([](Json& pr) { pr["status"] = "open"; pr["publication"] = nullptr; }).reason == "not-merged");
	LAPILLI_CHECK(read([](Json& pr) { pr["status"] = "open"; pr["mergeError"] = "rejected"; }).reason == "merge-error");
	LAPILLI_CHECK(read([](Json& pr) { pr["status"] = "closed"; }).push_state == PushState::failed);
	LAPILLI_CHECK(read([](Json& pr) { pr["mergeCommitSha"] = kBase; }).reason == "empty-merge");
}

LAPILLI_TEST("a record of another repo, base or review revision is refused") {
	const auto refuses = [](const std::function<void(Json&)>& change, RevisorFailure expected) {
		auto pr = merged_pr();
		change(pr);
		const auto a = read_review(pr, target(), "review-2");
		const auto b = read_publication(pr, target(), "review-2");
		return !a && !b && a.error() == expected && b.error() == expected;
	};
	LAPILLI_CHECK(refuses([](Json& pr) { pr["repository"] = "LUDIARS/Other"; }, RevisorFailure::target_mismatch));
	LAPILLI_CHECK(refuses([](Json& pr) { pr["baseRef"] = "develop"; }, RevisorFailure::target_mismatch));
	LAPILLI_CHECK(refuses([](Json& pr) { pr["reviewReport"]["attemptId"] = "review-3"; }, RevisorFailure::review_mismatch));
	LAPILLI_CHECK(refuses([](Json& pr) { pr["headSha"] = kSquash; }, RevisorFailure::review_mismatch));	//審査の後で HEAD が動いた
	LAPILLI_CHECK(refuses([](Json& pr) { pr.erase("decision"); }, RevisorFailure::unavailable));
}

LAPILLI_TEST("the provider declares three reads and keeps evidence out of the refs") {
	Bench bench;
	const auto described = bench.provider->describe({{"tenant-1", "project-1", "chain-1", "call-1", std::nullopt}, "revisor", std::nullopt}, {});
	const auto catalog = parse_catalog(described->data.catalog);
	LAPILLI_CHECK(catalog && catalog->decl_rev == described->data.decl_rev && catalog->answers.size() == 3);
	for (const auto& action : catalog->answers) LAPILLI_CHECK(!action.exec.write && !action.exec.job && !action.auth.human_approval);
	LAPILLI_CHECK(catalog->action("review.change.submit") == nullptr);
	LAPILLI_CHECK(!bench.provider->durable_ledger());

	const auto review = bench.run(bench.request("review.evidence.read", "kick-1"));
	LAPILLI_CHECK_EQ(*review.outcome, std::string("eligible"));
	LAPILLI_CHECK(bench.records.contains(review.refs["evidence"].get<std::string>()));
	//Revisor は published と答えるが、受領証と push した SHA が無い
	const auto state = bench.run(bench.request("publication.state.read", "kick-2"));
	LAPILLI_CHECK(*state.outcome == "unknown" && state.refs["reason"] == "publication-receipt-missing");

	LAPILLI_CHECK_EQ(bench.evidence.size(), std::size_t{2});
	const auto first = parse_publication_bundle(bench.evidence[0]);
	auto second = parse_publication_bundle(bench.evidence[1]);
	LAPILLI_CHECK(first && first->review && !first->publication && second && second->publication && !second->review);
	LAPILLI_CHECK(second->publication->push_state == PushState::published);
	second->review = first->review;
	const auto judged = judge_publication(*second);
	LAPILLI_CHECK(!judged.complete && judged.has("publication-receipt-missing") && judged.has("review-items-incomplete"));
}

LAPILLI_TEST("deferred turns into published on a new read without any cached copy") {
	Bench bench;
	bench.pr["publication"] = "deferred";
	LAPILLI_CHECK_EQ(*bench.run(bench.request("publication.state.read", "kick-1")).outcome, std::string("pending"));
	bench.pr["publication"] = "published";
	LAPILLI_CHECK(*bench.run(bench.request("publication.state.read", "kick-2")).outcome != "pending");
	LAPILLI_CHECK(parse_publication_bundle(bench.evidence.back())->publication->push_state == PushState::published);
	LAPILLI_CHECK_EQ(bench.fetches, 2);
	bench.pr["status"] = "closed";
	const auto closed = bench.run(bench.request("publication.state.read", "kick-3"));
	LAPILLI_CHECK(*closed.outcome == "push-failed" && closed.refs["reason"] == "pr-closed");
}

LAPILLI_TEST("failures are declared ones, and evidence that cannot be stored is not a success") {
	Bench bench;
	const auto kind = [&bench](const std::string& kick) { return bench.run(bench.request("publication.state.read", kick)).error->kind; };
	bench.status = 0;
	const auto down = bench.run(bench.request("publication.state.read", "kick-1"));
	LAPILLI_CHECK(down.error->kind == "revisor-unavailable" && down.error->retryable && down.effect == Effect::none);
	bench.status = 500;
	LAPILLI_CHECK_EQ(kind("kick-2"), std::string("revisor-unavailable"));
	bench.status = 404;
	LAPILLI_CHECK_EQ(kind("kick-3"), std::string("pr-not-found"));
	bench.status = 200;
	bench.pr["id"] = "pr-2";
	LAPILLI_CHECK_EQ(kind("kick-4"), std::string("revisor-unavailable"));
	bench.pr = merged_pr();
	const auto stranger = bench.run(bench.request("publication.state.read", "kick-5", Json{{"work", "work-9"}, {"pr", "pr-1"}, {"review", "review-2"}}));
	LAPILLI_CHECK_EQ(stranger.error->kind, std::string("target-mismatch"));
	LAPILLI_CHECK(bench.evidence.empty());
	bench.fail_evidence = true;
	LAPILLI_CHECK_EQ(kind("kick-6"), std::string("interrupted"));
}

LAPILLI_TEST("the same execute is answered from the record, conflicts and stale requests are refused") {
	Bench bench;
	const auto request = bench.request("publication.state.read", "kick-1");
	const auto first = bench.run(request);
	LAPILLI_CHECK_EQ(bench.run(request).id, first.id);
	LAPILLI_CHECK_EQ(bench.fetches, 1);

	auto changed = request;
	changed.input_hash = std::string(64, '2');
	LAPILLI_CHECK(bench.refusal(changed) == ErrorCode::idem_conflict);
	auto twin = request;
	twin.target.kick = "kick-2";
	LAPILLI_CHECK(bench.refusal(twin) == ErrorCode::idem_conflict);
	//未受付と見て出し直した kick には、元の記録を返す
	twin.previous_kick = "kick-1";
	const auto original = bench.provider->execute(twin, {});
	LAPILLI_CHECK(original && original->data.result->kick == "kick-1" && bench.fetches == 1);
	twin.target.attempt = 2;
	LAPILLI_CHECK(bench.refusal(twin) == ErrorCode::precondition_failed);	//成功した読取は再試行しない

	auto late = bench.request("publication.state.read", "kick-3");
	bench.now += 60001;
	LAPILLI_CHECK(bench.refusal(late) == ErrorCode::expired);
	auto pinned = bench.request("publication.state.read", "kick-4");
	pinned.target.pin.decl_rev = std::string(64, '0');
	LAPILLI_CHECK(bench.refusal(pinned) == ErrorCode::pin_mismatch);
	auto extra = bench.request("publication.state.read", "kick-5");
	extra.args["command"] = "push";
	LAPILLI_CHECK(bench.refusal(extra) == ErrorCode::invalid_argument);
	auto approved = bench.request("publication.state.read", "kick-6");
	approved.approval_id = "approval-1";
	LAPILLI_CHECK(bench.refusal(approved) == ErrorCode::invalid_argument);
}

LAPILLI_TEST("a retryable failure admits exactly the next attempt") {
	Bench bench;
	bench.status = 0;
	auto request = bench.request("publication.state.read", "kick-1");
	bench.run(request);
	bench.status = 200;
	request.target.kick = "kick-2";
	request.target.attempt = 2;
	LAPILLI_CHECK(bench.refusal(request) == ErrorCode::precondition_failed);	//previousKick が無い
	request.previous_kick = "kick-1";
	LAPILLI_CHECK(bench.run(request).status == ExecStatus::succeeded);
}

LAPILLI_TEST("status, result and cancel follow the record") {
	Bench bench;
	const auto request = bench.request("publication.state.read", "kick-1");
	LAPILLI_CHECK(bench.provider->get_status({request.ctx, request.target, std::nullopt, std::nullopt}, {}).error().code == ErrorCode::not_found);
	const auto result = bench.run(request);
	const auto status = bench.provider->get_status({request.ctx, request.target, std::nullopt, std::nullopt}, {});
	LAPILLI_CHECK(status && status->data.status == ExecStatus::succeeded && status->data.result_id == result.id);
	LAPILLI_CHECK(bench.provider->get_status({request.ctx, request.target, std::nullopt, 9}, {}).error().code == ErrorCode::not_ready);
	LAPILLI_CHECK(bench.provider->get_status({request.ctx, request.target, "other", std::nullopt}, {}).error().code == ErrorCode::precondition_failed);
	LAPILLI_CHECK_EQ(bench.provider->get_result({request.ctx, request.target, std::nullopt, result.id}, {})->data.result->id, result.id);
	LAPILLI_CHECK(bench.provider->get_result({request.ctx, request.target, std::nullopt, "other"}, {}).error().code == ErrorCode::precondition_failed);
	const auto cancelled = bench.provider->cancel({request.ctx, request.target, status->data.execution, "cancel-1", 2, bench.now + 1000, "stop", std::nullopt}, {});
	LAPILLI_CHECK(!cancelled && cancelled.error().code == ErrorCode::cancel_unsupported);
}

LAPILLI_TEST("main verification reads the registered remote of the work, not the one in the request") {
	const auto git = [](const fs::path& cwd, std::vector<std::string> args) {
		lapilli::process::Spec spec;
		spec.argv = {"git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "init.defaultBranch=main", "-c", "commit.gpgsign=false"};
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.cwd = cwd;
		const auto result = lapilli::process::run(spec);
		if (!result.ok()) throw lapilli::test::Failure("git " + args.front() + " failed: " + result.err);
		return lapilli::text::js_trim(result.out);
	};
	const auto root = fs::temp_directory_path() / ("ana-revisor-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	const auto origin = root / "LUDIARS" / "Concordia";
	fs::create_directories(origin);
	git(origin, {"init", "--quiet"});
	git(origin, {"commit", "--quiet", "--allow-empty", "-m", "squash"});
	const auto squash = git(origin, {"rev-parse", "HEAD"});

	Bench bench;
	bench.store = root / "store";
	bench.remote.url = "file://" + std::string(origin.generic_string().starts_with('/') ? "" : "/") + origin.generic_string();
	bench.provider.emplace(bench.options());
	Json args{{"work", "work-1"}, {"change", "change-1"}, {"pr", "pr-1"}, {"review", "review-2"}, {"merge", squash}, {"receipt", "publication-1"}, {"target", "target-1"}};
	const auto exact = bench.run(bench.request("publication.main.verify", "kick-1", args));
	LAPILLI_CHECK(*exact.outcome == "exact" && exact.refs["observed"] == squash && bench.records.contains(exact.refs["proof"].get<std::string>()));
	const auto part = parse_publication_bundle(bench.evidence.at(0));
	LAPILLI_CHECK(part && part->remote && part->remote->for_publication_id == "publication-1" && part->remote->relation == Relation::exact);

	args["target"] = "target-2";
	LAPILLI_CHECK_EQ(bench.run(bench.request("publication.main.verify", "kick-2", args)).error->kind, std::string("target-mismatch"));
	fs::remove_all(origin);
	args["target"] = "target-1";
	const auto gone = bench.run(bench.request("publication.main.verify", "kick-3", args));
	LAPILLI_CHECK(*gone.outcome == "unknown" && gone.refs["reason"] == "remote-unreachable");
	std::error_code ec;
	fs::remove_all(root, ec);
}
