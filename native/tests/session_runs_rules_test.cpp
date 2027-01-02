// Domain: session-runs
// 台帳の純粋な規則と、受ける本文の形 (spec/feature/session-runs.md 第 4・5・9・10 章)。
#include "app/session_run_runtime.hpp"
#include "session_runs_support.hpp"

using namespace concordia;
using namespace concordia::test;
namespace runs = concordia::session_runs;

namespace {

std::string refused(const Json& form) {
	const auto parsed = runs::parse_workflow(form.dump());
	return parsed.value ? "" : parsed.error;
}
std::string refused_operation(const Json& more) { return refused(workflow_form(Json{{"operations", Json::array({capture_operation(more)})}})); }
std::string refused_eligibility(const Json& more) { return refused_operation(Json{{"eligibility", merged(capture_operation().at("eligibility"), more)}}); }

Json submission(const Json& more = Json::object()) {
	return merged(Json{{"schemaVersion", 1}, {"idempotencyKey", "k"}, {"ledgerEpoch", "e1-0"}, {"requester", "owner"},
					  {"workflow", Json{{"id", "w"}, {"version", "1"}, {"definitionHash", kDefinition}}}, {"service", "s"}, {"operation", "o"}, {"profile", "p"}, {"target", "t"}, {"input", Json::object()}},
		more);
}
std::string hash_of(const Json& more) { return runs::request_hash(*runs::parse_submission(submission(more).dump()).value); }

} // namespace

LAPILLI_TEST("上限の数は、書かなければ登録できない") {
	LAPILLI_CHECK_EQ(refused(workflow_form()), std::string());
	for (const auto* key : {"maxConcurrent", "maxPerDay", "maxConsecutiveFailures"}) {
		auto limits = workflow_form().at("limits");
		limits.erase(key);
		LAPILLI_CHECK_EQ(refused(workflow_form(Json{{"limits", limits}})), "body.limits." + std::string(key) + ": required");
		limits[key] = 0;
		LAPILLI_CHECK_EQ(refused(workflow_form(Json{{"limits", limits}})), "body.limits." + std::string(key) + ": must be at least 1");
	}
}

LAPILLI_TEST("登録の決まり: 本人の仕事・個人契約・実行物の印・6 時間・人の判断") {
	LAPILLI_CHECK_EQ(refused(workflow_form(Json{{"ownerWork", false}})), std::string("body.ownerWork: the personal contract runs only the owner's own work"));
	LAPILLI_CHECK_EQ(refused(workflow_form(Json{{"contract", "org-key"}})), std::string("body.contract: unexpected value"));
	LAPILLI_CHECK_EQ(refused(workflow_form(Json{{"note", "x"}})), std::string("body.note: unknown key"));
	LAPILLI_CHECK_EQ(refused(workflow_form(Json{{"schemaVersion", 2}})), std::string("body.schemaVersion: must be 1"));
	LAPILLI_CHECK_EQ(refused(workflow_form(Json{{"operations", Json::array({capture_operation(), capture_operation()})}})), std::string("body.operations[1].operation: duplicated"));
	LAPILLI_CHECK_EQ(refused_operation(Json{{"requires", Json{{"vulkan", "cpu"}}}}), std::string("body.operations[0].requires.executableSha256: required"));
	LAPILLI_CHECK_EQ(refused_operation(Json{{"timeLimitSec", 21'600}}), std::string("body.operations[0].timeLimitSec: with cleanupSec at most 6 hours"));
	LAPILLI_CHECK_EQ(refused_operation(Json{{"effects", Json::array({"merge"})}}), std::string("body.operations[0].automatic: a person decides operations with effects"));
	LAPILLI_CHECK_EQ(refused_operation(Json{{"effects", Json::array({"deploy"})}, {"automatic", false}}), std::string("body.operations[0].effects: unexpected value"));
	LAPILLI_CHECK_EQ(refused_operation(Json{{"kind", "batch"}}), std::string("body.operations[0].kind: unexpected value"));
	//dots は、規約と鍵の渡し方を確かめるまで登録できない
	const auto target = runs::parse_target(Json{{"schemaVersion", 1}, {"id", "d"}, {"provider", "codex-cloud"}, {"environmentId", "e"}, {"launcherSite", "s"}}.dump());
	LAPILLI_CHECK_EQ(target.error, std::string("body.provider: unexpected value"));
}

LAPILLI_TEST("委託条件の証拠が無い操作は、登録できてもクラウドの起動先へは出せない") {
	auto operation = capture_operation();
	operation.erase("eligibility");
	const auto local = runs::parse_workflow(workflow_form(Json{{"operations", Json::array({operation})}}).dump());
	const auto cloud = runs::parse_workflow(workflow_form().dump());
	LAPILLI_CHECK(local.value && cloud.value);
	const auto* without = &local.value->operations.at(0);
	const auto* with = &cloud.value->operations.at(0);
	const runs::TargetState worker{.provider = runs::Provider::Worker, .verified = true};
	const runs::TargetState claude{.provider = runs::Provider::ClaudeCloud, .verified = true};
	LAPILLI_CHECK(!runs::target_denial(worker, without) && !runs::target_denial(worker, with) && !runs::target_denial(claude, with));
	LAPILLI_CHECK(runs::target_denial(claude, without) == runs::Denial::NotCloudEligible);
	LAPILLI_CHECK(runs::target_denial(std::nullopt, with) == runs::Denial::TargetNotRegistered);
	LAPILLI_CHECK_EQ(std::string(runs::name_of(runs::Denial::NotCloudEligible)), std::string("not_cloud_eligible"));
}

LAPILLI_TEST("委託条件: 撮影だけは、軽くても LLM が要らなくても出せる。大きさと環境の条件は残る") {
	LAPILLI_CHECK_EQ(refused_eligibility(Json{{"repositoryBytes", 50'000'000}}), std::string());
	LAPILLI_CHECK(refused_eligibility(Json{{"repositoryBytes", 50'000'001}}).ends_with("over 50 MB"));
	LAPILLI_CHECK(refused_eligibility(Json{{"repositoryBytes", 0}}).ends_with("must be at least 1"));	//測っていない値を 0 で通さない
	LAPILLI_CHECK(refused_eligibility(Json{{"standardEnvironment", false}}).ends_with("must be true"));
	LAPILLI_CHECK(refused_eligibility(Json{{"largeDependencyClone", true}}).ends_with("must be false"));
	for (const auto& [heavy, llm] : {std::pair{false, false}, std::pair{true, false}, std::pair{false, true}}) {
		LAPILLI_CHECK_EQ(refused_eligibility(Json{{"heavyWork", heavy}, {"needsLlm", llm}}), std::string());
		LAPILLI_CHECK(refused_eligibility(Json{{"capture", false}, {"heavyWork", heavy}, {"needsLlm", llm}}).ends_with("only a capture may be light or run without an LLM"));
	}
	LAPILLI_CHECK_EQ(refused_eligibility(Json{{"capture", false}, {"heavyWork", true}, {"needsLlm", true}}), std::string());
}

LAPILLI_TEST("要求の印は、中身が 1 つでも違えば変わり、キーと世代では変わらない") {
	const auto base = hash_of(Json::object());
	LAPILLI_CHECK_EQ(hash_of(Json{{"idempotencyKey", "other"}, {"ledgerEpoch", "e2-0"}}), base);
	LAPILLI_CHECK_EQ(hash_of(Json{{"input", Json{{"a", 1}, {"b", 2}}}}), hash_of(Json{{"input", Json{{"b", 2}, {"a", 1}}}}));
	std::vector<std::string> hashes{base};
	for (const auto& more : {Json{{"service", "x"}}, Json{{"operation", "x"}}, Json{{"profile", "x"}}, Json{{"target", "x"}}, Json{{"service", "so"}, {"operation", ""}}, Json{{"input", Json{{"a", 1}}}},
			 Json{{"input", Json{{"a", "1"}}}}, Json{{"input", Json{{"a", true}}}}, Json{{"workflow", Json{{"id", "w"}, {"version", "2"}, {"definitionHash", kDefinition}}}}}) {
		if (more.contains("operation") && more.at("operation") == "") continue;
		hashes.push_back(hash_of(more));
	}
	std::sort(hashes.begin(), hashes.end());
	LAPILLI_CHECK(std::adjacent_find(hashes.begin(), hashes.end()) == hashes.end());
	for (const auto& value : {Json(1.5), Json(nullptr), Json::array(), Json(9'007'199'254'740'992)}) LAPILLI_CHECK(!runs::parse_submission(submission(Json{{"input", Json{{"a", value}}}}).dump()).value);
	LAPILLI_CHECK_EQ(runs::parse_submission(submission(Json{{"force", true}}).dump()).error, std::string("body.force: unknown key"));
}

LAPILLI_TEST("鍵は、番号・世代・ランナーの乱数・秘密のどれが違っても別の値") {
	const auto key = runs::derive_key("secret", "a", "e", "n");
	LAPILLI_CHECK_EQ(key.size(), std::size_t{43});
	LAPILLI_CHECK_EQ(runs::derive_key("secret", "a", "e", "n"), key);
	for (const auto& other : {runs::derive_key("secreT", "a", "e", "n"), runs::derive_key("secret", "b", "e", "n"), runs::derive_key("secret", "a", "f", "n"), runs::derive_key("secret", "a", "e", "m")}) {
		LAPILLI_CHECK(other != key);
	}
}

LAPILLI_TEST("期限: 渡す前なら expired、渡した後なら unknown。どちらも待ちへ戻らない") {
	runs::Run run;
	run.state = runs::RunState::Reserved;
	run.key = runs::KeyState::Issued;
	run.launch_by = 100;
	LAPILLI_CHECK(!runs::expire(run, 99));
	LAPILLI_CHECK(runs::expire(run, 100));
	LAPILLI_CHECK(run.state == runs::RunState::Expired && run.key == runs::KeyState::Expired);
	LAPILLI_CHECK(!runs::expire(run, 1000));
	run.state = runs::RunState::Running;
	run.key = runs::KeyState::Bound;
	run.lease_expires_at = 200;
	run.expires_at = 900;
	LAPILLI_CHECK(!runs::expire(run, 199));
	LAPILLI_CHECK(runs::expire(run, 200));
	LAPILLI_CHECK(run.state == runs::RunState::Unknown && run.key == runs::KeyState::Bound);	//持ち主の遅れた結果を待つ
	LAPILLI_CHECK_EQ(*run.reason, std::string("lease_lost"));
}

LAPILLI_TEST("取り消していないのに「取り消した」と名乗る結果は、失敗とする") {
	runs::Run run;
	runs::Finish finish;
	finish.outcome = runs::Outcome::Cancelled;
	finish.cleanup = runs::Cleanup::Clean;
	LAPILLI_CHECK_EQ(*runs::settle(run, finish).reason, std::string("cancelled_without_request"));
	run.cancel_requested = true;
	LAPILLI_CHECK(runs::settle(run, finish).state == runs::RunState::Cancelled);
	finish.cleanup = runs::Cleanup::Leftover;
	LAPILLI_CHECK_EQ(*runs::settle(run, finish).reason, std::string("leftover_processes"));
}

LAPILLI_TEST("設定: 既定は切。欠けた物・DB と同じフォルダの控えでは起動しない") {
	TempDb data;
	TempDb outside;
	const auto db = std::optional(data.dir + "/cc.db");
	int taken = 0;
	const auto secret = [&taken](std::string_view name) {
		LAPILLI_CHECK_EQ(std::string(name), std::string("CONCORDIA_SESSION_RUN_SECRET"));
		++taken;
		return std::optional(kRunSecret);
	};
	const auto none = [](std::string_view) { return std::optional<std::string>(); };
	const auto on = [](const std::string& path) { return env_of(Json{{"CONCORDIA_SESSION_RUNS", "1"}, {"CONCORDIA_SESSION_RUN_EPOCH_PATH", path}}); };
	const auto good = on((rooted(outside.dir) / "epoch.json").string());
	LAPILLI_CHECK(!app::read_session_run_config(env_of(Json::object()), secret, db));
	LAPILLI_CHECK_EQ(taken, 1);	//切でも、秘密を環境に残さない
	LAPILLI_CHECK(app::read_session_run_config(good, secret, db).has_value());
	LAPILLI_CHECK_THROWS(app::read_session_run_config(good, none, db));
	LAPILLI_CHECK_THROWS(app::read_session_run_config(good, secret, std::nullopt));
	LAPILLI_CHECK_THROWS(app::read_session_run_config(env_of(Json{{"CONCORDIA_SESSION_RUNS", "1"}}), secret, db));
	LAPILLI_CHECK_THROWS(app::read_session_run_config(on("epoch.json"), secret, db));
	LAPILLI_CHECK_THROWS(app::read_session_run_config(on(rooted(data.dir).string() + "/epoch.json"), secret, db));
	LAPILLI_CHECK_THROWS(app::read_session_run_config(on(rooted(data.dir).string() + "/x/../epoch.json"), secret, db));
	LAPILLI_CHECK_THROWS(app::read_session_run_config(on(rooted(data.dir).string() + "/x/epoch.json"), secret, db));
	LAPILLI_CHECK(app::read_session_run_config(on(rooted(data.dir).string() + "-other/epoch.json"), secret, db).has_value());
	LAPILLI_CHECK_THROWS(app::read_session_run_config(env_of(Json{{"CONCORDIA_SESSION_RUNS", "yes"}}), secret, db));
	//auto は既定有効化の形。前提が全部そろえば開き、欠ければ起動を止めず閉じたまま
	const auto automatic = [](const std::string& path) { return env_of(Json{{"CONCORDIA_SESSION_RUNS", "auto"}, {"CONCORDIA_SESSION_RUN_EPOCH_PATH", path}}); };
	LAPILLI_CHECK(app::read_session_run_config(automatic((rooted(outside.dir) / "epoch.json").string()), secret, db).has_value());
	LAPILLI_CHECK(!app::read_session_run_config(automatic((rooted(outside.dir) / "epoch.json").string()), none, db));
	LAPILLI_CHECK(!app::read_session_run_config(env_of(Json{{"CONCORDIA_SESSION_RUNS", "auto"}}), secret, db));
	LAPILLI_CHECK(!app::read_session_run_config(automatic(rooted(data.dir).string() + "/epoch.json"), secret, db));
	LAPILLI_CHECK(!app::read_session_run_config(automatic("epoch.json"), secret, db));
	LAPILLI_CHECK(!app::read_session_run_config(automatic((rooted(outside.dir) / "epoch.json").string()),
		[](std::string_view) { return std::optional(std::string("short")); }, db));
	//短い秘密では台帳を作らない
	const org::Clock clock{[] { return kRunStart; }, [] { return std::string("00000000-0000-4000-8000-000000000000"); }};
	LAPILLI_CHECK_THROWS(session_runs::Ledger(data.open(), {clock, lapilli::crypto::random_bytes, "short", rooted(outside.dir) / "epoch.json"}));
}

LAPILLI_TEST("組み立てると口がつながり、今の世代を名乗る") {
	TempDb data;
	TempDb outside;
	std::vector<std::string> logs;
	app::SessionRunRuntime runtime(data.open(), {kRunSecret, rooted(outside.dir) / "epoch.json"},
		{[] { return kRunStart; }, [] { return std::string("00000000-0000-4000-8000-000000000000"); }}, [&logs](const std::string& line) { logs.push_back(line); });
	http::RouteDeps deps;
	runtime.connect(deps);
	const auto answer = answer_of(http::handle_session_runs(deps.session_runs, InboundSites::request("GET", "/v1/session-runs/ledger"), {}));
	LAPILLI_CHECK_EQ(answer.status, 200);
	LAPILLI_CHECK(!answer.body.at("halted").get<bool>());
	LAPILLI_CHECK(logs.at(0).contains(answer.body.at("ledgerEpoch").get<std::string>()));
	LAPILLI_CHECK(!logs.at(0).contains(kRunSecret));
	LAPILLI_CHECK_EQ(answer_of(http::handle_session_runs(deps.session_runs, InboundSites::request("GET", "/v1/nexus/session-runs"), {})).error(), std::string("nexus_unavailable"));
}
