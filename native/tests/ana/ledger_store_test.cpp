// Domain: ana-engine
// 台帳の口の契約の試験。新しい保存先 (Horreum) の実装も、store() だけ替えてこれに通す。
#include "ana/ledger/ledger.hpp"
#include "ana/ledger/sqlite_store.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::ana;

namespace {

SqliteLedgerStore store() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return SqliteLedgerStore(lapilli::sqlite::Database::open(":memory:", options));
}

} // namespace

LAPILLI_TEST("a failed transaction leaves nothing") {
	auto s = store();
	bool thrown = false;
	try {
		s.transact([](LedgerTx& tx) {
			tx.save("work", "w1", {{"a", 1}}, {.unique = {{"u", "1"}}, .lookup = {{"l", "1"}}});
			tx.append({0, 5, "r1", "x", Json::object()});
			throw std::runtime_error("stop");
		});
	} catch (const std::runtime_error&) {
		thrown = true;
	}
	LAPILLI_CHECK(thrown);
	s.transact([](LedgerTx& tx) {
		LAPILLI_CHECK(!tx.load("work", "w1"));
		LAPILLI_CHECK(!tx.owner("u", "1"));
		LAPILLI_CHECK(tx.find("work", "l", "1").empty());
		LAPILLI_CHECK(tx.history("", 0, 10).empty());
	});
}

LAPILLI_TEST("unique keys belong to one record and follow it") {
	auto s = store();
	s.transact([](LedgerTx& tx) { tx.save("k", "a", 1, {.unique = {{"u", "1"}}, .lookup = {{"l", "x"}}}); });
	std::string owner;
	try {
		s.transact([](LedgerTx& tx) { tx.save("k", "b", 2, {.unique = {{"u", "1"}}, .lookup = {}}); });
	} catch (const UniqueConflict& e) {
		owner = e.owner();
	}
	LAPILLI_CHECK_EQ(owner, std::string("a"));
	s.transact([](LedgerTx& tx) {
		LAPILLI_CHECK(!tx.load("k", "b"));
		tx.save("k", "a", 3, {});	//札を手放す
		tx.save("k", "b", 2, {.unique = {{"u", "1"}}, .lookup = {{"l", "x"}}});
		LAPILLI_CHECK_EQ(tx.find("k", "l", "x").size(), std::size_t{1});
		LAPILLI_CHECK(tx.load("k", "a") == Json(3));
	});
}

LAPILLI_TEST("order history and lease") {
	auto s = store();
	s.transact([](LedgerTx& tx) {
		for (const char* id : {"c", "a", "b"}) tx.save("k", id, id, {.unique = {}, .lookup = {{"l", "x"}}});
		tx.save("k", "c", "c2", {.unique = {}, .lookup = {{"l", "x"}}});	//書き換えても作った順は変わらない
		LAPILLI_CHECK_EQ(tx.find("k", "l", "x").front().get<std::string>(), std::string("c2"));
		LAPILLI_CHECK_EQ(tx.recent("k", 1).front().get<std::string>(), std::string("b"));
		tx.append({0, 1, "r1", "x", 1});
		tx.append({0, 2, "r2", "y", 2});
		tx.append({0, 3, "r1", "x", 3});
		LAPILLI_CHECK_EQ(tx.history("r1", 0, 10).size(), std::size_t{2});
		LAPILLI_CHECK_EQ(tx.history("r1", tx.history("r1", 0, 1).front().seq, 10).size(), std::size_t{1});
		LAPILLI_CHECK_EQ(tx.history_counts(2).size(), std::size_t{2});
		LAPILLI_CHECK_EQ(tx.lease().generation, std::int64_t{0});
		tx.set_lease({4, "me"});
		LAPILLI_CHECK_EQ(tx.lease().owner, std::string("me"));
	});
}

LAPILLI_TEST("records come back as written") {
	auto s = store();
	Run run;
	run.id = "run-1";
	run.work = "work-1";
	run.tenant = "t";
	run.project = "p";
	run.flow = "f";
	run.start_key = "k";
	run.status = RunStatus::cancelling;
	run.visits = {{"a", 2}};
	run.refs = {{"seq", 7}};
	run.met = {{"c1", "rev-1"}};
	run.conflict = Conflict{"k", "w", "d", RunStatus::waiting_person, "decision", "m", true};
	run.pins.emplace("x.y", Pin{"svc", "x.y", {1, 2, 3}, 4, std::string(64, 'a'), 1});
	run.step.pin = run.pins.at("x.y");
	run.step.lost_at = 9;
	run.cancel = CancelIntent{.id = "c", .reason = "r", .by = "p", .requested_at = 1, .valid_until = 2, .tries = 3, .accepted = true, .given_up = false, .note = "n"};
	run.paused_from = RunStatus::running;
	s.transact([&run](LedgerTx& tx) { ledger::save(tx, run); });
	s.transact([&run](LedgerTx& tx) { LAPILLI_CHECK(to_json(ledger::run(tx, "run-1").value()) == to_json(run)); });
}
