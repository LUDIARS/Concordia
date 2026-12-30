// Domain: service-chain
// 仕事と Execute の控え。C++ 版だけにある。
#include "chain/operation_ledger.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::chain;
using lapilli::Json;
using lapilli::sqlite::Database;

namespace {

struct Ledger {
	std::int64_t now = 1000;
	OperationLedger ledger{open(), [this] { return now; }};
	static Database open() {
		auto db = Database::open(":memory:", {.create = true});
		ensure_operation_ledger_schema(db);
		ensure_operation_ledger_schema(db);
		return db;
	}
	void add(const std::string& kick, const std::string& run, const std::string& step) {
		OperationLedger::Operation operation;
		operation.kick = kick;
		operation.run = run;
		operation.step = step;
		operation.call = ledger.next_call(run);
		operation.order = Json{{"args", {{"code", "x"}}}};
		operation.accept_by = 5;
		operation.deadline = 6;
		ledger.add(operation);
	}
};

} // namespace

LAPILLI_TEST("終わっていない仕事だけを、始めた順に返す") {
	Ledger t;
	t.ledger.open_run("r1", "confirm-start", Json{{"service", "a"}});
	t.now = 2000;
	t.ledger.open_run("r2", "ex-run", Json::object());
	auto runs = t.ledger.open_runs();
	LAPILLI_CHECK_EQ(runs.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(runs[0].id, std::string("r1"));
	LAPILLI_CHECK(runs[0].input == Json({{"service", "a"}}));
	t.ledger.close_run("r1");
	runs = t.ledger.open_runs();
	LAPILLI_CHECK_EQ(runs.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(runs[0].id, std::string("r2"));
}

LAPILLI_TEST("call は仕事の中で重ならず、段ごとに最後の頼みを返す") {
	Ledger t;
	t.ledger.open_run("r1", "confirm-start", Json::object());
	LAPILLI_CHECK(!t.ledger.open_runs().at(0).touched);
	t.add("k1", "r1", "stop-main");
	t.add("k2", "r1", "start-develop");
	t.add("k3", "r1", "stop-main");
	LAPILLI_CHECK(t.ledger.open_runs().at(0).touched);
	const auto last = t.ledger.latest("r1", "stop-main");
	LAPILLI_CHECK(last.has_value());
	LAPILLI_CHECK_EQ(last->kick, std::string("k3"));
	LAPILLI_CHECK_EQ(last->call, std::string("1.3"));
	LAPILLI_CHECK(!last->envelope && !last->result);
	LAPILLI_CHECK(!t.ledger.latest("r1", "other"));
	t.ledger.save_envelope("k3", Json{{"seq", 2}});
	t.ledger.finish("k3", Json{{"end", "succeeded"}});
	const auto done = t.ledger.latest("r1", "stop-main");
	LAPILLI_CHECK(*done->envelope == Json({{"seq", 2}}));
	LAPILLI_CHECK(*done->result == Json({{"end", "succeeded"}}));
}

LAPILLI_TEST("終わって 30 日過ぎた仕事だけを消す") {
	Ledger t;
	t.ledger.open_run("r1", "x", Json::object());
	t.add("k1", "r1", "s");
	t.ledger.open_run("r2", "x", Json::object());
	t.ledger.close_run("r1");
	t.now += kRunRetentionMs;
	LAPILLI_CHECK_EQ(t.ledger.sweep(), std::int64_t{0});
	t.now += 1;
	LAPILLI_CHECK_EQ(t.ledger.sweep(), std::int64_t{1});
	LAPILLI_CHECK(!t.ledger.latest("r1", "s"));
	LAPILLI_CHECK(!t.ledger.kind_of("r1"));
	LAPILLI_CHECK_EQ(t.ledger.open_runs().size(), std::size_t{1});
}
