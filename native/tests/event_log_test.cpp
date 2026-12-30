// Domain: management
// 変更列 (management_events) の Cc の記録 (TS 版 service.ts recordInternalEvent と domain.ts の検査)
#include "management/event_log.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::management;
using lapilli::sqlite::Database;

namespace {

Database memory() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

InternalEventInput input(const std::string& key, const std::string& kind = "gen5-stage") {
	InternalEventInput in;
	in.event_key = key;
	in.kind = kind;
	in.project_code = "ICE";
	in.summary = "  なし→1 ";
	return in;
}

} // namespace

LAPILLI_TEST("表が無ければ作り、同じ event_key は 1 度だけ積む") {
	EventLog log(memory());
	LAPILLI_CHECK_EQ(log.max_seq(), 0);
	const auto first = log.record_internal(input("cc:gen5-stage:a"), 100);
	LAPILLI_CHECK(first.has_value());
	LAPILLI_CHECK_EQ(first->source, std::string("cc"));
	LAPILLI_CHECK_EQ(first->summary, std::string("なし→1"));
	LAPILLI_CHECK_EQ(first->origin, std::string("system"));
	LAPILLI_CHECK(!log.record_internal(input("cc:gen5-stage:a"), 101).has_value());
	LAPILLI_CHECK(log.record_internal(input("cc:gen5-stage:b"), 102).has_value());
	LAPILLI_CHECK_EQ(log.max_seq(), 2);
	LAPILLI_CHECK_EQ(log.latest_of_kind("ICE", "cc", "gen5-stage")->event_key, std::string("cc:gen5-stage:b"));
	LAPILLI_CHECK(!log.latest_of_kind("ICE", "ig", "gen5-stage").has_value());
	LAPILLI_CHECK_EQ(log.find_by_key("cc:gen5-stage:a")->observed_at, 100);
	const auto after = log.after(1, 10);
	LAPILLI_CHECK_EQ(after.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(after[0].seq, 2);
}

LAPILLI_TEST("形の合わない記録は積まない (TS 版 requireKey・requireKind・requireProject・requireText)") {
	EventLog log(memory());
	LAPILLI_CHECK_THROWS(log.record_internal(input("bad key"), 1));
	LAPILLI_CHECK_THROWS(log.record_internal(input("cc:a", "Gen5"), 1));
	auto in = input("cc:b");
	in.project_code = "-x";
	LAPILLI_CHECK_THROWS(log.record_internal(in, 1));
	in = input("cc:c");
	in.summary = "   ";
	LAPILLI_CHECK_THROWS(log.record_internal(in, 1));
	in = input("cc:d");
	in.summary = std::string(2001, 'x');
	LAPILLI_CHECK_THROWS(log.record_internal(in, 1));
	in.summary = std::string(2000, 'x');
	LAPILLI_CHECK(log.record_internal(in, 1).has_value());
	in = input("cc:e");
	in.origin = "human";
	LAPILLI_CHECK_THROWS(log.record_internal(in, 1));
	LAPILLI_CHECK_EQ(log.max_seq(), 1);
}

LAPILLI_TEST("TS 版の表が要る列を欠いていれば起動しない") {
	auto db = memory();
	db.exec("CREATE TABLE management_events (seq INTEGER PRIMARY KEY, event_key TEXT)");
	LAPILLI_CHECK_THROWS(EventLog(std::move(db)));
}

LAPILLI_TEST("リポジトリの origin を owner/repo に寄せる (TS 版 normalizeRepoOrigin)") {
	using concordia::shared::normalize_repo_origin;
	LAPILLI_CHECK_EQ(normalize_repo_origin("git@github.com:LUDIARS/Concordia.git"), std::string("LUDIARS/Concordia"));
	LAPILLI_CHECK_EQ(normalize_repo_origin("https://github.com/LUDIARS/Concordia/"), std::string("LUDIARS/Concordia"));
	LAPILLI_CHECK_EQ(normalize_repo_origin("https://github.com/LUDIARS/Concordia.git"), std::string("LUDIARS/Concordia"));
	LAPILLI_CHECK_EQ(normalize_repo_origin("  ludiars/concordia "), std::string("ludiars/concordia"));
	LAPILLI_CHECK_EQ(normalize_repo_origin(""), std::string(""));
}
