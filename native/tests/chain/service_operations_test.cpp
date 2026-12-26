// Domain: service-chain
// サービスの操作を Execute で頼む部品。本物の接続 (同じ PC の経路) の上で、試験の相手 (fake_excubitor.hpp) と動かす。C++ 版だけにある。
#include "chain/service_operations.hpp"
#include "fake_excubitor.hpp"

#include <future>
#include <thread>

using namespace concordia;
using namespace concordia::chain;
using concordia::test::FakeExcubitor;
using excubitor::ServiceAction;
using excubitor::WorkEnd;
using excubitor::WorkResult;
using excubitor::WorkStep;
using lapilli::Json;

namespace {

//Concordia の側。DB は同じファイルの代わりに、控えの部品ごと次の回へ渡す
struct Side {
	std::shared_ptr<OperationLedger> ledger;
	std::unique_ptr<celeritas::Node> node;
	std::string auth = test::kTestAuth;
	int auth_refused = 0;
	std::unique_ptr<ServiceOperations> operations;

	explicit Side(const FakeExcubitor& fake, std::shared_ptr<OperationLedger> kept = {}, ServiceOperationsOptions options = quick())
		: ledger(kept ? std::move(kept) : fresh()), node(test::caller_node(fake)) {
		operations = std::make_unique<ServiceOperations>(std::move(options),
			ServiceOperations::Deps{node->peer({.service = kExcubitorService, .local_name = fake.local_name}), [this] { return auth; }, [this] { ++auth_refused; }, ledger.get(), now_ms, shared::random_uuid, {}});
	}
	~Side() {
		operations->stop();
		node->stop();
	}
	static std::int64_t now_ms() {
		return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	}
	static std::shared_ptr<OperationLedger> fresh() {
		auto db = lapilli::sqlite::Database::open(":memory:", {.create = true});
		ensure_operation_ledger_schema(db);
		auto out = std::make_shared<OperationLedger>(std::move(db), now_ms);
		out->open_run("run-1", "confirm-start", Json::object());
		return out;
	}
	static ServiceOperationsOptions quick() {
		ServiceOperationsOptions out;
		out.tenant = "test-tenant";
		out.project = "concordia";
		out.timing = {.margin_ms = 300, .first_retry_ms = 20, .longest_retry_ms = 100, .give_up_ms = 1000};
		out.accept_ms = 5000;
		out.answer_ms = 5000;
		out.busy_retry_ms = 20;
		out.busy_give_up_ms = 60000;
		return out;
	}
	//走らせた操作。試験が途中で失敗しても、終わりを待ち続けない
	struct Running {
		ServiceOperations& operations;
		std::future<WorkResult> result;
		~Running() {
			if (result.valid()) operations.stop();
		}
		WorkResult get() { return result.get(); }
	};
	Running run(WorkStep order) {
		return {*operations, std::async(std::launch::async, [this, order = std::move(order)] { return operations->operate("run-1", order); })};
	}
};

const WorkStep kStart{"start-develop", "actio-develop", ServiceAction::start, true};

//項目の並びを問わない比べ方 (Json は書いた順を持つ)
bool same(const Json& a, const Json& b) { return nlohmann::json(a) == nlohmann::json(b); }

FakeExcubitor::Plan refuse(std::uint16_t code, bool retryable = false) {
	return {.refuse = celeritas::Refusal{.code = code, .retryable = retryable, .message = "SECRET?", .diagnostics = {}}};
}

} // namespace

LAPILLI_TEST("頼んだ内容が契約どおりで、push の終わりで成功になる") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	const auto order = fake.order(0);
	LAPILLI_CHECK(same(order["ctx"], Json({{"tenant", "test-tenant"}, {"project", "concordia"}, {"chain", "run-1"}, {"call", "1.1"}, {"unitLimit", 16}})));
	LAPILLI_CHECK(same(order["origin"], Json({{"by", "person"}, {"root", "run-1"}, {"run", "run-1"}, {"step", "start-develop"}, {"entry", "confirm"}})));
	LAPILLI_CHECK(same(order["args"], Json({{"code", "actio-develop"}, {"build", "never"}})));
	LAPILLI_CHECK_EQ(order["target"]["pin"]["subject"].get<std::string>(), std::string("service.start"));
	LAPILLI_CHECK_EQ(order["target"]["pin"]["contractVersion"].get<int>(), 2);
	LAPILLI_CHECK_EQ(order["idem"].get<std::string>(), std::string("run-1.start-develop"));
	const auto pin = ana::parse_pin(order["target"]["pin"], "pin");
	LAPILLI_CHECK(pin.has_value());
	LAPILLI_CHECK_EQ(order["inputHash"].get<std::string>(),
		*ana::input_hash({"test-tenant", "concordia", "concordia", "service", "run-1", "start-develop", *pin, order["args"]}));
	for (const char* name : {"check", "spawn", "health-check"}) fake.unit(order, name);
	fake.succeed(order, "started");
	const auto got = result.get();
	LAPILLI_CHECK(got.end == WorkEnd::succeeded);
	LAPILLI_CHECK_EQ(got.outcome, std::string("started"));
	LAPILLI_CHECK(got.running == std::optional<bool>(true));
	const auto kept = side.ledger->latest("run-1", "start-develop");
	LAPILLI_CHECK_EQ((*kept->envelope)["trace"].size(), std::size_t{4});
	//同じ段は二度頼まない
	const auto again = side.operations->operate("run-1", kStart);
	LAPILLI_CHECK(again.end == WorkEnd::succeeded && again.outcome == "started");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
}

LAPILLI_TEST("失敗は、失敗した単位の名前とビルドの出力の末尾で返す") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	const auto order = fake.order(0);
	fake.unit(order, "check");
	fake.unit(order, "build", portus::UnitStatus::failed, "build-failed", "error: missing file");
	fake.unit(order, "spawn", portus::UnitStatus::skipped);
	fake.fail(order);
	const auto got = result.get();
	LAPILLI_CHECK(got.end == WorkEnd::failed);
	LAPILLI_CHECK_EQ(got.reason, std::string("ビルドに失敗しました (build-failed): error: missing file"));
}

LAPILLI_TEST("効果が分からない失敗は unknown") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto result = side.run({"stop-main", "actio", ServiceAction::stop, false});
	const auto order = fake.order(0);
	LAPILLI_CHECK(same(order["args"], Json({{"code", "actio"}})));
	fake.unit(order, "stop-process", portus::UnitStatus::failed, "stop-failed");
	fake.fail(order, portus::UnitEffect::unknown);
	LAPILLI_CHECK(result.get().end == WorkEnd::unknown);

	auto second = side.run({"start-main", "actio", ServiceAction::start, false});
	const auto start = fake.order(1);
	fake.unit(start, "spawn", portus::UnitStatus::failed, "interrupted");
	fake.fail(start, portus::UnitEffect::unknown, "interrupted");
	const auto got = second.get();
	LAPILLI_CHECK(got.end == WorkEnd::unknown);
	LAPILLI_CHECK_EQ(got.reason, std::string("途中で Excubitor が再起動し、結果が分かりません"));
}

LAPILLI_TEST("ほかの操作が動いていれば、終わりを待って新しい kick で頼み直す") {
	FakeExcubitor fake;
	fake.on_execute = [](const Json&, int nth) { return nth < 2 ? refuse(kBusy, true) : FakeExcubitor::Plan{}; };
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	const auto first = fake.order(0);
	const auto third = fake.order(2);
	LAPILLI_CHECK(first["target"]["kick"] != third["target"]["kick"]);
	LAPILLI_CHECK(third["previousKick"] == fake.order(1)["target"]["kick"]);
	LAPILLI_CHECK(third["idem"] == first["idem"] && third["inputHash"] == first["inputHash"]);
	LAPILLI_CHECK_EQ(third["ctx"]["call"].get<std::string>(), std::string("1.3"));
	fake.succeed(third, "unchanged");
	LAPILLI_CHECK_EQ(result.get().outcome, std::string("unchanged"));
}

LAPILLI_TEST("受け付けた後に、何もしないまま終わった物は、新しい idem で頼み直す") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	const auto first = fake.order(0);
	fake.fail(first, portus::UnitEffect::none, "service-busy", true);
	const auto second = fake.order(1);
	LAPILLI_CHECK_EQ(second["idem"].get<std::string>(), std::string("run-1.start-develop.2"));
	LAPILLI_CHECK(!second.contains("previousKick"));
	LAPILLI_CHECK(second["target"]["kick"] != first["target"]["kick"] && second["inputHash"] == first["inputHash"]);
	//途中で再起動しても、続きの番号から数える
	fake.fail(second, portus::UnitEffect::none, "daily-update-active", true);
	const auto third = fake.order(2);
	LAPILLI_CHECK_EQ(third["idem"].get<std::string>(), std::string("run-1.start-develop.3"));
	side.operations->stop();
	LAPILLI_CHECK(result.get().end == WorkEnd::stopped);
	fake.fail(third, portus::UnitEffect::none, "service-busy", true);
	Side again(fake, side.ledger);
	auto resumed = again.run(kStart);
	const auto fourth = fake.order(3);
	LAPILLI_CHECK_EQ(fourth["idem"].get<std::string>(), std::string("run-1.start-develop.4"));
	fake.fail(fourth, portus::UnitEffect::none, "supervisor-outdated");
	const auto got = resumed.get();
	LAPILLI_CHECK(got.end == WorkEnd::not_started);
	LAPILLI_CHECK_EQ(got.reason, std::string("Excubitor の監督役の版が古く、この操作を受けません"));
}

LAPILLI_TEST("始める前に分かった失敗でも、サービスの側が悪いときは失敗のまま") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	const auto order = fake.order(0);
	fake.unit(order, "check", portus::UnitStatus::failed, "env-missing");
	fake.fail(order, portus::UnitEffect::none, "env-missing");
	const auto got = result.get();
	LAPILLI_CHECK(got.end == WorkEnd::failed);
	LAPILLI_CHECK_EQ(got.reason, std::string("登録の確かめに失敗しました (env-missing)"));
}

LAPILLI_TEST("混雑が続けば、始まっていないと答える") {
	FakeExcubitor fake;
	fake.on_execute = [](const Json&, int) { return refuse(kBusy, true); };
	fake.open();
	auto options = Side::quick();
	options.busy_give_up_ms = 100;
	Side side(fake, {}, options);
	const auto got = side.run(kStart).get();
	LAPILLI_CHECK(got.end == WorkEnd::not_started);
	LAPILLI_CHECK_EQ(got.reason, std::string("同じサービスのほかの操作か、毎日の更新が動いています"));
}

LAPILLI_TEST("途中で接続が切れても、続きを受け取り直し、二度は頼まない") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	const auto order = fake.order(0);
	fake.unit(order, "check");
	fake.cut();
	fake.unit(order, "spawn");
	fake.wait_for_reads(1);
	fake.succeed(order, "started");
	LAPILLI_CHECK(result.get().end == WorkEnd::succeeded);
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
}

LAPILLI_TEST("答えの無い Execute を送り直さず、ReadChain で確かめる") {
	FakeExcubitor fake;
	fake.on_execute = [](const Json&, int) { return FakeExcubitor::Plan{.refuse = {}, .silent = true}; };
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	const auto order = fake.order(0);
	fake.wait_for_reads(1);
	fake.succeed(order, "started");
	LAPILLI_CHECK(result.get().end == WorkEnd::succeeded);
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
}

LAPILLI_TEST("受け付けられていないと分かるのは、受け付ける期限が過ぎてから") {
	FakeExcubitor fake;
	fake.on_execute = [](const Json&, int) { return FakeExcubitor::Plan{.refuse = {}, .silent = false, .lose = true}; };
	fake.open();
	auto options = Side::quick();
	options.accept_ms = 1200;
	Side side(fake, {}, options);
	const auto got = side.run(kStart).get();
	LAPILLI_CHECK(got.end == WorkEnd::not_started);
	const auto kept = side.ledger->latest("run-1", "start-develop");
	LAPILLI_CHECK(Side::now_ms() >= kept->accept_by);
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
	LAPILLI_CHECK(fake.reads() >= 2);
}

LAPILLI_TEST("Concordia が途中で再起動しても、結果が届く") {
	FakeExcubitor fake;
	fake.open();
	std::shared_ptr<OperationLedger> kept;
	Json order;
	{
		Side side(fake);
		kept = side.ledger;
		auto result = side.run(kStart);
		order = fake.order(0);
		fake.unit(order, "check");
		side.operations->stop();
		LAPILLI_CHECK(result.get().end == WorkEnd::stopped);
		LAPILLI_CHECK(side.operations->operate("run-1", kStart).end == WorkEnd::stopped);
	}
	LAPILLI_CHECK(!kept->latest("run-1", "start-develop")->result);
	fake.unit(order, "spawn");
	fake.succeed(order, "started");
	Side again(fake, kept);
	const auto got = again.run(kStart).get();
	LAPILLI_CHECK(got.end == WorkEnd::succeeded);
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
	LAPILLI_CHECK_EQ(fake.reads(), 1);
}

LAPILLI_TEST("控えただけで届いていなかった頼みは、再起動の後に頼み直す") {
	FakeExcubitor fake;
	std::shared_ptr<OperationLedger> kept;
	{
		FakeExcubitor other;	//宣言だけ答えて、受け取った頼みを失う
		other.on_execute = [](const Json&, int) { return FakeExcubitor::Plan{.refuse = {}, .silent = false, .lose = true}; };
		other.open();
		auto options = Side::quick();
		options.accept_ms = 300;
		Side side(other, {}, options);
		kept = side.ledger;
		auto result = side.run(kStart);
		other.order(0);
		side.operations->stop();
		LAPILLI_CHECK(result.get().end == WorkEnd::stopped);
	}
	fake.open();
	Side again(fake, kept);
	auto result = again.run(kStart);
	const auto order = fake.order(0);
	LAPILLI_CHECK(order.contains("previousKick"));
	LAPILLI_CHECK_EQ(order["ctx"]["call"].get<std::string>(), std::string("1.2"));
	fake.succeed(order, "started");
	LAPILLI_CHECK(result.get().end == WorkEnd::succeeded);
}

LAPILLI_TEST("宣言が変わっていたら、読み直して一度だけ頼み直す") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto first = side.run({"stop-main", "actio", ServiceAction::stop, false});
	fake.succeed(fake.order(0), "stopped", false);
	LAPILLI_CHECK(first.get().running == std::optional<bool>(false));
	fake.declare(test::excubitor_catalog(2));
	auto second = side.run(kStart);
	const auto order = fake.order(2);
	LAPILLI_CHECK_EQ(order["target"]["pin"]["revision"].get<int>(), 2);
	fake.succeed(order, "started");
	LAPILLI_CHECK(second.get().end == WorkEnd::succeeded);
}

LAPILLI_TEST("許されない操作と登録の無いサービスは、始まっていないと答え、相手の文を載せない") {
	FakeExcubitor fake;
	fake.on_execute = [](const Json&, int nth) { return refuse(nth == 0 ? kForbidden : std::uint16_t{0x030f}); };
	fake.open();
	Side side(fake);
	auto got = side.run(kStart).get();
	LAPILLI_CHECK(got.end == WorkEnd::not_started);
	LAPILLI_CHECK_EQ(got.reason, std::string("Excubitor がこの操作を Concordia に許していません"));
	got = side.run({"stop-main", "nothing", ServiceAction::stop, false}).get();
	LAPILLI_CHECK_EQ(got.reason, std::string("このサービスは Excubitor に登録されていないか、無効です"));
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{2});
}

LAPILLI_TEST("相手が居ない、鍵を認めない、資格が無いときは、何も頼まずに終わる") {
	auto options = Side::quick();
	options.accept_ms = 200;
	{
		FakeExcubitor fake;
		Side side(fake, {}, options);
		const auto got = side.run(kStart).get();
		LAPILLI_CHECK(got.end == WorkEnd::not_started);
		LAPILLI_CHECK_EQ(got.reason, std::string("Excubitor につながりません"));
		LAPILLI_CHECK(!side.operations->pending().at(0).touched);
	}
	{
		FakeExcubitor fake;
		fake.open();
		fake.caller_key = test::new_key();	//登録していない鍵
		Side side(fake, {}, options);
		LAPILLI_CHECK_EQ(side.run(kStart).get().reason, std::string("Excubitor につながりません"));
	}
	{
		FakeExcubitor fake;
		fake.open();
		Side side(fake, {}, options);
		side.auth = "wrong";
		LAPILLI_CHECK_EQ(side.run(kStart).get().reason, std::string("Excubitor が Concordia の資格を認めませんでした"));
		LAPILLI_CHECK_EQ(side.auth_refused, 1);
		side.auth.clear();
		LAPILLI_CHECK_EQ(side.run(kStart).get().reason, std::string("Concordia の資格を Cernere から受け取れません"));
	}
}

LAPILLI_TEST("仕事の種類で始まり方が決まり、控えの無い仕事と知らない種類は頼まない") {
	const auto start = [](const char* kind) {
		const auto found = start_of(kind, "r");
		return found ? found->by + ":" + found->entry : std::string("-");
	};
	LAPILLI_CHECK_EQ(start(excubitor::kConfirmOkWork), std::string("person:confirm"));
	LAPILLI_CHECK_EQ(start(excubitor::kExRunWork), std::string("person:ex-run"));
	LAPILLI_CHECK_EQ(start(excubitor::kExRebootWork), std::string("person:ex-reboot"));
	LAPILLI_CHECK_EQ(start(excubitor::kCheckoutDeployWork), std::string("service:checkout-deploy"));
	LAPILLI_CHECK_EQ(start("other"), std::string("-"));
	FakeExcubitor fake;
	Side side(fake);
	LAPILLI_CHECK(side.operations->operate("no-such-work", kStart).end == WorkEnd::not_started);
	const auto other = side.operations->open("other", Json::object());
	LAPILLI_CHECK(side.operations->operate(other, kStart).end == WorkEnd::not_started);
	side.operations->close(other);
	LAPILLI_CHECK_EQ(side.operations->pending().size(), std::size_t{1});
}

LAPILLI_TEST("頼んだ物と違う結果は、成功と読まない") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto result = side.run(kStart);
	fake.succeed(fake.order(0), "started", true, "someone-else");
	LAPILLI_CHECK(result.get().end == WorkEnd::unknown);
}
