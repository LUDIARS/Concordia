// Domain: gen5-flow
// 段階と周回の判定、送り手のキー (TS 版 cycle.test.ts と driver-keys.ts)
#include "gen5/cycle.hpp"
#include "gen5/keys.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::gen5;

LAPILLI_TEST("同じステップなら何も積まない、初回の 1 は周回 1、周回が無いまま 1 以外は周回なし") {
	const auto same = decide_transition({4, 1, 4});
	LAPILLI_CHECK(!same.stage && !same.cycle);
	const auto first = decide_transition({std::nullopt, std::nullopt, 1});
	LAPILLI_CHECK(*first.stage == (StageChange{std::nullopt, 1}));
	LAPILLI_CHECK_EQ(*first.cycle, 1);
	const auto other = decide_transition({std::nullopt, std::nullopt, 3});
	LAPILLI_CHECK(*other.stage == (StageChange{std::nullopt, 3}));
	LAPILLI_CHECK(!other.cycle);
}

LAPILLI_TEST("8 や 7 の後の 1 は周回 +1、途中 (2〜6) から 1 へ戻っても数えない") {
	const auto from8 = decide_transition({8, 2, 1});
	LAPILLI_CHECK(*from8.stage == (StageChange{8, 1}));
	LAPILLI_CHECK_EQ(*from8.cycle, 3);
	LAPILLI_CHECK_EQ(*decide_transition({7, 2, 1}).cycle, 3);
	const auto from5 = decide_transition({5, 2, 1});
	LAPILLI_CHECK(*from5.stage == (StageChange{5, 1}));
	LAPILLI_CHECK(!from5.cycle);
}

LAPILLI_TEST("書いた summary から読み戻せ、読めないものは無し") {
	LAPILLI_CHECK_EQ(stage_summary(7, 8), std::string("7→8"));
	LAPILLI_CHECK_EQ(stage_summary(std::nullopt, 1), std::string("なし→1"));
	LAPILLI_CHECK_EQ(*parse_stage_summary(stage_summary(7, 8)), 8);
	LAPILLI_CHECK_EQ(*parse_stage_summary("  なし→3 \n"), 3);
	LAPILLI_CHECK_EQ(cycle_summary(4, 8), std::string("周回 4 を開始 (8→1)"));
	LAPILLI_CHECK_EQ(*parse_cycle_summary(cycle_summary(4, 8)), 4);
	LAPILLI_CHECK(!parse_stage_summary("x"));
	LAPILLI_CHECK(!parse_stage_summary("7→9"));
	LAPILLI_CHECK(!parse_cycle_summary("周回 0 を開始"));
	LAPILLI_CHECK(!parse_cycle_summary("周回 a"));
	LAPILLI_CHECK(!parse_cycle_summary("周回 12"));
}

LAPILLI_TEST("キーは sha256 の先頭 24 桁で、同じ元からは同じキー") {
	//sha256("abc") = ba7816bf8f01cfea414140de5dae2223...
	LAPILLI_CHECK_EQ(gen5_digest("abc"), std::string("ba7816bf8f01cfea414140de"));
	LAPILLI_CHECK_EQ(gen5_event_key("gen5-stage", "abc"), std::string("cc:gen5-stage:ba7816bf8f01cfea414140de"));
	LAPILLI_CHECK_EQ(gen5_event_key("gen5-stage", "abc", "abc"),
		std::string("cc:gen5-stage:ba7816bf8f01cfea414140de:ba7816bf8f01cfea414140de"));
	LAPILLI_CHECK_EQ(gen5_job_key(JobKind::Replay, "abc"), std::string("replay:ba7816bf8f01cfea414140de"));
	LAPILLI_CHECK_EQ(gen5_proposal_id("abc"), std::string("cc-gen5-ba7816bf8f01cfea414140de"));
	LAPILLI_CHECK_EQ(merge_return_origin_key("k1", "queued"), std::string("merge-return:queued:k1"));
}
