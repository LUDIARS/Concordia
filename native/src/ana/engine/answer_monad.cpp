// Domain: ana-engine
#include "ana/engine/answer_monad.hpp"

#include "ana/contract/state.hpp"

#include <algorithm>

namespace concordia::ana::monad {

namespace {

Decision settled(Decision decision, DecisionStatus status, std::optional<DecisionChoice> choice, const std::string& by, std::int64_t at) {
	decision.status = status;
	decision.choice = choice;
	decision.settled_by = by;
	decision.settled_at = at;
	return decision;
}

//開いた時と違う物。同じなら空
std::string changed(const Question& seen, const Decision& decision) {
	const auto& step = seen.run.step;
	if (decision.task_revision != seen.task_revision) return "タスクの対象版";
	if (decision.policy_rev != seen.policy_rev) return "運用の規則の版";
	if (decision.role != seen.role) return "役割";
	if (decision.pin != step.pin || decision.input_hash != step.input_hash) return "頼む内容";
	if (decision.idem != step.idem || decision.attempt != step.attempt) return "試行";
	return {};
}

Decision asked_again(const Question& seen, const Decision& before, std::int64_t at) {
	Decision next;
	next.id = before.id;
	next.rev = before.rev + 1;
	next.work = seen.run.work;
	next.run = seen.run.id;
	next.tenant = seen.run.tenant;
	next.project = seen.run.project;
	next.step = seen.run.step.id;
	next.state_revision = seen.run.state_revision;
	next.role = seen.role;
	next.command = seen.state.decision->command;
	next.reason = seen.state.decision->reason;
	next.task_revision = seen.task_revision;
	next.pin = seen.run.step.pin;
	next.input_hash = seen.run.step.input_hash;
	next.policy_rev = seen.policy_rev;
	next.attempt = seen.run.step.attempt;
	next.idem = seen.run.step.idem;
	next.created_at = at;
	next.expires_at = at + seen.state.decision->expires_ms;
	return next;
}

} // namespace

Weighed weigh(const Question& seen, const Reply& reply, const Rights& rights, const Time& time) {
	const auto say = [](AnswerOutcome outcome, std::string message, std::optional<Decision> next = {}, std::optional<Decision> again = {}) {
		return Weighed{outcome, std::move(message), std::move(next), std::move(again)};
	};
	if (seen.versions.empty()) return say(AnswerOutcome::not_found, "判断が無い");
	const auto asked = std::ranges::find(seen.versions, reply.rev, &Decision::rev);
	const auto& decision = asked == seen.versions.end() ? seen.versions.back() : *asked;
	const auto& run = seen.run;
	if (!reply.person.verified) return say(AnswerOutcome::unverified, "本人と確かめられない回答では決められない。Web から答える");
	if (reply.choice == DecisionChoice::request_cancel) {
		if (!rights.may_operate && !rights.may_decide) return say(AnswerOutcome::forbidden, "この人はこの run を取り消せない");
		return is_terminal(run.status) ? say(AnswerOutcome::stale, "この run は終わっている") : say(AnswerOutcome::cancelling, "取消を受け付けた");
	}
	if (!rights.may_decide) return say(AnswerOutcome::forbidden, "この判断の役割ではない: " + decision.role);
	if (asked == seen.versions.end()) return say(AnswerOutcome::superseded, "判断の版が違う");

	const auto verdict = judge_answer({.status = decision.status, .choice = reply.choice, .settled_choice = decision.choice, .same_person = decision.settled_by == reply.person.id,
		.past_expiry = time.now_ms >= decision.expires_at});
	if (verdict == AnswerVerdict::replay) return say(AnswerOutcome::replayed, "同じ回答を受けている");
	if (verdict == AnswerVerdict::conflict) return say(AnswerOutcome::conflict, "別の回答を受けている");
	if (verdict == AnswerVerdict::not_open) return say(decision.status == DecisionStatus::expired ? AnswerOutcome::expired : AnswerOutcome::superseded, "この版ではもう答えられない");
	if (run.status != RunStatus::waiting_person || run.cancel || run.step.id != decision.step || run.state_revision != decision.state_revision) {
		return say(AnswerOutcome::stale, run.cancel ? "取消中" : run.status == RunStatus::paused ? "一時停止中" : "run が先に進んでいる");
	}
	if (verdict == AnswerVerdict::expire) return say(AnswerOutcome::expired, "期限を過ぎている", settled(decision, DecisionStatus::expired, std::nullopt, {}, time.now_ms));
	if (verdict == AnswerVerdict::keep_open) return say(AnswerOutcome::held, "保留のまま残した");
	if (verdict == AnswerVerdict::deny) return say(AnswerOutcome::denied, "拒否を受け付けた", settled(decision, DecisionStatus::denied, DecisionChoice::deny, reply.person.id, time.now_ms));
	if (const auto what = changed(seen, decision); !what.empty()) {
		auto old = decision;
		old.status = DecisionStatus::superseded;
		if (!old.settled_at) old.settled_at = time.now_ms;
		return say(AnswerOutcome::superseded, what + "が変わったので、新しい版で聞き直す", old, asked_again(seen, old, time.now_ms));
	}
	auto next = settled(decision, DecisionStatus::consumed, DecisionChoice::allow, reply.person.id, time.now_ms);
	next.approval = seen.approval_id;
	return say(AnswerOutcome::allowed, "許可を受け付けた", std::move(next));
}

std::optional<Decision> retire(const Decision& own, const Run& run) {
	if (own.status != DecisionStatus::open || run.step.decision != own.key() || !is_terminal(run.status)) return std::nullopt;
	auto next = own;
	next.status = DecisionStatus::superseded;
	next.settled_at = run.finished_at;
	return next;
}

std::optional<Approval> grant(const Question& seen, const Weighed& weighed, const Time& time) {
	if (!weighed.next || weighed.next->status != DecisionStatus::consumed) return std::nullopt;
	const auto& decision = *weighed.next;
	//サービスに頼まない工程では、許可そのものが結論なので、作った時に使い終わる
	return Approval{decision.approval, decision.key(), decision.settled_by, {}, decision.expires_at, seen.state.ask ? Approval::State::ready : Approval::State::used, time.now_ms};
}

std::optional<Move> follow(const Question& seen, const Weighed& weighed) {
	if (weighed.again) return Move{RunStatus::waiting_person, {}, false};
	if (!weighed.next) return std::nullopt;
	const auto to = [&](const char* outcome) { return Move{RunStatus::running, seen.state.result.at(outcome), false}; };
	switch (weighed.next->status) {
	case DecisionStatus::expired: return to("expired");
	case DecisionStatus::denied: return to("denied");
	case DecisionStatus::consumed: return seen.state.ask ? Move{RunStatus::running, {}, true} : to("approved");
	default: return std::nullopt;
	}
}

} // namespace concordia::ana::monad
