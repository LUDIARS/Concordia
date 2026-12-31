// Domain: taskflow
// P7c: Actio の棚卸しと確認チェックシートと一覧 (TS 版 src/taskflow/triage-*.ts・confirmation-*.ts・overview.ts・
// actio-overview-cache.ts・discord/actio-triage.ts の場合を写す)。
// Node 版が書き出した期待値 (native/parity/fixtures/taskflow.json、native/parity/tools/taskflow.mjs) と突き合わせる。
// TS 版の triage-policy.test.ts・triage-runtime.test.ts・confirmation-application.test.ts の場合は期待値の classify / flow に含めた。
#include "actio/task_client.hpp"
#include "control_cards/repository.hpp"
#include "control_cards/schema.hpp"
#include "shared/number_text.hpp"
#include "taskflow/collation.hpp"
#include "taskflow/overview.hpp"
#include "taskflow/policy.hpp"
#include "taskflow/report.hpp"
#include "taskflow/repository.hpp"
#include "taskflow/runtime.hpp"
#include "taskflow/scan.hpp"

#include "shared/text.hpp"
#include "taskflow_fixture.hpp"

#include <lapilli/test/check.hpp>

#include <atomic>
#include <chrono>
#include <thread>

using namespace concordia;
using namespace concordia::taskflow;
using namespace taskflow_fixture;
using actio_fixture::binding_of;
using actio_fixture::bindings_of;

namespace {

lapilli::sqlite::Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return lapilli::sqlite::Database::open(":memory:", options);
}

TriageRepository fresh_repository() {
	auto db = memory_db();
	ensure_triage_schema(db);
	return TriageRepository(std::move(db));
}

int sign(int value) { return value < 0 ? -1 : value > 0 ? 1 : 0; }

Json scan_json(const ScanResult& result) {
	Json proposals = Json::array();
	for (const auto& proposal : result.proposals) proposals.push_back(proposal_json(proposal));
	return Json{{"report", report_json(result.report)}, {"proposals", proposals}, {"confirmations", confirmations_json(result.confirmations)}};
}

Json day_json(const std::optional<DayRow>& day) {
	if (!day) return nullptr;
	return Json{{"date", day->date}, {"started", day->started},
		{"report", day->report && !day->report->empty() ? lapilli::json::parse(*day->report) : Json(nullptr)}, {"delivery", day->delivery}};
}

Json checksheet_day_json(const std::optional<ChecksheetDay>& day) {
	if (!day) return nullptr;
	return Json{{"date", day->date}, {"discoveryFailed", day->discovery_failed}, {"ready", day->ready}};
}

std::set<std::string> active_of(const Json& value, const Normalizer& names) {
	std::set<std::string> out;
	for (const auto& id : value) out.insert(names.actual(id.get<std::string>()));
	return out;
}

Json sorted_paths(const Json& requests) {
	std::vector<std::string> paths;
	for (const auto& request : requests) paths.push_back(request.at("method").get<std::string>() + " " + request.at("path").get<std::string>());
	std::sort(paths.begin(), paths.end());
	return paths;
}

} // namespace

LAPILLI_TEST("parity: localeCompare の近似 (棚卸しの並べ・一覧の並べに使う範囲)") {
	for (const auto& pair : fixture().at("locale_compare")) {
		const auto a = pair.at("a").get<std::string>();
		const auto b = pair.at("b").get<std::string>();
		LAPILLI_CHECK(same(Json(sign(locale_compare(a, b))), pair.at("result"), a + " <> " + b));
	}
}

LAPILLI_TEST("parity: 棚卸しの分類 (classifyTriageTasks。TS 版のテストの 7 件を含む)") {
	for (const auto& scenario : fixture().at("classify")) {
		std::vector<TriageTask> tasks;
		for (const auto& task : scenario.at("tasks")) tasks.push_back(task_of(task));
		Json result = Json::array();
		for (const auto& entry : classify_triage_tasks(tasks, scenario.at("now").get<std::int64_t>())) {
			result.push_back({{"id", entry.task.id}, {"category", category_name(entry.category)}, {"reason", entry.reason},
				{"keep", entry.keep ? Json(entry.keep->id) : Json(nullptr)}});
		}
		LAPILLI_CHECK(same(result, scenario.at("result"), scenario.at("name").get<std::string>()));
	}
}

LAPILLI_TEST("parity: 書き込み前の確かめ (cancellationAction)") {
	for (const auto& scenario : fixture().at("cancellation")) {
		const bool cancel = may_cancel(cancellation_of(scenario.at("proposal")), opt_task(scenario.at("target")), opt_task(scenario.at("kept")));
		LAPILLI_CHECK(same(Json(cancel ? "cancel" : "changed"), scenario.at("result"), scenario.dump()));
	}
}

LAPILLI_TEST("parity: Actio のタスク → 棚卸しの 1 件 (triageTask。revision・PR の拾い方・作業中)") {
	for (const auto& scenario : fixture().at("triage_task")) {
		Json actual;
		try {
			actual = Json{{"result", task_json(triage_task(scenario.at("task")))}};
		} catch (const std::exception& error) {
			actual = Json{{"error", error.what()}};
		}
		Json expected = scenario.contains("error") ? Json{{"error", scenario.at("error")}} : Json{{"result", scenario.at("result")}};
		LAPILLI_CHECK(same(actual, expected, scenario.at("task").dump()));
	}
}

LAPILLI_TEST("parity: 確認の書き込みの中身と読み戻し (confirmationPatch・confirmationReadback)") {
	for (const auto& scenario : fixture().at("confirmation")) {
		const auto patch = confirmation_patch(opt_task(scenario.at("task")), target_of(scenario.at("target")), decision_of(scenario.at("decision")));
		const Json actual = patch ? Json{{"status", patch->status}, {"description", patch->description}} : Json(nullptr);
		LAPILLI_CHECK(same(actual, scenario.at("patch"), scenario.at("decision").dump()));
		if (!patch) continue;
		for (const auto& readback : scenario.at("readbacks")) {
			LAPILLI_CHECK(same(Json(confirmation_readback(opt_task(readback.at("task")), *patch)), readback.at("result"), readback.dump()));
		}
	}
}

LAPILLI_TEST("parity: 要約の文 (summarizeTriage の全部と確認の明細なし)") {
	for (const auto& scenario : fixture().at("summary")) {
		const auto report = parse_report(scenario.at("report"));
		LAPILLI_CHECK(same(report_json(report), scenario.at("report"), "report round trip"));
		LAPILLI_CHECK(same(Json(summarize_triage(report)), scenario.at("full"), "full"));
		LAPILLI_CHECK(same(Json(summarize_triage(report, false)), scenario.at("brief"), "brief"));
	}
}

LAPILLI_TEST("parity: 1 日分の読み取り (scanTriage。取れないプロジェクト・紐付けの失敗)") {
	const auto& scenario = fixture().at("scan");
	const auto bindings = bindings_of(scenario.at("bindings"));
	Json keys = Json::array();
	for (const auto& binding : bindings) keys.push_back(triage_binding_key(binding));
	actio::Binding extra;
	extra.project_id = "x";
	extra.owner_id = "owner";
	extra.team_id = "t";
	extra.subsidiary_id = "s";
	keys.push_back(triage_binding_key(extra));
	LAPILLI_CHECK(same(keys, scenario.at("keys"), "binding keys"));
	const auto& lists = scenario.at("lists");
	ScanInput input;
	input.date = scenario.at("date").get<std::string>();
	input.now_ms = scenario.at("now").get<std::int64_t>();
	input.list = [&lists](const actio::Binding& binding, const BudgetCheck& check) {
		check();
		const auto& value = lists.at(binding.project_id);
		if (value.is_string()) throw actio::ActioError("Actio read timed out");
		std::vector<TriageTask> tasks;
		for (const auto& task : value) tasks.push_back(task_of(task));
		return tasks;
	};
	input.new_id = [] { return shared::random_uuid(); };
	input.bindings = [&bindings] { return bindings; };
	Normalizer names;
	LAPILLI_CHECK(same(names.apply(scan_json(scan_triage(input))), scenario.at("result"), "scan"));
	input.bindings = []() -> std::vector<actio::Binding> { throw actio::ActioError("down"); };
	Normalizer failed;
	LAPILLI_CHECK(same(failed.apply(scan_json(scan_triage(input))), scenario.at("discovery_failed"), "discovery failed"));
}

LAPILLI_TEST("サービスとしての紐付けは書けないので、分類だけを載せ、整理案と確認の行を作らない") {
	const auto& scenario = fixture().at("scan");
	auto bindings = bindings_of(scenario.at("bindings"));
	const auto& lists = scenario.at("lists");
	ScanInput input;
	input.date = scenario.at("date").get<std::string>();
	input.now_ms = scenario.at("now").get<std::int64_t>();
	input.list = [&lists](const actio::Binding& binding, const BudgetCheck&) {
		std::vector<TriageTask> tasks;
		const auto& value = lists.at(binding.project_id);
		if (value.is_array()) {
			for (const auto& task : value) tasks.push_back(task_of(task));
		}
		return tasks;
	};
	input.new_id = [] { return shared::random_uuid(); };
	input.bindings = [&bindings] { return bindings; };
	const auto usual = scan_triage(input);
	for (auto& binding : bindings) binding.auth_mode = "service";
	const auto read_only = scan_triage(input);
	const auto entries = [](const ScanResult& result) {
		std::size_t count = 0;
		for (const auto& project : result.report.projects) count += project.entries.size();
		return count;
	};
	const auto checks = [](const ScanResult& result) {
		std::size_t count = 0;
		for (const auto& project : result.confirmations) count += project.items.size();
		return count;
	};
	LAPILLI_CHECK(!usual.proposals.empty() && checks(usual) > 0);
	LAPILLI_CHECK(read_only.proposals.empty());
	LAPILLI_CHECK_EQ(checks(read_only), std::size_t{0});
	LAPILLI_CHECK_EQ(entries(read_only), entries(usual));
}

LAPILLI_TEST("読み取りの持ち時間を過ぎたプロジェクトは timeout、他のプロジェクトは読む") {
	actio::Binding slow;
	slow.project = "Slow";
	slow.project_id = "slow";
	actio::Binding fast = slow;
	fast.project = "Fast";
	fast.project_id = "fast";
	ScanInput input;
	input.date = "2026-12-14";
	input.now_ms = 0;
	input.budget = std::chrono::milliseconds(50);
	input.bindings = [&] { return std::vector<actio::Binding>{slow, fast}; };
	input.new_id = [] { return shared::random_uuid(); };
	input.list = [](const actio::Binding& binding, const BudgetCheck& check) {
		if (binding.project_id == "slow") {
			std::this_thread::sleep_for(std::chrono::milliseconds(120));
			check();
		}
		return std::vector<TriageTask>{};
	};
	const auto result = scan_triage(input);
	LAPILLI_CHECK_EQ(result.report.projects.size(), std::size_t{2});
	LAPILLI_CHECK(result.report.projects[0].error == std::optional<std::string>("timeout"));
	LAPILLI_CHECK(!result.report.projects[1].error);
	LAPILLI_CHECK(result.confirmations[0].error == std::optional<std::string>("timeout"));
}

LAPILLI_TEST("parity: 表の読み書き (actio_triage_*・actio_checksheet_*)") {
	auto repo = fresh_repository();
	Normalizer names;
	for (const auto& step : fixture().at("repository")) {
		const auto op = step.at("op").get<std::string>();
		const auto& args = step.at("args");
		Json actual_args = args;
		Json result;
		std::optional<std::string> error;
		try {
			if (op == "checksheetDay") result = checksheet_day_json(repo.checksheet_day(args.at(0).is_null() ? std::nullopt : std::optional<std::string>(args.at(0).get<std::string>())));
			else if (op == "day") result = day_json(repo.day(args.at(0).is_null() ? std::nullopt : std::optional<std::string>(args.at(0).get<std::string>())));
			else if (op == "reserve") result = repo.reserve(args.at(0).get<std::string>(), args.at(1).get<std::int64_t>());
			else if (op == "claimDelivery") result = repo.claim_delivery(args.at(0).get<std::string>());
			else if (op == "sent") {
				repo.sent(args.at(0).get<std::string>());
				result = nullptr;
			} else if (op == "save") {
				std::vector<TriageProposal> plans;
				for (const auto& plan : args.at(1)) plans.push_back(parse_proposal(plan));
				repo.save(parse_report(args.at(0)), plans, confirmations_of(args.at(2)));
				result = nullptr;
			} else if (op == "proposals") result = stored_list_json(repo.proposals(args.at(0).get<std::string>()));
			else if (op == "approved") result = stored_list_json(repo.approved());
			//TS 版は質問の行の番号を返す。C++ 版はカードの源の鍵 (整理案の ID) なので、取れたかどうかだけを比べる
			else if (op == "claimCard") result = repo.claim_card(args.at(0).get<std::string>()) ? Json(7) : Json(nullptr);
			else if (op == "decide") result = repo.decide(args.at(0).get<std::string>(), args.at(1).get<std::string>(), args.at(2).get<std::string>());
			else if (op == "claimResultNotice") result = repo.claim_result_notice(args.at(0).get<std::string>());
			else if (op == "claimApplication") result = repo.claim_application(args.at(0).get<std::string>());
			else if (op == "claimWrite") result = repo.claim_write(args.at(0).get<std::string>(), target_of(args.at(1)));
			else if (op == "releaseUnchangedWrite") {
				repo.release_unchanged_write(args.at(0).get<std::string>(), target_of(args.at(1)));
				result = nullptr;
			} else if (op == "recordResults") {
				repo.record_results(args.at(0).get<std::string>(), args.at(1), args.at(2).get<bool>());
				result = nullptr;
			} else if (op == "projects") {
				result = checksheet_projects_json(repo.checksheet_projects(args.at(0).get<std::string>(), active_of(args.at(1), names)));
			} else if (op == "page") {
				result = checksheet_items_json(repo.checksheet_page(args.at(0).get<std::string>(), args.at(1).get<std::int64_t>(),
					args.at(2).get<std::int64_t>(), active_of(args.at(3), names)));
			} else if (op == "submit") {
				std::vector<ConfirmationSelection> selections;
				for (const auto& item : args.at(2)) selections.push_back(selection_of(item));
				result = repo.submit(args.at(0).get<std::string>(), args.at(1).get<std::int64_t>(), selections, args.at(3).get<std::string>(),
					args.at(4).get<std::int64_t>(), [] { return shared::random_uuid(); });
			} else if (op == "queued") result = jobs_json(repo.queued());
			else if (op == "claim") result = repo.claim(names.actual(args.at(0).get<std::string>()));
			else if (op == "finish") {
				repo.finish(names.actual(args.at(0).get<std::string>()), args.at(1).get<std::string>());
				result = nullptr;
			} else {
				LAPILLI_CHECK(false && "unknown op");
			}
		} catch (const std::exception& failure) {
			error = failure.what();
		}
		Json actual = Json{{"op", op}, {"args", names.apply(actual_args)}};
		if (error) actual["error"] = *error;
		else actual["result"] = names.apply(result);
		LAPILLI_CHECK(same(actual, step, op + " " + args.dump()));
	}
}

LAPILLI_TEST("parity: Actio の口 (listForTriage・cancelTriagedTask・recordConfirmation)") {
	const auto& client = fixture().at("client");
	{
		const auto& scenario = client.at("list");
		FakeActio fake(scenario.at("tasks"));
		actio::WorkflowClient workflow(fake.request());
		Json result = Json::array();
		for (const auto& task : workflow.list_for_triage(binding_of(scenario.at("binding")), [] {})) result.push_back(task_json(task));
		LAPILLI_CHECK(same(result, scenario.at("result"), "list"));
		LAPILLI_CHECK(same(fake.requests(), scenario.at("requests"), "list requests"));
	}
	{
		const auto& scenario = client.at("list_duplicate");
		const Json tasks = scenario.at("tasks");
		actio::WorkflowClient workflow([tasks](const actio::Binding&, const std::string&, const std::string&, const std::optional<Json>&) {
			return Json{{"tasks", tasks}};
		});
		std::string error;
		try {
			workflow.list_for_triage(binding_of(scenario.at("binding")), [] {});
		} catch (const std::exception& failure) {
			error = failure.what();
		}
		LAPILLI_CHECK(same(Json(error), scenario.at("error"), "list duplicate"));
	}
	for (const auto& scenario : client.at("cancel")) {
		const auto fail = scenario.at("failPatch").get<std::set<std::string>>();
		FakeActio fake(scenario.at("tasks"), fail);
		actio::WorkflowClient workflow(fake.request());
		std::string result;
		try {
			result = workflow.cancel_triaged_task(binding_of(scenario.at("binding")), cancellation_of(scenario.at("proposal")),
				"Concordia 棚卸し 2026-12-14 / plan (承認者 x)");
		} catch (const std::exception& failure) {
			result = std::string("error: ") + failure.what();
		}
		const auto name = scenario.at("name").get<std::string>();
		LAPILLI_CHECK(same(Json(result), scenario.at("result"), "cancel " + name));
		LAPILLI_CHECK(same(fake.requests(), scenario.at("requests"), "cancel requests " + name));
	}
	for (const auto& scenario : client.at("record")) {
		const auto fail = scenario.at("failPatch").get<std::set<std::string>>();
		FakeActio fake(scenario.at("tasks"), fail);
		actio::WorkflowClient workflow(fake.request());
		const bool owns = scenario.at("owns").get<bool>();
		std::string result;
		try {
			result = workflow.record_confirmation(binding_of(scenario.at("binding")), target_of(scenario.at("target")),
				decision_of(scenario.at("decision")), [owns] { return owns; });
		} catch (const std::exception& failure) {
			result = std::string("error: ") + failure.what();
		}
		const auto name = scenario.at("name").get<std::string>();
		LAPILLI_CHECK(same(Json(result), scenario.at("result"), "record " + name));
		LAPILLI_CHECK(same(fake.requests(), scenario.at("requests"), "record requests " + name));
	}
	for (const auto& scenario : client.at("overview_page_failure")) {
		const auto result = actio::overview_page_failure(scenario.at("pages").get<int>(), scenario.at("code").get<std::string>());
		LAPILLI_CHECK(same(nullable(result), scenario.at("result"), scenario.dump()));
	}
}

LAPILLI_TEST("parity: 動き (読み取り → チェックシート → 承認・保留 → cancelled、チェックシート → done)") {
	const auto& scenario = fixture().at("flow");
	auto repository = fresh_repository();
	FakeActio fake(scenario.at("tasks"));
	actio::WorkflowClient workflow(fake.request());
	const auto bindings = bindings_of(scenario.at("bindings"));
	std::vector<std::string> warnings;
	TriageRuntimeOptions options;
	options.repository = &repository;
	options.bindings = [&bindings] { return bindings; };
	options.client.list = [&workflow](const actio::Binding& b, const std::function<void()>& check) { return workflow.list_for_triage(b, check); };
	options.client.cancel = [&workflow](const actio::Binding& b, const TriageCancellation& p, const std::string& m) {
		return workflow.cancel_triaged_task(b, p, m);
	};
	options.client.record = [&workflow](const actio::Binding& b, const TriageTarget& t, const ConfirmationDecision& d,
								const std::function<bool()>& owns) { return workflow.record_confirmation(b, t, d, owns); };
	options.enabled = true;
	const auto now = scenario.at("now").get<std::int64_t>();
	options.now = [now] { return now; };
	options.warn = [&warnings](const std::string& message) { warnings.push_back(message); };
	options.new_id = [] { return shared::random_uuid(); };
	TriageRuntime runtime(std::move(options));

	Json steps = Json::array();
	const auto record = [&steps](const char* op, const Json& result) { steps.push_back({{"op", op}, {"result", result}}); };
	const auto opt_json = [](const std::optional<Json>& value) { return value ? *value : Json(nullptr); };
	record("read_empty", opt_json(runtime.read(std::nullopt)));
	const auto date = runtime.run();
	record("run", nullable(date));
	runtime.wait_scan();
	record("run_again", nullable(runtime.run()));
	record("read", opt_json(runtime.read(std::nullopt)));
	record("read_missing", opt_json(runtime.read(std::string("2026-12-01"))));
	const auto sheet = runtime.checksheet(std::nullopt);
	record("checksheet", opt_json(sheet));
	std::int64_t p1 = 0;
	for (const auto& project : sheet->at("projects")) {
		if (project.at("name") == "P1") p1 = project.at("id").get<std::int64_t>();
	}
	const auto page = runtime.confirmation_page(*date, p1, 0);
	record("page", opt_json(page));
	const auto revision = page->at(0).at("revision").get<std::string>();
	record("submit", Json(*runtime.submit_confirmations(*date, p1,
						 {ConfirmationSelection{"c3", revision, ConfirmationAction::confirmed, ""},
							 ConfirmationSelection{"c3x", revision, ConfirmationAction::problem, "x"}},
						 "web:org-1:user-1")));
	for (const auto& decision : scenario.at("decisions")) {
		std::string id;
		for (const auto& stored : repository.proposals(*date)) {
			if (stored.plan.label == decision.at("label").get<std::string>()) id = stored.plan.id;
		}
		repository.claim_card(id);
		const bool decided = repository.decide(id, decision.at("actor").get<std::string>(), decision.at("decision").get<std::string>());
		record(decision.at("decision") == "approved" ? "decide_approve" : "decide_hold", Json(decided));
	}
	const auto before = fake.requests().size();
	//TS 版は start() から 3 秒でチェックシート、5 秒で棚卸しの見回り (承認の適用) が動く。C++ 版は同じ順に直に呼ぶ
	runtime.process_confirmations();
	runtime.tick();
	runtime.stop();
	const auto all = fake.requests();
	Json scan_requests = Json::array();
	Json applied = Json::array();
	for (std::size_t i = 0; i < all.size(); ++i) (i < before ? scan_requests : applied).push_back(all[i]);
	record("read_after", opt_json(runtime.read(std::nullopt)));
	record("checksheet_after", opt_json(runtime.checksheet(std::nullopt)));
	record("page_after", opt_json(runtime.confirmation_page(*date, p1, 0)));

	Json flow = Json::object();
	flow["bindings"] = scenario.at("bindings");
	flow["tasks"] = scenario.at("tasks");
	flow["now"] = now;
	flow["steps"] = steps;
	flow["decisions"] = scenario.at("decisions");
	flow["applied_requests"] = applied;
	flow["scan_requests"] = scan_requests;
	flow["store_after"] = fake.store();
	flow["warnings"] = warnings;
	Normalizer names;
	auto actual = names.apply(flow);
	//読み取りは 4 本ずつ並べて読むので、要求の順は比べない
	LAPILLI_CHECK(same(sorted_paths(actual.at("scan_requests")), sorted_paths(scenario.at("scan_requests")), "scan requests"));
	actual.erase("scan_requests");
	Json expected = scenario;
	expected.erase("scan_requests");
	for (std::size_t i = 0; i < expected.at("steps").size() && i < actual.at("steps").size(); ++i) {
		LAPILLI_CHECK(same(actual.at("steps").at(i), expected.at("steps").at(i), expected.at("steps").at(i).at("op").get<std::string>()));
	}
	LAPILLI_CHECK(same(actual, expected, "flow"));
}

LAPILLI_TEST("棚卸しの整理案は管制カードになり、答えで閉じ、源で決まったカードも閉じる") {
	const auto& scenario = fixture().at("flow");
	auto repository = fresh_repository();
	auto card_db = memory_db();
	control_cards::ensure_schema(card_db);
	control_cards::ControlCardRepository cards(std::move(card_db));
	FakeActio fake(scenario.at("tasks"));
	actio::WorkflowClient workflow(fake.request());
	const auto bindings = bindings_of(scenario.at("bindings"));
	TriageRuntimeOptions options;
	options.repository = &repository;
	options.bindings = [&bindings] { return bindings; };
	options.client.list = [&workflow](const actio::Binding& b, const std::function<void()>& check) { return workflow.list_for_triage(b, check); };
	options.client.cancel = [&workflow](const actio::Binding& b, const TriageCancellation& p, const std::string& m) {
		return workflow.cancel_triaged_task(b, p, m);
	};
	options.client.record = [&workflow](const actio::Binding& b, const TriageTarget& t, const ConfirmationDecision& d,
								const std::function<bool()>& owns) { return workflow.record_confirmation(b, t, d, owns); };
	options.enabled = true;
	const auto now = scenario.at("now").get<std::int64_t>();
	options.now = [now] { return now; };
	options.new_id = [] { return shared::random_uuid(); };
	options.cards = &cards;
	TriageRuntime runtime(std::move(options));
	runtime.run();
	runtime.wait_scan();
	runtime.reconcile_cards();
	auto open = cards.list_open_by_kind_prefix("actio-triage:");
	LAPILLI_CHECK_EQ(open.size(), std::size_t{2});
	for (const auto& card : open) {
		LAPILLI_CHECK_EQ(card.source_kind, std::string("actio-triage:2026-12-14"));
		LAPILLI_CHECK(!card.owner_user_id);
		LAPILLI_CHECK(card.link == std::optional<std::string>("/v1/admin/taskflow-triage?date=2026-12-14"));
		LAPILLI_CHECK(card.summary.find("件を閉じますか？") != std::string::npos);
	}
	//2 回目の合わせでカードは増えない
	runtime.reconcile_cards();
	LAPILLI_CHECK_EQ(cards.list_open_by_kind_prefix("actio-triage:").size(), std::size_t{2});
	const auto unmet = std::find_if(open.begin(), open.end(), [](const auto& c) { return c.summary.find("自動生成の未達記録") != std::string::npos; });
	const auto duplicate = std::find_if(open.begin(), open.end(), [](const auto& c) { return c.summary.find("重複") != std::string::npos; });
	LAPILLI_CHECK(unmet != open.end() && duplicate != open.end());
	LAPILLI_CHECK(runtime.answer(*unmet, "違う答え", "local-admin") == AnswerOutcome::invalid_option);
	LAPILLI_CHECK(runtime.answer(*unmet, std::string(kTriageApproveOption), "123456789012345678") == AnswerOutcome::decided);
	LAPILLI_CHECK(runtime.answer(*unmet, std::string(kTriageApproveOption), "123456789012345678") == AnswerOutcome::already_decided);
	const auto closed = cards.find(unmet->id);
	LAPILLI_CHECK(closed && closed->state == control_cards::CardState::closed);
	LAPILLI_CHECK(closed->close_reason == std::optional<std::string>("triage_approved"));
	//源 (表) で保留にした整理案のカードは合わせで閉じる
	repository.decide(duplicate->source_key, "web:o:u", "held");
	runtime.reconcile_cards();
	LAPILLI_CHECK(cards.list_open_by_kind_prefix("actio-triage:").empty());
	LAPILLI_CHECK(cards.find(duplicate->id)->close_reason == std::optional<std::string>("triage_held"));
	//承認された整理案を適用する (Discord の利用者 ID の承認者は TS 版と同じ印と指示者)
	runtime.process_approvals();
	bool cancelled = false;
	for (const auto& request : fake.requests()) {
		if (request.at("method") == "PATCH" && request.at("path") == "/api/tasks/c1") {
			cancelled = request.at("actingFor") == "discord:123456789012345678";
		}
	}
	LAPILLI_CHECK(cancelled);
	runtime.stop();
}

LAPILLI_TEST("Discord への知らせは 1 回、結果は整理案ごとに 1 回 (メンションは崩す)") {
	const auto& scenario = fixture().at("flow");
	auto repository = fresh_repository();
	FakeActio fake(scenario.at("tasks"));
	actio::WorkflowClient workflow(fake.request());
	auto bindings = bindings_of(scenario.at("bindings"));
	bindings[0].project = "P1 @everyone";
	std::vector<std::pair<std::string, std::string>> posts;
	TriageRuntimeOptions options;
	options.repository = &repository;
	options.bindings = [&bindings] { return bindings; };
	options.client.list = [&workflow](const actio::Binding& b, const std::function<void()>& check) { return workflow.list_for_triage(b, check); };
	options.client.cancel = [&workflow](const actio::Binding& b, const TriageCancellation& p, const std::string& m) {
		return workflow.cancel_triaged_task(b, p, m);
	};
	options.client.record = [&workflow](const actio::Binding& b, const TriageTarget& t, const ConfirmationDecision& d,
								const std::function<bool()>& owns) { return workflow.record_confirmation(b, t, d, owns); };
	options.enabled = true;
	const auto now = scenario.at("now").get<std::int64_t>();
	options.now = [now] { return now; };
	options.new_id = [] { return shared::random_uuid(); };
	options.post = [&posts](const std::string& channel, const std::string& content) {
		posts.emplace_back(channel, content);
		return true;
	};
	options.channel_id = [] { return std::optional<std::string>("chan-1"); };
	options.web_base = "https://cc.example.com/";
	TriageRuntime runtime(std::move(options));
	runtime.deliver();
	LAPILLI_CHECK(posts.empty());
	runtime.run();
	runtime.wait_scan();
	runtime.deliver();
	runtime.deliver();
	LAPILLI_CHECK_EQ(posts.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(posts[0].first, std::string("chan-1"));
	LAPILLI_CHECK(posts[0].second.find("確認チェックシート <https://cc.example.com/taskflow/confirmations?date=2026-12-14>") != std::string::npos);
	LAPILLI_CHECK(posts[0].second.find("API /v1/admin/taskflow-triage?date=2026-12-14") != std::string::npos);
	LAPILLI_CHECK(posts[0].second.find("@everyone") == std::string::npos);
	for (const auto& stored : repository.proposals("2026-12-14")) {
		repository.claim_card(stored.plan.id);
		repository.decide(stored.plan.id, "123456789012345678", "approved");
	}
	runtime.process_approvals();
	runtime.deliver();
	runtime.deliver();
	LAPILLI_CHECK_EQ(posts.size(), std::size_t{3});
	LAPILLI_CHECK(posts[1].second.find("閉鎖確認") != std::string::npos);
	runtime.stop();
}

LAPILLI_TEST("parity: 案内の文 (confirmationChecksheetNotice)") {
	for (const auto& scenario : fixture().at("notice")) {
		const auto base = opt(scenario, "web_base");
		LAPILLI_CHECK(same(Json(confirmation_checksheet_notice(scenario.at("date").get<std::string>(), base)), scenario.at("result"),
			scenario.dump()));
	}
}

namespace {

//一覧の偽の Actio: プロジェクトごとのページ (文字列は投げる失敗の文)
actio::ActioRequest paged_actio(const Json& pages) {
	return [pages](const actio::Binding& binding, const std::string&, const std::string& path, const std::optional<Json>&) -> Json {
		const auto mark = path.find('?');
		const auto query = lapilli::url::parse_query(mark == std::string::npos ? std::string() : path.substr(mark + 1));
		const auto cursor = lapilli::url::query_get(query, "cursor");
		const std::size_t index = cursor ? shared::require_integer<unsigned long>(*cursor) : 0;
		const auto& list = pages.at(binding.project_id);
		const auto& page = list.at(index);
		if (page.is_string()) throw actio::ActioError(page.get<std::string>());
		return Json{{"tasks", page}, {"nextCursor", index + 1 < list.size() ? Json(std::to_string(index + 1)) : Json(nullptr)}};
	};
}

Json overview_results(const Json& scenario, actio::ActioRequest request, const char* key) {
	const auto bindings = bindings_of(scenario.at("bindings"));
	const auto now = scenario.at("now").get<std::int64_t>();
	actio::WorkflowClient workflow(std::move(request));
	OverviewCache cache([now] { return now; });
	const auto read_bindings = [bindings](const std::optional<actio::BindingScope>&) { return bindings; };
	const auto list = [&workflow](const actio::Binding& b) { return workflow.list_for_overview(b); };
	const auto answer = [&](const std::string& raw) -> Json {
		const auto query = raw.empty() ? std::string() : raw.substr(1);
		const auto parsed = parse_overview_query(query);
		if (!parsed.query) return Json{{"status", 400}, {"body", Json{{"error", parsed.error}}}};
		auto body = read_overview(cache, read_bindings, list, *parsed.query, now / 1000);
		body.erase("generated_at");
		return Json{{"status", 200}, {"body", body}};
	};
	for (const auto& result : scenario.at(key)) answer(result.at("query").get<std::string>());
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	Json out = Json::array();
	for (const auto& result : scenario.at(key)) {
		const auto query = result.at("query").get<std::string>();
		auto actual = answer(query);
		actual["query"] = query;
		out.push_back(std::move(actual));
	}
	cache.stop();
	return out;
}

} // namespace

LAPILLI_TEST("parity: 一覧 (GET /overview の本体。並べ・数え・組織とチームの絞り込み)") {
	const auto& scenario = fixture().at("overview");
	FakeActio fake(scenario.at("tasks"));
	const auto results = overview_results(scenario, fake.request(), "results");
	for (std::size_t i = 0; i < results.size(); ++i) {
		const auto& expected = scenario.at("results").at(i);
		LAPILLI_CHECK(same(results[i].at("status"), expected.at("status"), expected.at("query").get<std::string>()));
		LAPILLI_CHECK(same(results[i].at("body"), expected.at("body"), expected.at("query").get<std::string>()));
	}
}

LAPILLI_TEST("parity: 一覧の失敗と途中までの読み取り (写しを持たない範囲の失敗は refresh_error)") {
	const auto& scenario = fixture().at("overview_failures");
	Json fixture_like = scenario;
	const auto results = overview_results(fixture_like, paged_actio(scenario.at("pages")), "results");
	for (std::size_t i = 0; i < results.size(); ++i) {
		const auto& expected = scenario.at("results").at(i);
		LAPILLI_CHECK(same(results[i].at("status"), expected.at("status"), expected.at("query").get<std::string>()));
		LAPILLI_CHECK(same(results[i].at("body"), expected.at("body"), expected.at("query").get<std::string>()));
	}
}
