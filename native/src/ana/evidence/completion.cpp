// Domain: ana-engine
#include "ana/evidence/completion.hpp"

#include <algorithm>

namespace concordia::ana {

namespace {

//短縮や大文字の SHA は「確かめられた値」に数えない
bool has_commit(const std::optional<std::string>& sha) { return sha && is_commit(*sha); }

class Judge {
public:
	Judge(const PublicationBundle& bundle, const JudgeOptions& options) : bundle_(bundle), options_(options) {}

	CompletionJudgement run() {
		check_target();
		check_transfer();
		check_review();
		check_publication();
		CompletionJudgement out;
		out.complete = gaps_.empty();
		std::ranges::stable_partition(gaps_, [](const EvidenceGap& gap) { return gap.kind == GapKind::contradiction; });
		for (const auto& gap : gaps_) out.next = std::max(out.next.value_or(NextStep::repoll), gap.next);
		out.gaps = std::move(gaps_);
		return out;
	}

private:
	void missing(std::string code, NextStep next, std::string message) { add(std::move(code), GapKind::unconfirmed, next, std::move(message)); }
	void conflict(std::string code, NextStep next, std::string message) { add(std::move(code), GapKind::contradiction, next, std::move(message)); }
	void add(std::string code, GapKind kind, NextStep next, std::string message) {
		if (next == NextStep::repoll && options_.repolls_exhausted) next = NextStep::blocked;
		gaps_.push_back({std::move(code), kind, next, std::move(message)});
	}

	void check_target() {
		const auto& t = bundle_.target;
		if (!is_id(bundle_.work_id) || !is_id(t.target_id) || !is_id(t.repo_id) || !is_text(t.repo) || !is_id(t.remote_id) || !t.remote_ref.starts_with("refs/heads/")) {
			missing("target-unfixed", NextStep::blocked, "work に公開の対象 (repo・remote・完全な ref) が固定されていない");
		}
	}

	//完了条件 1 のうち搬送
	void check_transfer() {
		if (!bundle_.transfer) return missing("transfer-receipt-missing", NextStep::blocked, "搬送受領証が無い");
		const auto& t = *bundle_.transfer;
		if (!is_id(t.receipt_id) || !is_id(t.change_id) || !is_hash(t.artifact_hash) || !is_id(t.route_id) || !is_id(t.receiver_id) || !is_text(t.local_ref) ||
			!is_commit(t.cloud_head_sha) || !is_commit(t.local_head_sha) || t.received_at <= 0) {
			missing("transfer-receipt-incomplete", NextStep::blocked, "搬送受領証の必須項目が欠けている");
		}
		if (t.work_id != bundle_.work_id) conflict("transfer-wrong-work", NextStep::blocked, "搬送受領証が別の work のもの");
		if (t.repo_id != bundle_.target.repo_id) conflict("transfer-wrong-repo", NextStep::blocked, "搬送受領証の repo が対象と違う");
		if (!t.clean) conflict("transfer-not-clean", NextStep::blocked, "受け入れた作業ツリーが clean でない");
		if (t.cloud_head_sha != t.local_head_sha) conflict("transfer-head-mismatch", NextStep::blocked, "Cloud の成果と登録先の ref の SHA が違う");
		if (bundle_.review && bundle_.review->submitted_head_sha != t.local_head_sha) {
			conflict("submitted-head-mismatch", NextStep::blocked, "提出時の SHA が搬送受領証の SHA と違う (受領後に ref が動いた)");
		}
	}

	//完了条件 1 の審査との結び付きと、条件 2 の審査の結果
	void check_review() {
		if (!bundle_.review) return missing("review-missing", NextStep::repoll, "審査の証跡が無い");
		const auto& r = *bundle_.review;
		if (!is_id(r.pr_id) || !is_id(r.review_revision) || !is_id(r.plan_ref) || !is_commit(r.submitted_head_sha) || !is_commit(r.reviewed_head_sha)) {
			missing("review-incomplete", NextStep::blocked, "審査の証跡の必須項目 (PR・審査版・計画・HEAD) が欠けている");
		}
		if (r.reviewed_head_sha != r.submitted_head_sha && !(r.head_lineage_proof && is_id(*r.head_lineage_proof))) {
			conflict("reviewed-head-moved", NextStep::rework, "審査済みの HEAD が提出時と違い、審査側が同等と認めた根拠も無い");
		}
		if (!r.items_complete) missing("review-items-incomplete", NextStep::repoll, "審査の項目を欠けなく読めていない");
		for (const char* category : {"check", "review"}) {
			if (std::ranges::none_of(r.items, [category](const ReviewItem& item) { return item.category == category && item.required; })) {
				missing(std::string(category) + "-result-missing", NextStep::repoll, std::string("必須の ") + category + " の結果が 1 件も無い");
			}
		}
		for (const auto& item : r.items) {
			//未解決の blocker は必須の印に関わらず残せない
			if (item.required || item.category == "blocker") check_item(item, r.review_revision);
		}
	}

	void check_item(const ReviewItem& item, const std::string& revision) {
		const std::string label = item.category + " " + item.name + ": ";
		if (item.revision != revision) return conflict("item-stale", NextStep::rework, label + "別の審査版の結果");
		if (!is_id(item.proof)) missing("item-proof-missing", NextStep::blocked, label + "根拠への参照が無い");
		//適用外は、審査側の計画の根拠 (proof) と組で認める
		if (item.verdict == Verdict::not_applicable) return;
		if (item.category == "check" || item.category == "review") {
			if (item.verdict == Verdict::passed) return;
			if (item.verdict == Verdict::failed) return conflict(item.category + "-failed", NextStep::rework, label + "不合格");
			return missing(item.category + "-pending", NextStep::repoll, label + "結果がまだ無い");
		}
		if (item.category == "approval") {
			if (item.verdict == Verdict::approved) return;
			if (item.verdict == Verdict::denied) return conflict("approval-denied", NextStep::rework, label + "許可されなかった");
			return missing("approval-pending", NextStep::repoll, label + "必要な許可がまだ無い");
		}
		if (item.category == "blocker") {
			if (item.verdict == Verdict::resolved) return;
			if (item.name == kBypassMergeItem) return conflict("review-bypassed", NextStep::blocked, "審査を迂回したマージは通常経路の完了に数えない");
			return conflict("blocker-open", NextStep::rework, label + "未解決");
		}
		missing("item-category-unknown", NextStep::blocked, label + "知らない区分");
	}

	//完了条件 2 の公開と、C8
	void check_publication() {
		if (!bundle_.publication) return missing("publication-missing", NextStep::repoll, "公開の記録が無い");
		const auto& p = *bundle_.publication;
		if (bundle_.review && p.pr_id != bundle_.review->pr_id) conflict("publication-wrong-pr", NextStep::blocked, "公開の記録が審査した PR のものでない");
		const std::string why = p.reason.empty() ? std::string() : " (" + p.reason + ")";
		//公開の前は、merge commit や remote の値があっても公開の証拠として読まない
		switch (p.push_state) {
		case PushState::pending: return missing("publication-pending", NextStep::waiting_publication, "公開が保留されている" + why);
		case PushState::failed: return conflict("publication-failed", NextStep::rework, "公開が失敗した" + why);
		case PushState::unknown: return missing("publication-unknown", NextStep::repoll, "公開の状態を確かめられない" + why);
		case PushState::published: break;
		}
		if (!has_commit(p.merge_commit_sha)) missing("merge-commit-missing", NextStep::blocked, "公開した squash の SHA が無い");
		if (!has_commit(p.pushed_sha)) missing("pushed-sha-missing", NextStep::blocked, "push した SHA が無い");
		if (!has_commit(p.integration_base_sha)) missing("integration-base-missing", NextStep::blocked, "統合時の base の SHA が無い");
		if (!has_commit(p.merge_parent_sha)) missing("merge-parent-missing", NextStep::blocked, "squash の親の SHA が無い");
		if (!p.publication_id || !is_id(*p.publication_id)) missing("publication-receipt-missing", NextStep::blocked, "公開受領証が無い");
		if (!p.pushed_at) missing("pushed-at-missing", NextStep::blocked, "公開の記録の時刻が無い");
		if (has_commit(p.merge_commit_sha) && has_commit(p.pushed_sha) && *p.pushed_sha != *p.merge_commit_sha) {
			conflict("pushed-sha-mismatch", NextStep::blocked, "push した SHA が squash と違う");
		}
		if (has_commit(p.merge_commit_sha) && p.merge_commit_sha == p.integration_base_sha) {
			//base の SHA がそのまま返った: 内容が載った commit とその公開記録が取れるまで未確認
			missing("empty-merge", NextStep::blocked, "差分が空で、この PR の squash が作られていない");
		} else if (has_commit(p.merge_parent_sha) && has_commit(p.integration_base_sha) && *p.merge_parent_sha != *p.integration_base_sha) {
			conflict("merge-parent-mismatch", NextStep::blocked, "squash の親が統合時の base でない");
		}
		check_remote(p);
	}

	//完了条件 3
	void check_remote(const PublicationEvidence& p) {
		if (!bundle_.remote) return missing("remote-not-observed", NextStep::repoll, "公開の後の remote をまだ観測していない");
		const auto& o = *bundle_.remote;
		const auto& t = bundle_.target;
		if (o.repo_id != t.repo_id || o.remote_id != t.remote_id || o.ref != t.remote_ref) {
			//SHA が一致していても、対象の不一致を優先する
			return conflict("wrong-target", NextStep::blocked, "観測した repo・remote・ref が work に固定した対象と違う");
		}
		if (!is_id(o.proof) || o.verified_at <= 0) missing("remote-proof-missing", NextStep::repoll, "観測の記録への参照か時刻が無い");
		if (p.merge_commit_sha && o.looked_for_sha != *p.merge_commit_sha) return missing("observation-other-commit", NextStep::repoll, "別の commit を探した観測");
		if (p.publication_id && o.for_publication_id != *p.publication_id) {
			return missing("observation-stale", NextStep::repoll, "この公開記録を入力にした照会の観測でない");
		}
		//因果は公開受領証で示す。時刻は、明らかに古い観測を落とす補助
		if (p.pushed_at && o.verified_at < *p.pushed_at) return missing("observation-before-push", NextStep::repoll, "観測が公開の記録より古い");
		switch (o.relation) {
		case Relation::exact:
			if (!has_commit(o.tip_sha) || *o.tip_sha != o.looked_for_sha) conflict("observation-inconsistent", NextStep::blocked, "exact なのに観測した先端が squash と違う");
			return;
		case Relation::contains:
			if (!has_commit(o.tip_sha) || *o.tip_sha == o.looked_for_sha) conflict("observation-inconsistent", NextStep::blocked, "contains なのに観測した先端の SHA が合わない");
			return;
		case Relation::absent:
			if (options_.repolls_exhausted) conflict("published-but-absent", NextStep::blocked, "公開済みの記録と、remote に無いという実測が矛盾している (push は重ねない)");
			else missing("remote-absent", NextStep::repoll, "remote の対象 ref にまだ含まれていない");
			return;
		case Relation::unknown: break;
		}
		missing("remote-unknown", NextStep::blocked, "remote に含まれるかを確かめられない");
	}

	const PublicationBundle& bundle_;
	const JudgeOptions& options_;
	std::vector<EvidenceGap> gaps_;
};

} // namespace

bool CompletionJudgement::has(std::string_view code) const { return std::ranges::contains(gaps, code, &EvidenceGap::code); }

CompletionJudgement judge_publication(const PublicationBundle& bundle, const JudgeOptions& options) { return Judge(bundle, options).run(); }

std::string_view name_of(GapKind value) { return value == GapKind::unconfirmed ? "unconfirmed" : "contradiction"; }
std::string_view name_of(NextStep value) {
	switch (value) {
	case NextStep::repoll: return "repoll";
	case NextStep::waiting_publication: return "waiting-publication";
	case NextStep::rework: return "rework";
	case NextStep::blocked: return "blocked";
	}
	return "?";
}

} // namespace concordia::ana
