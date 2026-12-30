// Domain: ana-engine
// 画面で作ったワークフローの版: 追記だけ・名前の予約・動かす版の固定・再起動の後の戻し。
#include "ana/surface_bench.hpp"

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;

namespace {

//作る → 人が確かめる。戻されたら作り直す (2 回まで)
Json body(const std::string& summary = "人が確かめる") {
	const Json decision = {{"role", "reviewer"}, {"command", "進めてよい"}, {"reason", "人が確かめてから進める"}, {"expiresMs", 86400000}};
	return {{"inputs", {{"build", {{"type", "id"}, {"required", true}}}}}, {"initial", "review"},
		{"states", Json::array({{{"id", "review"}, {"summary", summary}, {"decision", decision}, {"maxVisits", 2}, {"result", {{"approved", "last"}, {"denied", "stopped"}, {"expired", "stopped"}}}},
			{{"id", "last"}, {"summary", "もう一度確かめる"}, {"decision", decision}, {"maxVisits", 2}, {"result", {{"approved", "done"}, {"denied", "review"}, {"expired", "stopped"}}}},
			{{"id", "done"}, {"summary", "終わった"}, {"end", "completed"}}, {{"id", "stopped"}, {"summary", "止めた"}, {"end", "cancelled"}}})},
		{"criteria", Json::array()}};
}
workflows::Draft draft(const std::string& title = "公開の確認") { return {"p1", {}, 0, "release", title, body()}; }
std::int64_t clock_now = 1798600000000;
void open_p1(surface::Config& config, surface::RuntimeDeps& deps) {
	config.workflow_projects = {"p1"};
	config.workflow_schedules = true;
	deps.now = [] { return clock_now; };
}

struct BookBench {
	SurfaceBench bench{open_p1};
	workflows::Book& book = *bench.runtime->workflows();

	std::expected<Started, StartFailure> start(const std::string& uid, const std::string& digest, const std::string& key = "s1") {
		StartRequest request;
		request.project = "p1";
		request.flow = uid;
		request.flow_digest = digest;
		request.start_key = key;
		request.person = {"owner-1", true};
		request.title = "b7";
		request.inputs = {{"build", "b7"}};
		return bench.runtime->engine().start(request);
	}
};
template <class T>
std::string code(const workflows::Booked<T>& result) { return result ? std::string() : result.error().code; }

} // namespace

LAPILLI_TEST("versions are only added") {
	BookBench b;
	const auto first = b.book.save(draft(), "owner-1").value();
	LAPILLI_CHECK(first.uid.starts_with("wf-"));
	LAPILLI_CHECK_EQ(first.rev, std::int64_t{1});
	auto next = draft();
	next.uid = first.uid;
	next.base_rev = 1;
	next.body = body("別の人が確かめる");
	const auto second = b.book.save(next, "owner-1").value();
	LAPILLI_CHECK_EQ(second.rev, std::int64_t{2});
	LAPILLI_CHECK(second.digest != first.digest);
	LAPILLI_CHECK_EQ(b.book.version(first.uid, 1)->digest, first.digest);	//前の版は変わらない
	LAPILLI_CHECK_EQ(b.book.versions(first.uid).size(), std::size_t{2});
	LAPILLI_CHECK_EQ(code(b.book.save(next, "owner-1")), std::string("conflict"));	//元にした版が古い
	next.project = "p2";
	next.base_rev = 2;
	LAPILLI_CHECK_EQ(code(b.book.save(next, "owner-1")), std::string("not-found"));	//別のプロジェクトへ移せない
}

LAPILLI_TEST("names are reserved, also the old ones") {
	BookBench b;
	const auto first = b.book.save(draft("Check"), "owner-1").value();
	LAPILLI_CHECK_EQ(code(b.book.save(draft(" check "), "owner-1")), std::string("name-taken"));
	auto renamed = draft("new name");
	renamed.uid = first.uid;
	renamed.base_rev = 1;
	LAPILLI_CHECK(b.book.save(renamed, "owner-1").has_value());
	LAPILLI_CHECK_EQ(code(b.book.save(draft("Check"), "owner-1")), std::string("name-taken"));
	auto elsewhere = draft("Check");
	elsewhere.group = "other";
	LAPILLI_CHECK(b.book.save(elsewhere, "owner-1").has_value());
	LAPILLI_CHECK_EQ(b.book.entries().size(), std::size_t{2});
	for (const char* bad : {"", "  ", "a/b", "a\nb"}) LAPILLI_CHECK_EQ(code(b.book.save(draft(bad), "owner-1")), std::string("invalid"));
}

LAPILLI_TEST("the screen cannot choose how it starts or what it is") {
	BookBench b;
	for (const char* key : {"start", "flow", "rev", "summary", "publication", "x"}) {
		auto bad = draft();
		bad.body[key] = Json::object();
		LAPILLI_CHECK_EQ(code(b.book.save(bad, "owner-1")), std::string("invalid"));
	}
	const auto flow = workflows::Book::compile(draft(), "wf-1", 3).value();
	LAPILLI_CHECK(flow.by_person && !flow.by_schedule && flow.on.empty());
	LAPILLI_CHECK_EQ(flow.rev, std::int64_t{3});
}

LAPILLI_TEST("only the chosen version starts") {
	BookBench b;
	const auto first = b.book.save(draft(), "owner-1").value();
	LAPILLI_CHECK_EQ(b.start(first.uid, first.digest).error().code, std::string("unknown-flow"));	//保存しただけでは動かない
	LAPILLI_CHECK_EQ(code(b.book.activate(first.uid, 1, std::string(64, 'a'), "owner-1")), std::string("conflict"));
	LAPILLI_CHECK_EQ(code(b.book.activate(first.uid, 2, first.digest, "owner-1")), std::string("not-found"));
	LAPILLI_CHECK_EQ(b.book.activate(first.uid, 1, first.digest, "owner-1")->active, std::int64_t{1});
	const auto run = b.start(first.uid, first.digest).value().run;
	LAPILLI_CHECK_EQ(run.state, std::string("review"));

	auto next = draft();
	next.uid = first.uid;
	next.base_rev = 1;
	next.body = body("別の人が確かめる");
	const auto second = b.book.save(next, "owner-1").value();
	LAPILLI_CHECK(b.start(first.uid, first.digest, "s2").has_value());	//新しい版を保存しても、動かす版は変わらない
	LAPILLI_CHECK(b.book.activate(first.uid, 2, second.digest, "owner-1").has_value());
	LAPILLI_CHECK_EQ(b.start(first.uid, first.digest, "s3").error().code, std::string("conflict"));	//前の版を確かめた人には始めさせない
	LAPILLI_CHECK_EQ(b.start(first.uid, second.digest, "s1").error().code, std::string("conflict"));	//同じ鍵を別の版に使い回さない
	LAPILLI_CHECK_EQ(b.bench.run(run.id).flow_rev, std::int64_t{1});	//進行中の run は前の版のまま

	LAPILLI_CHECK_EQ(b.book.stop(first.uid, "owner-1")->active, std::int64_t{0});
	LAPILLI_CHECK_EQ(b.start(first.uid, second.digest, "s4").error().code, std::string("unknown-flow"));
	for (int i = 0; i < 2; ++i) {	//止めた後も、進行中の run には答えられて、終わりまで進む
		std::vector<Decision> open;
		b.bench.runtime->read([&](LedgerTx& tx) { open = ledger::open_decisions(tx); });
		const auto mine = std::ranges::find(open, run.id, &Decision::run);
		LAPILLI_CHECK(mine != open.end());
		LAPILLI_CHECK(b.bench.runtime->engine().answer({mine->id, mine->rev, DecisionChoice::allow, {"owner-1", true}, {}}).outcome == AnswerOutcome::allowed);
	}
	LAPILLI_CHECK(b.bench.run(run.id).status == RunStatus::completed);
}

LAPILLI_TEST("a version that does not fit is kept but not run") {
	BookBench b;
	auto unknown = draft();
	unknown.body["states"][0]["ask"] = "nobody.answers.this";
	LAPILLI_CHECK_EQ(code(b.book.save(unknown, "owner-1")), std::string("invalid"));	//部品の版を書かない定義は受けない
	unknown.body["states"][0]["version"] = "1.0.0";
	const auto saved = b.book.save(unknown, "owner-1").value();
	const auto refused = b.book.activate(saved.uid, 1, saved.digest, "owner-1");
	LAPILLI_CHECK_EQ(code(refused), std::string("unready"));
	LAPILLI_CHECK(!refused.error().errors.empty());
	LAPILLI_CHECK_EQ(b.book.find(saved.uid)->active, std::int64_t{0});
}

LAPILLI_TEST("a workflow starts by itself, one at a time") {
	constexpr std::int64_t kHour = 3600000;
	BookBench b;
	auto timed = draft();
	timed.body["every"] = {{"ms", kHour}, {"inputs", Json::object()}};
	const auto missing = b.book.save(timed, "owner-1").value();
	LAPILLI_CHECK_EQ(code(b.book.activate(missing.uid, 1, missing.digest, "owner-1")), std::string("unready"));	//周期のときの入力も、型と必須を見る
	timed = draft("周期の確認");
	timed.body["every"] = {{"ms", 1000}, {"inputs", {{"build", "b7"}}}};
	LAPILLI_CHECK_EQ(code(b.book.save(timed, "owner-1")), std::string("invalid"));	//1 分より短くはできない
	timed.body["every"]["ms"] = kHour;
	const auto saved = b.book.save(timed, "owner-1").value();
	LAPILLI_CHECK_EQ(b.book.activate(saved.uid, 1, saved.digest, "owner-1")->next_at, clock_now + kHour);
	const auto runs = [&b] {
		std::vector<Run> out;
		b.bench.runtime->read([&out](LedgerTx& tx) { out = ledger::recent_runs(tx, 50); });
		return out;
	};
	b.bench.runtime->tick();
	LAPILLI_CHECK(runs().empty());
	clock_now += kHour;
	b.bench.runtime->tick();
	b.bench.runtime->tick();
	LAPILLI_CHECK_EQ(runs().size(), std::size_t{1});
	const auto first = runs().front();
	LAPILLI_CHECK_EQ(first.started_by, std::string("schedule"));
	LAPILLI_CHECK(first.requester.empty());

	clock_now += kHour;	//人の答えを待っている間は、次を始めない
	b.bench.runtime->tick();
	LAPILLI_CHECK_EQ(runs().size(), std::size_t{1});
	LAPILLI_CHECK(!b.book.find(saved.uid)->schedule_note.empty());
	LAPILLI_CHECK(b.bench.runtime->engine().cancel(first.id, {"owner-1", true}, "requested").has_value());

	clock_now += 10 * kHour + 5;	//止まっていた間の回は、まとめて出し直さない
	b.bench.runtime->tick();
	b.bench.runtime->tick();
	LAPILLI_CHECK_EQ(runs().size(), std::size_t{2});
	LAPILLI_CHECK(b.book.find(saved.uid)->schedule_note.empty());
	LAPILLI_CHECK(b.book.find(saved.uid)->next_at > clock_now && b.book.find(saved.uid)->next_at <= clock_now + kHour);

	LAPILLI_CHECK_EQ(b.book.stop(saved.uid, "owner-1")->next_at, std::int64_t{0});
	clock_now += 3 * kHour;
	b.bench.runtime->tick();
	LAPILLI_CHECK_EQ(runs().size(), std::size_t{2});
}

LAPILLI_TEST("the schedule is closed unless the config opens it") {
	SurfaceBench bench([](surface::Config& config, surface::RuntimeDeps&) { config.workflow_projects = {"p1"}; });
	auto timed = draft();
	timed.body["every"] = {{"ms", 3600000}, {"inputs", {{"build", "b7"}}}};
	const auto saved = bench.runtime->workflows()->save(timed, "owner-1").value();
	LAPILLI_CHECK_EQ(code(bench.runtime->workflows()->activate(saved.uid, 1, saved.digest, "owner-1")), std::string("unready"));
}

LAPILLI_TEST("the chosen version is back after a restart") {
	TempDir dir;
	std::string uid;
	std::string stopped;
	std::string digest;
	const auto boot = [&dir] {
		auto config = surface_config(dir.file("ana.db"));
		config.workflow_projects = {"p1"};
		auto runtime = std::make_unique<surface::Runtime>(std::move(config), surface::RuntimeDeps{});
		runtime->take_over();
		return runtime;
	};
	const auto has = [](surface::Runtime& runtime, const std::string& flow) { return std::ranges::contains(runtime.engine().flows(), flow, &FlowDefinition::flow); };
	{
		const auto runtime = boot();
		auto& book = *runtime->workflows();
		const auto kept = book.save(draft(), "owner-1").value();
		const auto other = book.save(draft("別の確認"), "owner-1").value();
		uid = kept.uid;
		digest = kept.digest;
		stopped = other.uid;
		LAPILLI_CHECK(book.activate(uid, 1, kept.digest, "owner-1").has_value());
		LAPILLI_CHECK(book.activate(stopped, 1, other.digest, "owner-1").has_value());
		LAPILLI_CHECK(book.stop(stopped, "owner-1").has_value());
	}
	const auto runtime = boot();
	LAPILLI_CHECK(has(*runtime, uid));
	LAPILLI_CHECK(!has(*runtime, stopped));
	LAPILLI_CHECK_EQ(runtime->workflows()->find(uid)->active_digest, digest);
}
