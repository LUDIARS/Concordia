// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 5. 組み込みと設定 / 5.2 誰が何をできるか
//人の判断: 開く・答える・置き換える・期限切れ、許可の消費 (共通 IF 案 §5.2.1、提案 C1〜C6)
#include "ana/engine/engine.hpp"

#include <algorithm>

namespace concordia::ana {

namespace {

void settle_decision(Decision& decision, DecisionStatus status, std::optional<DecisionChoice> choice, const std::string& by, std::int64_t at) {
	decision.status = status;
	decision.choice = choice;
	decision.settled_by = by;
	decision.settled_at = at;
}

//次の試行を送ってよい時刻 (フローの待ちと、提供者が求めた待ちの長い方)
std::int64_t retry_at(const FlowState& state, const Kick& before) {
	if (!before.result || !before.result->error) return 0;
	return before.result->finished_at + std::max(state.retry ? state.retry->backoff_ms : 0, before.result->error->retry_after_ms.value_or(0));
}

} // namespace

void Engine::open_decision(LedgerTx& tx, Run& run, const FlowState& state, const Decision* before) {
	const auto action = run.step.pin ? deps_.services.action(*run.step.pin) : nullptr;
	const auto work = ledger::work(tx, run.work);
	Decision decision;
	decision.id = before == nullptr ? deps_.new_id("dec") : before->id;
	decision.rev = before == nullptr ? 1 : before->rev + 1;
	decision.work = run.work;
	decision.run = run.id;
	decision.tenant = run.tenant;
	decision.project = run.project;
	decision.step = run.step.id;
	decision.state_revision = run.state_revision;
	decision.role = approval_need(state, action.get()).role;
	decision.command = state.decision->command;
	decision.reason = state.decision->reason;
	decision.task_revision = work->basis ? work->basis->revision : "";
	decision.pin = run.step.pin;
	decision.input_hash = run.step.input_hash;
	decision.policy_rev = deps_.policy.rev;
	decision.attempt = run.step.attempt;
	decision.idem = run.step.idem;
	decision.created_at = now();
	decision.expires_at = now() + state.decision->expires_ms;
	ledger::save(tx, decision);
	run.step.decision = decision.key();
	run.active_kick.clear();
	move(run, RunStatus::waiting_person, "decision", state.decision->reason);
	run.updated_at = now();
	ledger::save(tx, run);
	note(tx, run.id, "decision.opened", {{"decision", decision.id}, {"rev", decision.rev}, {"role", decision.role}, {"state", run.state}});
}

std::string Engine::changed_binding(LedgerTx& tx, const Run& run, const FlowState& state, const Decision& decision) const {
	const auto action = run.step.pin ? deps_.services.action(*run.step.pin) : nullptr;
	const auto work = ledger::work(tx, run.work);
	if (decision.task_revision != (work->basis ? work->basis->revision : "")) return "タスクの対象版";
	if (decision.policy_rev != deps_.policy.rev) return "運用の規則の版";
	if (decision.role != approval_need(state, action.get()).role) return "役割";
	if (decision.pin != run.step.pin || decision.input_hash != run.step.input_hash) return "頼む内容";
	if (decision.idem != run.step.idem || decision.attempt != run.step.attempt) return "試行";
	return {};
}

void Engine::supersede(LedgerTx& tx, Run& run, Decision& decision, const std::string& why) {
	//許可・拒否の記録は選んだ値を残したまま、この版では答えられなくする
	decision.status = DecisionStatus::superseded;
	if (!decision.settled_at) decision.settled_at = now();
	ledger::save(tx, decision);
	note(tx, run.id, "decision.superseded", {{"decision", decision.id}, {"rev", decision.rev}, {"changed", why}});
	open_decision(tx, run, state_of(tx, run), &decision);
}

void Engine::withdraw(LedgerTx& tx, Kick& kick) {
	kick.disposition = KickDisposition::withdrawn_before_send;
	ledger::save(tx, kick);
	if (auto approval = ledger::approval(tx, kick.approval)) {
		approval->state = Approval::State::unused;
		ledger::save(tx, *approval);
	}
	note(tx, kick.run, "kick.withdrawn", {{"kick", kick.id}});
}

void Engine::expire(LedgerTx& tx, Run& run, Decision& decision) {
	const auto next = state_of(tx, run).result.at("expired");
	settle_decision(decision, DecisionStatus::expired, std::nullopt, {}, now());
	ledger::save(tx, decision);
	note(tx, run.id, "decision.expired", {{"decision", decision.id}, {"rev", decision.rev}});
	enter(tx, run, next);
}

void Engine::consume(LedgerTx& tx, Run& run, const FlowState& state, Decision& decision, const Person& person) {
	Approval approval{deps_.new_id("apr"), decision.key(), person.id, {}, decision.expires_at, Approval::State::ready, now()};
	settle_decision(decision, DecisionStatus::consumed, DecisionChoice::allow, person.id, now());
	decision.approval = approval.id;
	note(tx, run.id, "decision.allowed", {{"decision", decision.id}, {"rev", decision.rev}, {"approval", approval.id}, {"by", person.id}});
	move(run, RunStatus::running, {}, {});
	if (state.ask) {
		const auto before = ledger::kick(tx, run.step.previous);
		decision.kick = issue(tx, run, &approval, std::max(now(), before ? retry_at(state, *before) : 0)).id;
		ledger::save(tx, decision);
		return;
	}
	//サービスを呼ばない判断は、許可そのものが結論になる
	approval.state = Approval::State::used;
	ledger::save(tx, approval);
	ledger::save(tx, decision);
	mark_met(run, flow_of(tx, run), state.id, "approved", decision.task_revision);
	enter(tx, run, state.result.at("approved"));
}

bool Engine::approval_holds(LedgerTx& tx, Run& run, const FlowState& state, Kick& kick) {
	if (kick.approval.empty()) return true;
	const auto approval = ledger::approval(tx, kick.approval);
	auto decision = ledger::decision(tx, approval->decision);
	const bool expired = now() >= approval->expires_at;
	const bool still_may = deps_.roles(approval->approver, decision->role, run.project);
	const auto changed = expired ? std::string("許可の期限") : !still_may ? std::string("許可した人の役割") : changed_binding(tx, run, state, *decision);
	if (changed.empty()) return true;
	if (kick.waiting_to_send()) withdraw(tx, kick);
	supersede(tx, run, *decision, changed);
	return false;
}

AnswerReply Engine::answer(const AnswerRequest& request) {
	AnswerReply reply;
	commit([&](LedgerTx& tx) {
		reply = {};
		const auto known = ledger::versions(tx, request.decision);
		if (known.empty()) {
			reply.message = "判断が無い";
			return;
		}
		const auto asked = std::ranges::find(known, request.rev, &Decision::rev);
		Decision decision = asked == known.end() ? known.back() : *asked;
		auto run = ledger::run(tx, decision.run);
		const auto result = [&](AnswerOutcome outcome, std::string message) {
			const bool taken = outcome <= AnswerOutcome::cancelling;
			if (!taken) {
				note(tx, run->id, "answer.rejected",
					{{"decision", decision.id}, {"rev", request.rev}, {"choice", std::string(name_of(request.choice))}, {"person", request.person.id}, {"why", std::string(name_of(outcome))}});
			}
			reply.outcome = outcome;
			reply.message = std::move(message);
			reply.run = ledger::run(tx, decision.run);
		};
		//認証の足りない回答は、消費もロックもしない (提案 C6)
		if (!request.person.verified) return result(AnswerOutcome::unverified, "本人と確かめられない回答では決められない。Web から答える");

		if (request.choice == DecisionChoice::request_cancel) {
			//取消は判断を消費しない。判断がどの状態でも受ける (提案 C3)
			if (!may_operate(*run, request.person) && !deps_.roles(request.person.id, decision.role, run->project)) {
				return result(AnswerOutcome::forbidden, "この人はこの run を取り消せない");
			}
			if (is_terminal(run->status)) return result(AnswerOutcome::stale, "この run は終わっている");
			request_cancel(tx, *run, request.person.id, is_name(request.reason) ? request.reason : "requested");
			return result(AnswerOutcome::cancelling, "取消を受け付けた");
		}
		if (!deps_.roles(request.person.id, decision.role, run->project)) return result(AnswerOutcome::forbidden, "この判断の役割ではない: " + decision.role);
		if (asked == known.end()) return result(AnswerOutcome::superseded, "判断の版が違う");

		const auto verdict = judge_answer({.status = decision.status,
			.choice = request.choice,
			.settled_choice = decision.choice,
			.same_person = decision.settled_by == request.person.id,
			.past_expiry = now() >= decision.expires_at});
		if (verdict == AnswerVerdict::replay) return result(AnswerOutcome::replayed, "同じ回答を受けている");
		if (verdict == AnswerVerdict::conflict) return result(AnswerOutcome::conflict, "別の回答を受けている");
		if (verdict == AnswerVerdict::not_open) {
			return result(decision.status == DecisionStatus::expired ? AnswerOutcome::expired : AnswerOutcome::superseded, "この版ではもう答えられない");
		}
		//ここから開いている判断。run がまだこの判断を待っているか
		const auto& state = state_of(tx, *run);
		if (run->status != RunStatus::waiting_person || run->cancel || run->step.id != decision.step || run->state_revision != decision.state_revision) {
			return result(AnswerOutcome::stale, run->cancel ? "取消中" : run->status == RunStatus::paused ? "一時停止中" : "run が先に進んでいる");
		}
		if (verdict == AnswerVerdict::expire) {
			expire(tx, *run, decision);
			return result(AnswerOutcome::expired, "期限を過ぎている");
		}
		if (verdict == AnswerVerdict::keep_open) {
			note(tx, run->id, "decision.held", {{"decision", decision.id}, {"by", request.person.id}});
			return result(AnswerOutcome::held, "保留のまま残した");
		}
		if (verdict == AnswerVerdict::deny) {
			settle_decision(decision, DecisionStatus::denied, DecisionChoice::deny, request.person.id, now());
			ledger::save(tx, decision);
			note(tx, run->id, "decision.denied", {{"decision", decision.id}, {"rev", decision.rev}, {"by", request.person.id}});
			enter(tx, *run, state.result.at("denied"));
			return result(AnswerOutcome::denied, "拒否を受け付けた");
		}
		if (const auto changed = changed_binding(tx, *run, state, decision); !changed.empty()) {
			supersede(tx, *run, decision, changed);
			return result(AnswerOutcome::superseded, changed + "が変わったので、新しい版で聞き直す");
		}
		consume(tx, *run, state, decision, request.person);
		result(AnswerOutcome::allowed, "許可を受け付けた");
	});
	return reply;
}

} // namespace concordia::ana
