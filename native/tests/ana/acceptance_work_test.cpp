// Domain: ana-engine
// 受入 (QA): 実装ワークの完了 (共通 IF 案 §8.5・§11.3、P0-4 の反証用入力、縦断ケース 5)。
// 変更を作る → 審査に出す → 公開を確かめる、のフローを run ごと動かし、証跡は evidence/completion の判定に通す。
#include "ana/acceptance/rig.hpp"

using namespace concordia::ana;
using namespace concordia::ana::acceptance;
using C = DecisionChoice;
using R = RunStatus;

namespace {

const std::string kHead(40, '1');
const std::string kBase(40, '2');
const std::string kSquash(40, '3');
const std::string kLater(40, '4');
const std::string kOther(40, '5');
constexpr std::int64_t kPushedAt = 1'900'000'100'000;

const PublicationTarget kTarget{"target-main", "repo-7", "guild/garden", "remote-7", "refs/heads/main"};

class Yard {
public:
	Rig rig{input("flow-change")};
	Run run;
	JudgeOptions judge;

	Yard() {
		rig.gate = [this](const PublicationBundle& bundle) {
			const auto out = judge_publication(bundle, judge);
			GateVerdict verdict;
			verdict.complete = out.complete;
			verdict.next = out.next && *out.next <= NextStep::waiting_publication ? GateVerdict::Next::wait : GateVerdict::Next::blocked;
			for (const auto& gap : out.gaps) verdict.message += gap.code + " ";
			return verdict;
		};
		rig.boot();
		rig.sites["forge"]->behave = [this](const ExecuteRequest& r) {
			return std::optional(rig.sites["forge"]->good(r, "produced", {{"change", "chg-1"}, {"head", kHead}}));
		};
		rig.sites["lane"]->behave = [this](const ExecuteRequest& r) {
			return std::optional(rig.sites["lane"]->good(r, "submitted", {{"pr", "pr-1"}, {"review", "rv-1"}}, Effect::committed));
		};
		auto request = rig.request("k1", "order-1");
		request.publication = kTarget;
		run = rig.start(request);
	}
	Site& lane() { return *rig.sites.at("lane"); }
	//人が版を確かめて審査に出し、公開の証跡を待つ所まで。早く取れる証跡 (搬送・審査) は先に入れておける
	void submit(const std::optional<PublicationBundle>& known = std::nullopt) {
		rig.drive();
		if (known) {
			auto early = *known;
			early.publication.reset();
			early.remote.reset();
			LAPILLI_CHECK(give(early));
		}
		LAPILLI_CHECK_EQ(rig.card(run.id).role, std::string("merger"));
		rig.allow(run.id);
		rig.drive();
		LAPILLI_CHECK_EQ(now().state, std::string("published"));
	}
	Run now() { return rig.run(run.id); }
	//全部の証跡が揃って一致した束
	PublicationBundle proof(const std::string& head = kHead) const {
		const auto item = [](std::string category, std::string name, Verdict verdict) {
			return ReviewItem{std::move(category), std::move(name), true, verdict, "rv-1", "log-1"};
		};
		PublicationBundle out;
		out.work_id = run.work;
		out.target = kTarget;
		out.transfer = TransferReceipt{"tr-1", run.work, "chg-1", std::string(64, 'c'), "route-1", "receiver-1", "repo-7",
			"refs/heads/chg-1", head, head, true, kPushedAt - 9000};
		out.review = ReviewEvidence{"pr-1", "rv-1", head, head, std::nullopt, "plan-1",
			{item("check", "tests", Verdict::passed), item("review", "reader", Verdict::passed),
				item("approval", "owner", Verdict::approved), item("blocker", "note", Verdict::resolved)}, true};
		out.publication = PublicationEvidence{"pr-1", PushState::published, kSquash, kSquash, kBase, kBase, "pub-1", kPushedAt, ""};
		out.remote = RemoteObservation{"repo-7", "remote-7", "refs/heads/main", kSquash, kSquash, "pub-1", Relation::exact, kPushedAt + 500, "obs-1"};
		return out;
	}
	bool give(const PublicationBundle& bundle) { return !rig.engine->add_evidence(run.work, to_json(bundle)).has_value(); }
};

struct Case {
	std::string name;
	std::function<void(PublicationBundle&)> twist;
};

//どの束でも完了にならず、審査への提出も重ねない。そのあと正しい証跡が揃えば完了できる
void never_completes(const std::vector<Case>& cases) {
	for (const auto& c : cases) {
		Yard yard;
		yard.submit();
		auto bundle = yard.proof();
		c.twist(bundle);
		(void)yard.give(bundle);
		for (int i = 0; i < 3; ++i) yard.rig.pass(60000);
		(void)yard.rig.engine->recheck(yard.run.id, kNagi);
		const auto run = yard.now();
		if (run.status != R::waiting_person && run.status != R::blocked) throw lapilli::test::Failure(c.name + ": " + std::string(name_of(run.status)));
		if (run.message.empty()) throw lapilli::test::Failure(c.name + ": 理由が無い");
		if (yard.lane().called.size() != 1) throw lapilli::test::Failure(c.name + ": 提出を重ねた");
		yard.rig.audit();
		yard.give(yard.proof());
		(void)yard.rig.engine->recheck(yard.run.id, kNagi);
		if (yard.now().status != R::completed) throw lapilli::test::Failure(c.name + ": 証跡が揃っても完了しない: " + yard.now().message);
	}
}

}

LAPILLI_TEST("case 5: submission, review and merge alone are not the end; the full proof is") {
	Yard yard;
	yard.submit(yard.proof());
	LAPILLI_CHECK(yard.now().status == R::waiting_person);
	yard.rig.audit();
	LAPILLI_CHECK(yard.give(yard.proof()));
	LAPILLI_CHECK(yard.now().status == R::completed);
	LAPILLI_CHECK_EQ(yard.rig.count(yard.run.id, "run.completed"), std::int64_t{1});
	//完了の後で履歴が置き換わっても、完了は取り消さない
	auto gone = yard.proof();
	gone.remote->relation = Relation::absent;
	gone.remote->tip_sha = kOther;
	(void)yard.give(gone);
	yard.rig.pass(60000);
	LAPILLI_CHECK(yard.now().status == R::completed);
	yard.rig.audit();
}

LAPILLI_TEST("the four pieces complete the work once, whatever order they come in") {
	std::vector<int> order{0, 1, 2, 3};
	do {
		Yard yard;
		yard.submit();
		const auto all = yard.proof();
		for (std::size_t i = 0; i < order.size(); ++i) {
			LAPILLI_CHECK(yard.now().status != R::completed);
			PublicationBundle part;
			part.work_id = all.work_id;
			part.target = all.target;
			if (order[i] == 0) part.transfer = all.transfer;
			if (order[i] == 1) part.review = all.review;
			if (order[i] == 2) part.publication = all.publication;
			if (order[i] == 3) part.remote = all.remote;
			LAPILLI_CHECK(yard.give(part));
			LAPILLI_CHECK(yard.give(part));	//同じ物が重ねて届く
			if (yard.now().status == R::blocked) (void)yard.rig.engine->recheck(yard.run.id, kNagi);
		}
		LAPILLI_CHECK(yard.now().status == R::completed);
		LAPILLI_CHECK_EQ(yard.rig.count(yard.run.id, "run.completed"), std::int64_t{1});
		yard.rig.audit();
	} while (std::ranges::next_permutation(order).found);
}

LAPILLI_TEST("one missing piece at a time keeps the work open") {
	never_completes({
		{"no transfer", [](auto& b) { b.transfer.reset(); }},
		{"no review", [](auto& b) { b.review.reset(); }},
		{"no publication", [](auto& b) { b.publication.reset(); }},
		{"no remote", [](auto& b) { b.remote.reset(); }},
		{"artifact hash", [](auto& b) { b.transfer->artifact_hash.clear(); }},
		{"receipt id", [](auto& b) { b.transfer->receipt_id.clear(); }},
		{"receiver", [](auto& b) { b.transfer->receiver_id.clear(); }},
		{"route", [](auto& b) { b.transfer->route_id.clear(); }},
		{"local ref", [](auto& b) { b.transfer->local_ref.clear(); }},
		{"cloud head", [](auto& b) { b.transfer->cloud_head_sha.clear(); }},
		{"received at", [](auto& b) { b.transfer->received_at = 0; }},
		{"clean", [](auto& b) { b.transfer->clean = false; }},
		{"review revision", [](auto& b) { b.review->review_revision.clear(); }},
		{"reviewed head", [](auto& b) { b.review->reviewed_head_sha.clear(); }},
		{"plan", [](auto& b) { b.review->plan_ref.clear(); }},
		{"items unread", [](auto& b) { b.review->items_complete = false; }},
		{"no test result", [](auto& b) { b.review->items.erase(b.review->items.begin()); }},
		{"no review result", [](auto& b) { b.review->items.erase(b.review->items.begin() + 1); }},
		{"test pending", [](auto& b) { b.review->items[0].verdict = Verdict::pending; }},
		{"test proof", [](auto& b) { b.review->items[0].proof.clear(); }},
		{"approval pending", [](auto& b) { b.review->items[2].verdict = Verdict::pending; }},
		{"blocker open", [](auto& b) { b.review->items[3].verdict = Verdict::open; }},
		{"merge commit", [](auto& b) { b.publication->merge_commit_sha.reset(); }},
		{"pushed sha", [](auto& b) { b.publication->pushed_sha.reset(); }},
		{"integration base", [](auto& b) { b.publication->integration_base_sha.reset(); }},
		{"merge parent", [](auto& b) { b.publication->merge_parent_sha.reset(); }},
		{"publication id", [](auto& b) { b.publication->publication_id.reset(); }},
		{"pushed at", [](auto& b) { b.publication->pushed_at.reset(); }},
		{"tip", [](auto& b) { b.remote->tip_sha.reset(); }},
		{"observation proof", [](auto& b) { b.remote->proof.clear(); }},
		{"observed at", [](auto& b) { b.remote->verified_at = 0; }},
		{"relation", [](auto& b) { b.remote->relation = Relation::unknown; }},
	});
}

LAPILLI_TEST("counterexample 1: a hand-over of another work, repo or commit") {
	never_completes({
		{"receipt of another work", [](auto& b) { b.transfer->work_id = "work-other"; }},
		{"receipt of another repo", [](auto& b) { b.transfer->repo_id = "repo-8"; }},
		{"cloud and local differ", [](auto& b) { b.transfer->cloud_head_sha = kOther; }},
		{"ref moved after the receipt", [](auto& b) { b.review->submitted_head_sha = b.review->reviewed_head_sha = kOther; }},
		{"the whole bundle names another work", [](auto& b) { b.work_id = b.transfer->work_id = "work-other"; }},
		{"the whole bundle names another target", [](auto& b) { b.target.remote_ref = b.remote->ref = "refs/heads/side"; }},
	});
}

LAPILLI_TEST("counterexample 2: merged, but not published where it should be") {
	never_completes({
		{"held back", [](auto& b) { b.publication->push_state = PushState::pending; }},
		{"push failed", [](auto& b) { b.publication->push_state = PushState::failed; }},
		{"cannot tell", [](auto& b) { b.publication->push_state = PushState::unknown; }},
		{"another PR's publication", [](auto& b) { b.publication->pr_id = "pr-2"; }},
		{"pushed something else", [](auto& b) { b.publication->pushed_sha = kOther; }},
		{"another remote", [](auto& b) { b.remote->remote_id = "remote-8"; }},
		{"another repo", [](auto& b) { b.remote->repo_id = "repo-8"; }},
		{"another ref", [](auto& b) { b.remote->ref = "refs/heads/release"; }},
		{"absent", [](auto& b) { b.remote->relation = Relation::absent; b.remote->tip_sha = kOther; }},
		{"looked before the push", [](auto& b) { b.remote->verified_at = kPushedAt - 1; }},
		{"looked for another publication", [](auto& b) { b.remote->for_publication_id = "pub-0"; }},
		{"exact with another tip", [](auto& b) { b.remote->tip_sha = kOther; }},
		{"nothing left to merge", [](auto& b) {
			b.publication->merge_commit_sha = b.publication->pushed_sha = kBase;
			b.remote->tip_sha = kBase;
			b.remote->looked_for_sha = kBase;
		}},
		{"squash on another base", [](auto& b) { b.publication->merge_parent_sha = kOther; }},
	});
}

LAPILLI_TEST("counterexample 3: the content moved after a person or a reviewer agreed") {
	never_completes({
		{"head moved after the review", [](auto& b) { b.review->reviewed_head_sha = kOther; }},
		{"results of an older revision", [](auto& b) { b.review->review_revision = "rv-2"; }},
		{"approval of an older revision", [](auto& b) {
			for (auto& item : b.review->items) item.revision = b.review->review_revision = "rv-2";
			b.review->items[2].revision = "rv-1";
		}},
		{"review went round the rules", [](auto& b) { b.review->items[3].name = "bypass-merge"; b.review->items[3].verdict = Verdict::open; }},
	});
	//許可した後、出す前に対象の版が変わる
	Yard yard;
	yard.rig.drive();
	const auto old = yard.rig.card(yard.run.id);
	yard.rig.answer(old, C::allow);
	yard.rig.policy.rev = "2";
	yard.rig.boot();
	yard.rig.drive();
	LAPILLI_CHECK(yard.lane().called.empty());
	LAPILLI_CHECK_EQ(yard.rig.card(yard.run.id).rev, old.rev + 1);
	yard.rig.audit();
}

LAPILLI_TEST("later commits on main still count; a held publication waits without a limit and is not pushed again") {
	Yard yard;
	yard.submit(yard.proof());
	auto held = yard.proof();
	held.publication->push_state = PushState::pending;
	held.remote.reset();
	yard.give(held);
	yard.judge.repolls_exhausted = true;
	for (int i = 0; i < 5; ++i) yard.rig.pass(86400000);
	LAPILLI_CHECK(yard.now().status == R::waiting_person);	//出版待ちは blocked にしない
	auto done = yard.proof();
	done.remote->relation = Relation::contains;
	done.remote->tip_sha = kLater;
	yard.give(done);
	LAPILLI_CHECK(yard.now().status == R::completed);
	LAPILLI_CHECK_EQ(yard.lane().called.size(), std::size_t{1});
	yard.rig.audit();

	//公開済みという記録と実測の矛盾は、上限の後に人へ渡す
	Yard torn;
	torn.submit(torn.proof());
	torn.judge.repolls_exhausted = true;
	auto absent = torn.proof();
	absent.remote->relation = Relation::absent;
	absent.remote->tip_sha = kOther;
	torn.give(absent);
	LAPILLI_CHECK(torn.now().status == R::blocked);
	LAPILLI_CHECK_EQ(torn.lane().called.size(), std::size_t{1});
	torn.rig.audit();
}

LAPILLI_TEST("Cc stopped around the publication completes once and submits once") {
	std::int64_t tried = 0;
	for (const bool after : {false, true}) {
		//止まらなくなるまで、全部の取引で試す
		for (std::int64_t n = 1;; ++n) {
			Yard yard;
			auto early = yard.proof();
			early.publication.reset();
			early.remote.reset();
			yard.give(early);
			(after ? yard.rig.store.die_after : yard.rig.store.die_before).insert(yard.rig.store.count + n);
			bool stopped = false;
			for (int round = 0; round < 40 && !is_terminal(yard.now().status); ++round) {
				try {
					yard.rig.tend(yard.run.id);
					if (yard.now().state == "published") yard.give(yard.proof());
				} catch (const Crash&) {
					stopped = true;
					yard.rig.boot(false);
				}
				yard.rig.audit();
				yard.rig.clock += 2500;
			}
			LAPILLI_CHECK(yard.now().status == R::completed);
			LAPILLI_CHECK_EQ(yard.lane().committed(), 1);
			LAPILLI_CHECK_EQ(yard.rig.count(yard.run.id, "run.completed"), std::int64_t{1});
			if (!stopped) break;
			++tried;
		}
	}
	LAPILLI_CHECK(tried >= 16);
}

LAPILLI_TEST("an implementation flow needs a fixed target") {
	Rig rig(input("flow-change"));
	LAPILLI_CHECK(!rig.engine->start(rig.request("k1", "order-1")).has_value());
	//判定の口が無ければ、証跡が揃っても完了にしない
	auto request = rig.request("k2", "order-2");
	request.publication = kTarget;
	const auto id = rig.start(request).id;
	rig.sites["forge"]->behave = [&](const ExecuteRequest& r) { return std::optional(rig.sites["forge"]->good(r, "produced", {{"change", "chg-1"}, {"head", kHead}})); };
	rig.sites["lane"]->behave = [&](const ExecuteRequest& r) {
		return std::optional(rig.sites["lane"]->good(r, "submitted", {{"pr", "pr-1"}, {"review", "rv-1"}}, Effect::committed));
	};
	rig.settle(id, 20);
	LAPILLI_CHECK(rig.run(id).status == R::blocked);
}

//--- 実装の後に見つかった食い違い (直したので、戻らないことを見る)

//共通 IF 案 §5.2・§8.5.3 の 1、P0-4: Cloud 成果の SHA ＝ 搬送した SHA ＝ 提出時の SHA。人が許可した版と違う変更の証跡で完了しない
LAPILLI_TEST("proof for a head other than the one the person approved does not complete the work") {
	Yard yard;
	yard.submit(yard.proof(kOther));
	LAPILLI_CHECK_EQ(yard.lane().called.at(0).args.at("head").get<std::string>(), kHead);
	yard.give(yard.proof(kOther));	//束の中では揃っているが、この run が作って出した版ではない
	LAPILLI_CHECK(yard.now().status != R::completed);
}
LAPILLI_TEST("proof for a change other than the one the run produced does not complete the work") {
	Yard yard;
	auto other = yard.proof();
	other.transfer->change_id = "chg-2";
	other.review->pr_id = other.publication->pr_id = "pr-2";	//run が受け取った PR は pr-1
	yard.submit(other);
	yard.give(other);
	LAPILLI_CHECK(yard.now().status != R::completed);
}
//共通 IF 案 §8.5.3 の末尾: 中止を依頼した場合は、未決の公開を必ず照合する
LAPILLI_TEST("a stop while the publication is undecided waits for its end") {
	Yard yard;
	yard.submit(yard.proof());
	auto held = yard.proof();
	held.publication->push_state = PushState::pending;
	held.remote.reset();
	yard.give(held);
	LAPILLI_CHECK(yard.rig.engine->cancel(yard.run.id, kNagi, "stop").has_value());
	yard.rig.drive();
	LAPILLI_CHECK(!is_terminal(yard.now().status));
	yard.give(yard.proof());	//取消は間に合わず、公開された
	yard.rig.drive();
	LAPILLI_CHECK(yard.now().status == R::completed);
}
//共通 IF 案 §7.1: 停止中の確認済み結果は再開時に一度だけ消費する
LAPILLI_TEST("proof that arrived during a pause is used on resume") {
	Yard yard;
	yard.submit(yard.proof());
	LAPILLI_CHECK(yard.rig.engine->pause(yard.run.id, kNagi).has_value());
	yard.give(yard.proof());
	LAPILLI_CHECK(yard.now().status == R::paused);
	LAPILLI_CHECK(yard.rig.engine->resume(yard.run.id, kNagi).has_value());
	for (int i = 0; i < 5; ++i) yard.rig.pass(60000);
	LAPILLI_CHECK(yard.now().status == R::completed);
}
