// Domain: ana-engine
// 登録簿と許可、トレースの形の検査。
#include "ana/fixture.hpp"
#include "ana/services/registry.hpp"
#include "ana/services/trace.hpp"
#include "ana/synthetic_provider.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::ana;
using namespace concordia::ana::test;

namespace {

const Context kContext{"t1", "p1", "c", "d", std::nullopt};

std::shared_ptr<SyntheticProvider> provider(const Json& catalog) {
	return std::make_shared<SyntheticProvider>(catalog, std::make_shared<Books>(), [] { return std::int64_t{0}; });
}

} // namespace

LAPILLI_TEST("nothing is allowed until it is granted") {
	const auto catalog = fixture("catalog-conflux-record");
	ServiceRegistry services;
	services.add({"conflux", provider(catalog), {"build.record.read"}, {"p1"}, false});
	LAPILLI_CHECK(!services.resolve("p1", "build.record.read"));	//宣言をまだ取っていない
	LAPILLI_CHECK(!services.refresh("conflux", kContext));
	const auto pin = services.resolve("p1", "build.record.read");
	LAPILLI_CHECK(pin.has_value());
	LAPILLI_CHECK(services.action(*pin) != nullptr);
	LAPILLI_CHECK(!services.resolve("p1", "build.record.register"));	//宣言にあるが許していない
	LAPILLI_CHECK(!services.resolve("p2", "build.record.read"));
	LAPILLI_CHECK(!services.approved_writes("conflux"));
	services.add({"conflux", provider(catalog), {}, {"p1"}, false});
	LAPILLI_CHECK(!services.allows("p1", *pin));	//許可を外せば固定した版でも送れない
	LAPILLI_CHECK(services.action(*pin) != nullptr);	//結果の照会のために宣言は引ける
}

LAPILLI_TEST("two providers for one subject select neither") {
	auto catalog = fixture("catalog-conflux-record");
	ServiceRegistry services;
	services.add({"conflux", provider(catalog), {"build.record.read"}, {"*"}, false});
	catalog["service"] = "mirror";
	services.add({"mirror", provider(catalog), {}, {}, false});
	LAPILLI_CHECK(!services.refresh("conflux", kContext));
	LAPILLI_CHECK(services.resolve("p1", "build.record.read").has_value());
	LAPILLI_CHECK(!services.refresh("mirror", kContext));
	LAPILLI_CHECK(!services.resolve("p1", "build.record.read"));
}

LAPILLI_TEST("a changed declaration needs a new revision") {
	auto catalog = fixture("catalog-conflux-record");
	ServiceRegistry services;
	services.add({"conflux", provider(catalog), {"build.record.read"}, {"*"}, false});
	LAPILLI_CHECK(!services.refresh("conflux", kContext));
	const auto before = services.resolve("p1", "build.record.read").value();
	//宣言だけを差し替えられる提供者
	class Changing final : public SyntheticProvider {
	public:
		Changing(const Json& first) : SyntheticProvider(first, std::make_shared<Books>(), [] { return std::int64_t{0}; }), now_(first) {}
		CallResult<DescribeReply> describe(const DescribeRequest&, const CallAuth&) override {
			return Replied<DescribeReply>{{now_, parse_catalog(now_).value().decl_rev}, "complete", {}};
		}
		Json now_;
	};
	const auto changing = std::make_shared<Changing>(catalog);
	ServiceRegistry live;
	live.add({"conflux", changing, {"build.record.read"}, {"*"}, false});
	LAPILLI_CHECK(!live.refresh("conflux", kContext));
	changing->now_["summary"] = "別の説明";
	LAPILLI_CHECK(live.refresh("conflux", kContext).has_value());	//中身が変わったのに revision が同じ
	LAPILLI_CHECK(live.resolve("p1", "build.record.read") == before);
	changing->now_["revision"] = catalog["revision"].get<std::int64_t>() + 1;
	LAPILLI_CHECK(!live.refresh("conflux", kContext));
	LAPILLI_CHECK(live.resolve("p1", "build.record.read") != before);
	LAPILLI_CHECK(live.action(before) != nullptr);	//進行中の run は前の宣言を引ける
	LAPILLI_CHECK(services.action(before) != nullptr);
}

LAPILLI_TEST("a trace that does not hang from the call is dropped") {
	CallRecord record{"chain", "root", "svc", Operation::execute, "a.b", "k", true, {}, "complete", {}};
	TraceCall root;
	root.call = "root";	//提供者は起点の行も返す。数えない
	TraceCall child;
	child.call = "c1";
	record.below = {root, child};
	check_trace(record);
	LAPILLI_CHECK_EQ(record.below.size(), std::size_t{1});
	child.parent_call = "missing";
	child.call = "c2";
	record.below.push_back(child);
	check_trace(record);
	LAPILLI_CHECK(record.below.empty());
	LAPILLI_CHECK_EQ(record.chain_state, std::string("invalid"));
}
