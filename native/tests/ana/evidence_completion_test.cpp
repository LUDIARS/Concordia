// Domain: ana-engine
#include "ana/evidence/completion.hpp"

#include <lapilli/test/check.hpp>

#include <functional>

using namespace concordia::ana;

namespace {

const std::string kHead(40, 'a');
const std::string kBase(40, 'b');
const std::string kSquash(40, 'c');
const std::string kLater(40, 'd');
constexpr std::int64_t kPushedAt = 1766500000000;

ReviewItem item(const std::string& category, const std::string& name, Verdict verdict) { return {category, name, true, verdict, "review-2", "proof-1"}; }

//全部の証跡が揃って一致した束 (設計 §11.3 の「記載した条件以外の必須証跡は成立している」)
PublicationBundle proven() {
	PublicationBundle b;
	b.work_id = "work-1";
	b.target = {"target-1", "repo-1", "LUDIARS/Concordia", "remote-1", "refs/heads/main"};
	b.transfer = TransferReceipt{"transfer-1", "work-1", "change-1", std::string(64, 'e'), "route-1", "receiver-1", "repo-1", "refs/heads/feat/x", kHead, kHead, true, 1766400000000};
	b.review = ReviewEvidence{"pr-1", "review-2", kHead, kHead, std::nullopt, "plan-1",
		{item("check", "unit", Verdict::passed), item("check", "final-scan", Verdict::passed), item("review", "reviewer", Verdict::passed),
			item("approval", "owner", Verdict::approved), item("blocker", "old-finding", Verdict::resolved)}, true};
	b.publication = PublicationEvidence{"pr-1", PushState::published, kSquash, kSquash, kBase, kBase, "publication-1", kPushedAt, ""};
	b.remote = RemoteObservation{"repo-1", "remote-1", "refs/heads/main", kSquash, kSquash, "publication-1", Relation::exact, kPushedAt + 1000, "observation-1"};
	return b;
}

struct Case {
	std::string name;
	std::function<void(PublicationBundle&)> change;
	std::string code;
	GapKind kind;
	NextStep next;
};

void check_cases(const std::vector<Case>& cases, const JudgeOptions& options = {}) {
	for (const auto& c : cases) {
		auto bundle = proven();
		c.change(bundle);
		const auto judged = judge_publication(bundle, options);
		std::string seen = c.name + ":";
		for (const auto& gap : judged.gaps) seen += " " + gap.code + "/" + std::string(name_of(gap.kind)) + "/" + std::string(name_of(gap.next));
		const auto found = std::ranges::find(judged.gaps, c.code, &EvidenceGap::code);
		const bool ok = !judged.complete && found != judged.gaps.end() && found->kind == c.kind && judged.next == c.next && !found->message.empty();
		if (!ok) throw lapilli::test::Failure("expected " + c.code + "/" + std::string(name_of(c.kind)) + "/" + std::string(name_of(c.next)) + " in " + seen);
	}
}

constexpr auto U = GapKind::unconfirmed;
constexpr auto X = GapKind::contradiction;

}

LAPILLI_TEST("only a full and consistent set of evidence completes the work") {
	const auto exact = judge_publication(proven());
	LAPILLI_CHECK(exact.complete && exact.gaps.empty() && !exact.next);

	//公開の後に main が進み、squash が先端の祖先になった
	auto later = proven();
	later.remote->tip_sha = kLater;
	later.remote->relation = Relation::contains;
	LAPILLI_CHECK(judge_publication(later).complete);

	//rebase で動いた HEAD は、審査側の根拠があれば結び付く
	auto rebased = proven();
	rebased.review->reviewed_head_sha = kLater;
	rebased.review->head_lineage_proof = "same-patch-1";
	LAPILLI_CHECK(judge_publication(rebased).complete);

	LAPILLI_CHECK(!judge_publication(PublicationBundle{}).complete);
}

LAPILLI_TEST("transfer: a missing, unclean, moved or borrowed receipt stops the work") {
	check_cases({
		{"no receipt", [](auto& b) { b.transfer.reset(); }, "transfer-receipt-missing", U, NextStep::blocked},
		{"no artifact hash", [](auto& b) { b.transfer->artifact_hash.clear(); }, "transfer-receipt-incomplete", U, NextStep::blocked},
		{"short sha", [](auto& b) { b.transfer->cloud_head_sha = b.transfer->local_head_sha = b.review->submitted_head_sha = b.review->reviewed_head_sha = "aaaaaaa"; },
			"transfer-receipt-incomplete", U, NextStep::blocked},
		{"not clean", [](auto& b) { b.transfer->clean = false; }, "transfer-not-clean", X, NextStep::blocked},
		{"receipt of another work", [](auto& b) { b.transfer->work_id = "work-2"; }, "transfer-wrong-work", X, NextStep::blocked},
		{"receipt of another repo", [](auto& b) { b.transfer->repo_id = "repo-2"; }, "transfer-wrong-repo", X, NextStep::blocked},
		{"cloud and local differ", [](auto& b) { b.transfer->cloud_head_sha = kLater; }, "transfer-head-mismatch", X, NextStep::blocked},
		{"ref moved after receipt", [](auto& b) { b.review->submitted_head_sha = b.review->reviewed_head_sha = kLater; }, "submitted-head-mismatch", X, NextStep::blocked},
		{"target not fixed", [](auto& b) { b.target.remote_ref = b.remote->ref = "main"; }, "target-unfixed", U, NextStep::blocked},
	});
}

LAPILLI_TEST("review: old, failing, pending or bypassed reviews do not count") {
	const auto set = [](std::size_t index, Verdict verdict) { return [index, verdict](auto& b) { b.review->items[index].verdict = verdict; }; };
	check_cases({
		{"no review", [](auto& b) { b.review.reset(); }, "review-missing", U, NextStep::repoll},
		{"no plan", [](auto& b) { b.review->plan_ref.clear(); }, "review-incomplete", U, NextStep::blocked},
		{"head moved without lineage", [](auto& b) { b.review->reviewed_head_sha = kLater; }, "reviewed-head-moved", X, NextStep::rework},
		{"items not all read", [](auto& b) { b.review->items_complete = false; }, "review-items-incomplete", U, NextStep::repoll},
		{"no check at all", [](auto& b) { std::erase_if(b.review->items, [](auto& i) { return i.category == "check"; }); }, "check-result-missing", U, NextStep::repoll},
		{"no reviewer at all", [](auto& b) { std::erase_if(b.review->items, [](auto& i) { return i.category == "review"; }); }, "review-result-missing", U, NextStep::repoll},
		{"pass of an old review revision", [](auto& b) { b.review->items[0].revision = "review-1"; }, "item-stale", X, NextStep::rework},
		{"no proof", [](auto& b) { b.review->items[0].proof.clear(); }, "item-proof-missing", U, NextStep::blocked},
		{"check failed", set(0, Verdict::failed), "check-failed", X, NextStep::rework},
		{"check pending", set(0, Verdict::pending), "check-pending", U, NextStep::repoll},
		{"review failed", set(2, Verdict::failed), "review-failed", X, NextStep::rework},
		{"approval denied", set(3, Verdict::denied), "approval-denied", X, NextStep::rework},
		{"approval pending", set(3, Verdict::pending), "approval-pending", U, NextStep::repoll},
		{"blocker open", set(4, Verdict::open), "blocker-open", X, NextStep::rework},
		{"optional blocker open", [](auto& b) { b.review->items[4].required = false; b.review->items[4].verdict = Verdict::open; }, "blocker-open", X, NextStep::rework},
		{"bypass merge", [](auto& b) { b.review->items.push_back(item("blocker", std::string(kBypassMergeItem), Verdict::open)); }, "review-bypassed", X, NextStep::blocked},
		{"unknown category", [](auto& b) { b.review->items[0].category = "vibe"; }, "item-category-unknown", U, NextStep::blocked},
		{"another PR", [](auto& b) { b.publication->pr_id = "pr-9"; }, "publication-wrong-pr", X, NextStep::blocked},
	});
	auto skipped = proven();
	skipped.review->items[0].verdict = Verdict::not_applicable;
	skipped.review->items.push_back({"check", "nice-to-have", false, Verdict::failed, "review-2", "proof-1"});
	LAPILLI_CHECK(judge_publication(skipped).complete);
}

LAPILLI_TEST("publication: merged, green or half recorded is not published") {
	check_cases({
		{"PR only submitted", [](auto& b) { b.publication.reset(); b.remote.reset(); }, "publication-missing", U, NextStep::repoll},
		{"merged but deferred", [](auto& b) { b.publication->push_state = PushState::pending; b.remote.reset(); }, "publication-pending", U, NextStep::waiting_publication},
		{"deferred and absent is not a conflict", [](auto& b) { b.publication->push_state = PushState::pending; b.remote->relation = Relation::absent; b.remote->tip_sha = kBase; },
			"publication-pending", U, NextStep::waiting_publication},
		{"test merge sha of an open GitHub PR", [](auto& b) { b.publication = PublicationEvidence{}; b.publication->pr_id = "pr-1"; b.publication->merge_commit_sha = kSquash; },
			"publication-unknown", U, NextStep::repoll},
		{"push failed", [](auto& b) { b.publication->push_state = PushState::failed; }, "publication-failed", X, NextStep::rework},
		{"no merge commit", [](auto& b) { b.publication->merge_commit_sha.reset(); }, "merge-commit-missing", U, NextStep::blocked},
		{"no pushed sha", [](auto& b) { b.publication->pushed_sha.reset(); }, "pushed-sha-missing", U, NextStep::blocked},
		{"no integration base", [](auto& b) { b.publication->integration_base_sha.reset(); }, "integration-base-missing", U, NextStep::blocked},
		{"no parent", [](auto& b) { b.publication->merge_parent_sha.reset(); }, "merge-parent-missing", U, NextStep::blocked},
		{"no receipt", [](auto& b) { b.publication->publication_id.reset(); }, "publication-receipt-missing", U, NextStep::blocked},
		{"no time", [](auto& b) { b.publication->pushed_at.reset(); }, "pushed-at-missing", U, NextStep::blocked},
		{"another sha was pushed", [](auto& b) { b.publication->pushed_sha = kLater; }, "pushed-sha-mismatch", X, NextStep::blocked},
		{"parent is not the base", [](auto& b) { b.publication->merge_parent_sha = kLater; }, "merge-parent-mismatch", X, NextStep::blocked},
	});
	//空差分: base の SHA が返り、main に当然含まれている
	auto empty = proven();
	empty.publication->merge_commit_sha = empty.publication->pushed_sha = kBase;
	empty.remote->looked_for_sha = kBase;
	empty.remote->relation = Relation::contains;
	const auto judged = judge_publication(empty);
	LAPILLI_CHECK(!judged.complete && judged.gaps.size() == 1 && judged.has("empty-merge") && judged.gaps[0].kind == U);
}

LAPILLI_TEST("remote: wrong target, stale or unreadable observations do not count") {
	check_cases({
		{"not observed", [](auto& b) { b.remote.reset(); }, "remote-not-observed", U, NextStep::repoll},
		{"same sha in another repo", [](auto& b) { b.remote->repo_id = "repo-2"; }, "wrong-target", X, NextStep::blocked},
		{"same sha on another remote", [](auto& b) { b.remote->remote_id = "remote-2"; }, "wrong-target", X, NextStep::blocked},
		{"same sha on another ref", [](auto& b) { b.remote->ref = "refs/heads/develop"; }, "wrong-target", X, NextStep::blocked},
		{"no proof", [](auto& b) { b.remote->proof.clear(); }, "remote-proof-missing", U, NextStep::repoll},
		{"looked for another commit", [](auto& b) { b.remote->looked_for_sha = b.remote->tip_sha.emplace(kLater); }, "observation-other-commit", U, NextStep::repoll},
		{"observed for another publication", [](auto& b) { b.remote->for_publication_id = "publication-0"; }, "observation-stale", U, NextStep::repoll},
		{"observed before the push", [](auto& b) { b.remote->verified_at = kPushedAt - 1; }, "observation-before-push", U, NextStep::repoll},
		{"exact with another tip", [](auto& b) { b.remote->tip_sha = kLater; }, "observation-inconsistent", X, NextStep::blocked},
		{"contains without a tip", [](auto& b) { b.remote->relation = Relation::contains; b.remote->tip_sha.reset(); }, "observation-inconsistent", X, NextStep::blocked},
		{"absent within the limit", [](auto& b) { b.remote->relation = Relation::absent; b.remote->tip_sha = kLater; }, "remote-absent", U, NextStep::repoll},
		{"unknown", [](auto& b) { b.remote->relation = Relation::unknown; }, "remote-unknown", U, NextStep::blocked},
	});
}

LAPILLI_TEST("after the last repoll, deferred keeps waiting and absent becomes a contradiction") {
	const JudgeOptions exhausted{.repolls_exhausted = true};
	check_cases({
		{"still deferred", [](auto& b) { b.publication->push_state = PushState::pending; b.remote.reset(); }, "publication-pending", U, NextStep::waiting_publication},
		{"still absent", [](auto& b) { b.remote->relation = Relation::absent; b.remote->tip_sha = kLater; }, "published-but-absent", X, NextStep::blocked},
		{"still unknown", [](auto& b) { b.publication->push_state = PushState::unknown; }, "publication-unknown", U, NextStep::blocked},
	}, exhausted);
	//保留のまま上限に達した後で、人が公開した
	LAPILLI_CHECK(judge_publication(proven(), exhausted).complete);
}

LAPILLI_TEST("contradictions are listed first and the strongest next step wins") {
	auto bundle = proven();
	bundle.review->items_complete = false;	//repoll
	bundle.review->items[0].verdict = Verdict::failed;	//rework
	const auto judged = judge_publication(bundle);
	LAPILLI_CHECK_EQ(judged.gaps.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(judged.gaps[0].code, std::string("check-failed"));
	LAPILLI_CHECK(judged.next == NextStep::rework);
}
