// Domain: gen5-flow
// Revisor の終局通知と審査の判定 (TS 版 review.test.ts と revisor-terminal-notice)
#include "gen5/review.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::gen5;

LAPILLI_TEST("終局通知の先頭行から判定とリポジトリを読む") {
	const auto verdict = read_review_verdict("revisor", "🔴 Revisor レビュー完了: MELPOT/ICEUnityProjects#12 はマージできません。\n詳細");
	LAPILLI_CHECK(verdict.has_value());
	LAPILLI_CHECK(verdict->kind == RevisorTerminalKind::ActionRequired);
	LAPILLI_CHECK_EQ(verdict->repository, std::string("MELPOT/ICEUnityProjects"));
	LAPILLI_CHECK_EQ(verdict->number, 12LL);
	LAPILLI_CHECK_EQ(review_verdict_summary(*verdict), std::string("MELPOT/ICEUnityProjects#12: マージ不可 (要対応)"));
}

LAPILLI_TEST("3 種類の終局と、CRLF・前後の空白") {
	LAPILLI_CHECK(*revisor_terminal_kind("revisor", "✅ Revisor レビュー完了: a/b#1 は Test OK で自動マージされました。") == RevisorTerminalKind::Merged);
	LAPILLI_CHECK(*revisor_terminal_kind("revisor", "  ⚠️ Revisor レビュー失敗: a/b#2 は審査を完了できませんでした。\r\n本文") == RevisorTerminalKind::Failed);
	const auto merged = read_review_verdict("revisor", "✅ Revisor レビュー完了: x#y#30 は Test OK で自動マージされました。");
	LAPILLI_CHECK_EQ(merged->repository, std::string("x#y"));
	LAPILLI_CHECK_EQ(merged->number, 30LL);
	LAPILLI_CHECK_EQ(review_verdict_summary(*merged), std::string("x#y#30: Test OK で自動マージ"));
}

LAPILLI_TEST("審査を通さないマージの知らせを、マージと分けて読む") {
	const auto verdict = read_review_verdict("revisor", "⚠️ Revisor バイパスマージ: LUDIARS/Concordia#12\n題\n理由: 復旧");
	LAPILLI_CHECK(verdict.has_value());
	LAPILLI_CHECK(verdict->kind == RevisorTerminalKind::BypassMerged);
	LAPILLI_CHECK_EQ(verdict->repository, std::string("LUDIARS/Concordia"));
	LAPILLI_CHECK_EQ(verdict->number, 12LL);
	LAPILLI_CHECK_EQ(review_verdict_summary(*verdict), std::string("LUDIARS/Concordia#12: 審査を通さずにマージ (後から審査が要る)"));
	LAPILLI_CHECK(!revisor_terminal_kind("revisor", "⚠️ Revisor バイパスマージ: LUDIARS/Concordia"));
	LAPILLI_CHECK(!revisor_terminal_kind("revisor", "⚠️ Revisor バイパスマージ: LUDIARS/Concordia#12 です"));
	LAPILLI_CHECK(!read_review_verdict("discord:1", "⚠️ Revisor バイパスマージ: LUDIARS/Concordia#12"));
}

LAPILLI_TEST("revisor 以外の出所・終局でない文・崩れた書式は無し") {
	LAPILLI_CHECK(!read_review_verdict("discord:1", "✅ Revisor レビュー完了: a/b#1 は Test OK で自動マージされました。"));
	LAPILLI_CHECK(!read_review_verdict(std::nullopt, "✅ Revisor レビュー完了: a/b#1 は Test OK で自動マージされました。"));
	LAPILLI_CHECK(!read_review_verdict("revisor", "審査中です"));
	//2 行目以降の引用では反応しない
	LAPILLI_CHECK(!revisor_terminal_kind("revisor", "前置き\n✅ Revisor レビュー完了: a/b#1 は Test OK で自動マージされました。"));
	//repo に空白、番号なし、末尾の句点なし
	LAPILLI_CHECK(!revisor_terminal_kind("revisor", "✅ Revisor レビュー完了: a b#1 は Test OK で自動マージされました。"));
	LAPILLI_CHECK(!revisor_terminal_kind("revisor", "✅ Revisor レビュー完了: a/b# は Test OK で自動マージされました。"));
	LAPILLI_CHECK(!revisor_terminal_kind("revisor", "✅ Revisor レビュー完了: a/b#1 は Test OK で自動マージされました"));
	//全角の空白も \S に入らない
	LAPILLI_CHECK(!revisor_terminal_kind("revisor", "✅ Revisor レビュー完了: a　b#1 は Test OK で自動マージされました。"));
}
