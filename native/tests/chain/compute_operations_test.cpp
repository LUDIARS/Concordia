// Domain: service-chain
// AWS・Colab・Revisor のビルドを Excubitor のチェーンとして頼む部品。本物の接続の上で、試験の相手 (fake_chains.hpp) と動かす。C++ 版だけにある。
#include "chain/compute_operations.hpp"
#include "fake_chains.hpp"

#include <lapilli/crypto.hpp>
#include <portus/cbor.hpp>

#include <atomic>
#include <future>

using namespace concordia;
using namespace concordia::chain;
using excubitor::ComputeError;
using excubitor::ComputeKind;
using excubitor::ComputeSettled;
using lapilli::Json;
using End = ComputeSettled::End;

namespace {

std::int64_t now_ms() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
std::shared_ptr<OperationLedger> new_ledger() {
	auto db = lapilli::sqlite::Database::open(":memory:", {.create = true});
	ensure_operation_ledger_schema(db);
	return std::make_shared<OperationLedger>(std::move(db), now_ms);
}
ComputeOperationsOptions quick() {
	ComputeOperationsOptions out;
	out.timing = {.margin_ms = 300, .first_retry_ms = 20, .longest_retry_ms = 100, .give_up_ms = 1000};
	out.accept_ms = 5000;
	out.again_ms = 20;
	return out;
}
//CBOR の map は、決まった key の順で届く
bool same(const Json& left, const Json& right) { return portus::cbor_encode(to_portus(left)).bytes == portus::cbor_encode(to_portus(right)).bytes; }
celeritas::Refusal refusal(std::uint16_t code, const std::string& reason = {}, bool retryable = false) {
	celeritas::Refusal out{.code = code, .retryable = retryable};
	if (!reason.empty()) out.diagnostics = portus::cbor_encode(portus::Json::array({portus::Json::object({{"code", reason}})})).bytes.value();
	return out;
}

class FakeExcubitor final : public test::FakeChains {
public:
	FakeExcubitor()
		: FakeChains({.service = kExcubitorService,
			  .version = kComputeVersion,
			  .errors = {.version_unsupported = 0x0d01, .unauthenticated = 0x0d02, .busy = 0x0d05, .unavailable = 0x0d06},
			  .entrances = {row(kAwsJobSubmit, "aws-job-submit"), row(kColabJobSubmit, "colab-peer-job"), row(kColabJobRead, "colab-peer-job-read"),
				  row(kColabJobCancel, "colab-peer-job-cancel"), row(kColabJobCollect, "colab-peer-job-collect"), row(kBuildDispatch, "revisor-build")}}) {}
	//一度だけ答える操作を足す。open の前に呼ぶ
	void answers(std::uint16_t number, std::function<Json(const Json& params)> answer) {
		single.push_back({.number = number, .contract_versions = {kComputeVersion}, .errors = {0x0d01, 0x0d02, 0x0d05, 0x0d06},
			.handle = [answer = std::move(answer)](celeritas::Request&& request, celeritas::Reply reply) {
				const auto body = answer(from_portus(request.params));
				if (body.contains("refuse")) return (void)reply.refuse(refusal(0x0d07, body["refuse"].get<std::string>()));
				(void)reply.finish(portus::cbor_encode(to_portus(body)).bytes.value());
			}});
	}

private:
	static Entrance row(const ComputeOperation& operation, const char* name) { return {operation.number, name, operation.timeout_ms}; }
};

struct Side {
	std::shared_ptr<OperationLedger> ledger;
	std::unique_ptr<celeritas::Node> node;
	celeritas::Peer peer;
	std::mutex mutex;
	std::condition_variable changed;
	std::vector<ComputeSettled> told;
	std::unique_ptr<ComputeOperations> operations;

	explicit Side(const FakeExcubitor& fake, std::shared_ptr<OperationLedger> kept = {}, ComputeOperationsOptions options = quick())
		: ledger(kept ? std::move(kept) : new_ledger()), node(test::caller_node(fake)), peer(node->peer({.service = kExcubitorService, .local_name = fake.local_name})) {
		ComputeOperations::Deps deps{.peer = peer};
		deps.service_auth = [] { return std::string("test-service-credential"); };
		deps.auth_refused = [] {};
		deps.single = [this](std::uint16_t operation, const Json& params, std::chrono::milliseconds wait) {
			return peer.call({.operation = operation, .contract_version = kComputeVersion, .service_auth = "test-service-credential", .subject_auth = {},
								 .params = portus::cbor_encode(to_portus(params)).bytes.value()},
				wait);
		};
		deps.ledger = ledger.get();
		deps.now_ms = now_ms;
		deps.new_id = shared::random_uuid;
		deps.settled = [this](const ComputeSettled& settled) {
			{
				const std::lock_guard lock(mutex);
				told.push_back(settled);
			}
			changed.notify_all();
		};
		operations = std::make_unique<ComputeOperations>(options, std::move(deps));
	}
	~Side() {
		operations->stop();
		node->stop();
	}
	ComputeSettled settled(std::size_t index = 0) {
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(changed.wait_for(lock, std::chrono::seconds(60), [&] { return told.size() > index; }));
		return told[index];
	}
	std::size_t settled_count() {
		const std::lock_guard lock(mutex);
		return told.size();
	}
	//別の糸で頼む。返すのは、受け付けの結果か、"理由 retryable unknown" の文
	struct Running {
		ComputeOperations& operations;
		std::future<std::string> result;
		~Running() {
			if (result.valid()) operations.stop();
		}
		std::string get() { return result.get(); }
	};
	Running run(std::function<std::string(ComputeOperations&)> work) {
		return {*operations, std::async(std::launch::async, [this, work = std::move(work)] { return words(work); })};
	}
	std::string words(const std::function<std::string(ComputeOperations&)>& work) {
		try {
			return work(*operations);
		} catch (const ComputeError& error) {
			return error.reason() + (error.retryable() ? " retryable" : "") + (error.unknown() ? " unknown" : "");
		}
	}
};

const Json kAwsJob{{"target_id", "main"}, {"runner", "tests"}, {"job_id", "job-1"}, {"deadline", "2027-01-01T00:00:00Z"}};
const Json kReserved{{"operationId", "op-1"}, {"deadline", "2027-01-01T00:00:00Z"}};
const Json kColabJob{{"idempotencyKey", "key-1"}, {"ownerId", "owner"}, {"programId", "program"}, {"ownerStart", true}, {"gpu", "T4"}, {"deadlineAt", 1800000000000}};

auto aws(Json job = kAwsJob) {
	return [job = std::move(job)](ComputeOperations& operations) { return operations.submit_aws(job)["operationId"].get<std::string>(); };
}
auto colab() {
	return [](ComputeOperations& operations) { return operations.submit_colab("site-a", kColabJob)["id"].get<std::string>(); };
}
auto build() {
	return [](ComputeOperations& operations) {
		operations.dispatch_build("request-1");
		return std::string("dispatched");
	};
}

} // namespace

LAPILLI_TEST("chain compute: the numbers are the ones Excubitor listens on") {
	LAPILLI_CHECK_EQ(kFileRead, 0x0d05);
	LAPILLI_CHECK_EQ(kAwsJobSubmit.number, 0x0d08);
	LAPILLI_CHECK_EQ(kAwsJobRead, 0x0d09);
	LAPILLI_CHECK_EQ(kAwsJobCancel, 0x0d0a);
	LAPILLI_CHECK_EQ(kAwsTargetList, 0x0d0b);
	LAPILLI_CHECK_EQ(kColabJobSubmit.number, 0x0d0c);
	LAPILLI_CHECK_EQ(kColabJobRead.number, 0x0d0d);
	LAPILLI_CHECK_EQ(kColabJobCancel.number, 0x0d0e);
	LAPILLI_CHECK_EQ(kColabJobCollect.number, 0x0d0f);
	LAPILLI_CHECK_EQ(kBuildDispatch.number, 0x0d10);
}

LAPILLI_TEST("chain compute: an AWS job answers when it is reserved, and the launch is told once") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto asking = side.run(aws());
	const auto order = fake.order(0);
	LAPILLI_CHECK_EQ(order.operation, kAwsJobSubmit.number);
	LAPILLI_CHECK(same(order.params["job"], kAwsJob));
	fake.unit(order, "reserve", kReserved);
	LAPILLI_CHECK_EQ(asking.get(), "op-1");
	//同じ仕事をもう一度押しても、二つ目は頼まない
	LAPILLI_CHECK_EQ(side.words(aws()), "op-1");
	auto other = kAwsJob;
	other["runner"] = "bench";
	LAPILLI_CHECK_EQ(side.words(aws(other)), excubitor::kComputeOtherWork);
	LAPILLI_CHECK_EQ(side.settled_count(), std::size_t{0});
	fake.succeed(order, Json{{"operation_id", "op-1"}, {"status", "running"}});
	const auto settled = side.settled();
	LAPILLI_CHECK(settled.kind == ComputeKind::aws_job && settled.end == End::succeeded);
	LAPILLI_CHECK_EQ(settled.key, "job-1");
	LAPILLI_CHECK_EQ(settled.data["status"].get<std::string>(), "running");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
	LAPILLI_CHECK(side.ledger->open_runs().empty());
}

LAPILLI_TEST("chain compute: a job that was not taken is told to the caller alone, with Excubitor's word") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto busy = side.run(aws());
	fake.fail(fake.order(0), "reserve", "target-busy", portus::UnitEffect::none, true);
	LAPILLI_CHECK_EQ(busy.get(), "target-busy retryable");
	//拠点に届いたかが分からない
	auto lost = side.run(colab());
	fake.fail(fake.order(1), "accept", "site-unverified", portus::UnitEffect::unknown, true);
	LAPILLI_CHECK_EQ(lost.get(), "site-unverified retryable unknown");
	LAPILLI_CHECK_EQ(side.settled_count(), std::size_t{0});
	LAPILLI_CHECK(side.ledger->open_runs().empty());
}

LAPILLI_TEST("chain compute: a refusal starts nothing and keeps its word") {
	celeritas::Refusal next;
	FakeExcubitor fake;
	fake.check = [&next](const Json&) { return next; };
	fake.open();
	Side side(fake);
	next = refusal(0x0d07, "launch_disabled");
	LAPILLI_CHECK_EQ(side.words(aws()), "launch_disabled");
	next = refusal(0x0d04);
	LAPILLI_CHECK_EQ(side.words(aws()), excubitor::kComputeForbidden);
	next = refusal(0x0d05, {}, true);
	LAPILLI_CHECK_EQ(side.words(build()), "busy retryable");
	LAPILLI_CHECK_EQ(side.words(aws(Json{{"runner", "no id"}})), excubitor::kComputeInvalid);
	//頼んだ人が待ち始めるより先に断られても、知らせるのは頼んだ人にだけ
	next = refusal(0x0d07, "launch_disabled");
	for (int i = 0; i < 200; ++i) LAPILLI_CHECK_EQ(side.words(aws()), "launch_disabled");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{0});
	LAPILLI_CHECK_EQ(side.settled_count(), std::size_t{0});
}

LAPILLI_TEST("chain compute: an unclear launch is not called a failure, a stopped job is not either") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto asking = side.run(aws());
	fake.unit(fake.order(0), "reserve", kReserved);
	LAPILLI_CHECK_EQ(asking.get(), "op-1");
	fake.fail(fake.order(0), "launch", "answer-lost", portus::UnitEffect::unknown);
	LAPILLI_CHECK(side.settled(0).end == End::unknown);
	LAPILLI_CHECK_EQ(side.settled(0).reason, "answer-lost");
	auto again = side.run(aws());
	fake.unit(fake.order(1), "reserve", kReserved);
	LAPILLI_CHECK_EQ(again.get(), "op-1");
	fake.fail(fake.order(1), "launch", "launch-rejected");
	LAPILLI_CHECK(side.settled(1).end == End::failed);
	LAPILLI_CHECK_EQ(side.settled(1).reason, "launch-rejected");
}

LAPILLI_TEST("chain compute: after Excubitor restarted, the same job is asked for on a new chain") {
	FakeExcubitor fake;
	fake.open();
	Side side(fake);
	auto asking = side.run(colab());
	const auto first = fake.order(0);
	fake.unit(first, "accept", Json{{"id", "colab-1"}, {"deadlineAt", 1800000000000}});
	LAPILLI_CHECK_EQ(asking.get(), "colab-1");
	fake.close();
	fake.open();	//残っていたチェーンは interrupted で終わる
	const auto second = fake.order(1);
	LAPILLI_CHECK(second.key.call != first.key.call);
	LAPILLI_CHECK(same(second.params["job"], kColabJob) && second.params["site"] == Json("site-a"));
	fake.unit(second, "accept", Json{{"id", "colab-1"}, {"deadlineAt", 1800000000000}});
	fake.succeed(second, Json{{"id", "colab-1"}, {"outcome", "succeeded"}});
	const auto settled = side.settled();
	LAPILLI_CHECK(settled.end == End::succeeded);
	LAPILLI_CHECK_EQ(settled.site, "site-a");
	LAPILLI_CHECK_EQ(side.settled_count(), std::size_t{1});
}

LAPILLI_TEST("chain compute: once it was taken, a refusal to a new chain is unclear, not a failure") {
	std::atomic<bool> closed = false;
	FakeExcubitor fake;
	fake.check = [&closed](const Json&) { return closed ? std::optional(refusal(0x0d07, "launch_disabled")) : std::nullopt; };
	fake.open();
	Side side(fake);
	auto asking = side.run(aws());
	fake.unit(fake.order(0), "reserve", kReserved);
	LAPILLI_CHECK_EQ(asking.get(), "op-1");
	closed = true;
	fake.interrupt(fake.order(0));
	LAPILLI_CHECK(side.settled().end == End::unknown);
	LAPILLI_CHECK_EQ(side.settled().reason, "launch_disabled");
	//受け付けたという答えが届く前に切れた時も、予約だけ済んでいるかもしれない
	closed = false;
	auto cut = side.run(aws());
	const auto order = fake.order(1);
	closed = true;
	fake.interrupt(order);
	LAPILLI_CHECK_EQ(cut.get(), "launch_disabled unknown");
}

LAPILLI_TEST("chain compute: asking again stops at the limit") {
	FakeExcubitor fake;
	fake.open();
	auto options = quick();
	options.again_limit = 2;
	Side side(fake, {}, options);
	auto asking = side.run(build());
	for (std::size_t i = 0; i < 3; ++i) fake.interrupt(fake.order(i));
	LAPILLI_CHECK_EQ(asking.get(), "dispatched");
	LAPILLI_CHECK(side.settled().end == End::unknown);
	LAPILLI_CHECK_EQ(side.settled().reason, "interrupted");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{3});
}

LAPILLI_TEST("chain compute: the next Concordia takes over and tells the end once") {
	FakeExcubitor fake;
	fake.open();
	std::shared_ptr<OperationLedger> ledger;
	{
		Side side(fake);
		ledger = side.ledger;
		auto asking = side.run(build());
		(void)fake.order(0);
		LAPILLI_CHECK_EQ(asking.get(), "dispatched");
		side.operations->stop();
		LAPILLI_CHECK_EQ(side.settled_count(), std::size_t{0});
	}
	LAPILLI_CHECK_EQ(ledger->open_runs().size(), std::size_t{1});
	fake.unit(fake.order(0), "submit");
	fake.succeed(fake.order(0), Json{{"operationId", "b-1"}, {"verdict", Json{{"classification", "passed"}}}});
	Side side(fake, ledger);
	side.operations->resume();
	const auto settled = side.settled();
	LAPILLI_CHECK(settled.kind == ComputeKind::revisor_build && settled.end == End::succeeded);
	LAPILLI_CHECK_EQ(settled.key, "request-1");
	LAPILLI_CHECK_EQ(settled.data["verdict"]["classification"].get<std::string>(), "passed");
	LAPILLI_CHECK_EQ(fake.orders(), std::size_t{1});
	LAPILLI_CHECK(ledger->open_runs().empty());
}

LAPILLI_TEST("chain compute: Excubitor that is not there is told as not asked") {
	FakeExcubitor fake;	//開かない
	auto options = quick();
	options.accept_ms = 200;
	Side side(fake, {}, options);
	LAPILLI_CHECK_EQ(side.words(aws()), "excubitor-unreachable retryable");
	LAPILLI_CHECK_EQ(side.words([](ComputeOperations& operations) { return operations.colab_job("site-a", "colab-1").dump(); }), "excubitor-unreachable retryable");
	LAPILLI_CHECK_EQ(side.words([](ComputeOperations& operations) { return operations.aws_targets().dump(); }), "excubitor-unreachable retryable");
	LAPILLI_CHECK_EQ(side.settled_count(), std::size_t{0});
}

LAPILLI_TEST("chain compute: AWS jobs are read, found by their own number, and stopped") {
	FakeExcubitor fake;
	fake.answers(kAwsTargetList, [](const Json&) { return Json{{"targets", Json::array()}, {"owner", "ars"}, {"credentials", Json{{"configured", true}}}}; });
	fake.answers(kAwsJobRead, [](const Json& params) {
		if (params == Json{{"operationId", "op-1"}} || params == Json{{"jobId", "job-1"}}) return Json{{"job", Json{{"operation_id", "op-1"}}}};
		return Json{{"refuse", "job_not_found"}};
	});
	fake.answers(kAwsJobCancel, [](const Json& params) { return Json{{"job", Json{{"operation_id", params["operationId"]}, {"stop", "requested"}}}}; });
	fake.open();
	Side side(fake);
	auto& operations = *side.operations;
	LAPILLI_CHECK_EQ(operations.aws_targets()["owner"].get<std::string>(), "ars");
	LAPILLI_CHECK_EQ(operations.aws_job("op-1")["operation_id"].get<std::string>(), "op-1");
	LAPILLI_CHECK_EQ(operations.aws_job_of("job-1")["operation_id"].get<std::string>(), "op-1");
	LAPILLI_CHECK_EQ(operations.aws_cancel("op-1")["stop"].get<std::string>(), "requested");
	LAPILLI_CHECK_EQ(side.words([](ComputeOperations& all) { return all.aws_job("op-2").dump(); }), "job_not_found");
}

LAPILLI_TEST("chain compute: a Colab job is read, stopped, and its file is checked before it is handed over") {
	const std::string content(900 * 1024, 'x');
	std::string sha256 = lapilli::crypto::sha256_hex(content);
	std::atomic<bool> cut = false;	//途中で終わる
	FakeExcubitor fake;
	fake.answers(kFileRead, [&](const Json& params) {
		const auto offset = params["offset"].get<std::size_t>();
		const auto piece = content.substr(offset, std::size_t{512} * 1024);
		return Json{{"data", lapilli::crypto::base64_encode(piece)}, {"last", cut || offset + piece.size() == content.size()}};
	});
	fake.open();
	Side side(fake);
	std::size_t asked = 0;
	const auto answer = [&](auto work, const Json& data) {
		auto asking = side.run(work);
		const auto order = fake.order(asked++);
		LAPILLI_CHECK(order.params["site"] == Json("site-a") && order.params["id"] == Json("colab-1"));
		fake.unit(order, "site-call");
		fake.succeed(order, data);
		return asking.get();
	};
	LAPILLI_CHECK_EQ(answer([](ComputeOperations& all) { return all.colab_job("site-a", "colab-1")["phase"].get<std::string>(); }, Json{{"phase", "execute"}}), "execute");
	LAPILLI_CHECK_EQ(answer([](ComputeOperations& all) { return all.colab_cancel("site-a", "colab-1")["stopReason"].get<std::string>(); }, Json{{"stopReason", "owner"}}), "owner");
	LAPILLI_CHECK_EQ(answer([](ComputeOperations& all) { return std::to_string(all.colab_files("site-a", "colab-1")["files"].size()); }, Json{{"files", Json::array({1, 2})}}), "2");
	const auto file = [](ComputeOperations& all) { return std::to_string(all.colab_file("site-a", "colab-1", "model.bin").content.size()); };
	const auto note = [&](std::size_t bytes) { return Json{{"name", "model.bin"}, {"bytes", bytes}, {"sha256", sha256}, {"ref", "r-1"}}; };
	LAPILLI_CHECK_EQ(answer(file, note(content.size())), std::to_string(content.size()));
	LAPILLI_CHECK_EQ(answer(file, note(content.size() - 1)), excubitor::kComputeContentMismatch);
	cut = true;
	LAPILLI_CHECK_EQ(answer(file, note(content.size())), excubitor::kComputeContentMismatch);
	cut = false;
	sha256 = std::string(64, '0');
	LAPILLI_CHECK_EQ(answer(file, note(content.size())), excubitor::kComputeContentMismatch);
	//拠点が断った
	auto missing = side.run([](ComputeOperations& all) { return all.colab_job("site-a", "colab-2").dump(); });
	fake.fail(fake.order(asked), "site-call", "job-missing");
	LAPILLI_CHECK_EQ(missing.get(), "job-missing");
}
