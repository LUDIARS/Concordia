// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 3. 部位と依存の向き
//提供者との間: 送信・照会・取消の依頼・通知の受領と、返ってきた事実の取り込み (共通 IF 案 §7.2・§7.3)
#include "ana/engine/engine.hpp"

#include "ana/contract/cbor.hpp"

#include <algorithm>
#include <limits>

namespace concordia::ana {

namespace {

constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::max();

bool has(const std::vector<std::string>& list, const std::string& value) { return std::ranges::find(list, value) != list.end(); }

//結果の中身を比べるための値。確定した結果は不変なので、同じ結果なら必ず同じになる
std::string result_digest(const Result& result) { return cbor::digest(to_json(result)).value_or(""); }

template <class T>
CallResult<T> unreachable(std::string message) {
	CallFailure failure;
	failure.message = std::move(message);
	return std::unexpected(std::move(failure));
}
//提供者の実装が投げた例外は、届いたか分からない失敗として扱う
template <class T>
CallResult<T> guarded(const std::shared_ptr<ProviderClient>& client, const std::function<CallResult<T>(ProviderClient&)>& call) {
	if (!client) return unreachable<T>("提供者の登録が無い");
	try {
		return call(*client);
	} catch (const std::exception& error) {
		return unreachable<T>(error.what());
	}
}

} // namespace

Context Engine::context(const Kick& kick) const { return {kick.tenant, kick.project, deps_.new_id("chain"), deps_.new_id("call"), std::nullopt}; }

void Engine::trace(LedgerTx& tx, const Kick& kick, Operation operation, const Context& ctx, const CallFailure* failure, std::string_view chain_state,
	const std::vector<TraceCall>& below) {
	CallRecord record{ctx.chain, ctx.call, kick.pin.service, operation, kick.pin.subject, kick.id, true, {}, std::string(chain_state), below};
	if (failure != nullptr) {
		record.observed = failure->kind == CallFailure::Kind::refused;
		record.chain_state = record.observed ? "complete" : "unobserved";
		if (record.observed) record.error = name_of(failure->code);
	}
	check_trace(record);
	note(tx, kick.run, "call", to_json(record));
}

std::optional<Engine::Outgoing> Engine::take(LedgerTx& tx, const std::string& kick_id) {
	auto kick = ledger::kick(tx, kick_id);
	if (!kick || !kick->waiting_to_send() || kick->send_after > now()) return std::nullopt;
	auto run = ledger::run(tx, kick->run);
	if (!run || run->status != RunStatus::running || run->cancel || run->active_kick != kick->id) return std::nullopt;
	const auto action = deps_.services.action(kick->pin);
	if (!action || !deps_.services.allows(kick->project, kick->pin)) {
		hold(tx, *run, RunStatus::blocked, "not-allowed", "この主題は今は許していない: " + kick->pin.subject);
		return std::nullopt;
	}
	if (!run->requester.empty() && !deps_.roles(run->requester, kOperatorRole, run->project)) {
		hold(tx, *run, RunStatus::blocked, "not-allowed", "始めた人は、今はこのプロジェクトを操作できない");
		return std::nullopt;
	}
	if (!approval_holds(tx, *run, state_of(tx, *run), *kick)) return std::nullopt;
	Outgoing out;
	if (action->auth.person) {
		out.auth.subject_proof = deps_.vault.proof(kick->operator_id, kick->pin, kick->project);
		if (!out.auth.subject_proof) {
			//サービスの資格だけで代わりに送らない (提案 C4)
			hold(tx, *run, RunStatus::waiting_person, "reauth", "本人の認証が切れている。始めた本人が認証し直すと続ける");
			return std::nullopt;
		}
	}
	kick->sent_at = now();
	kick->deadline = now() + action->exec.timeout_ms;
	kick->accept_by = std::min(now() + deps_.policy.accept_window_ms, kick->deadline);
	kick->observation = KickObservation::sent;
	kick->probe_at = now() + action->exec.wait_ms + deps_.policy.poll_ms;
	if (auto approval = ledger::approval(tx, kick->approval)) {
		approval->state = Approval::State::used;
		ledger::save(tx, *approval);
	}
	ledger::save(tx, *kick);
	note(tx, run->id, "kick.sent", {{"kick", kick->id}, {"subject", kick->pin.subject}, {"attempt", kick->attempt}});

	out.request.ctx = context(*kick);
	out.request.target = {kick->pin, kick->id, kick->attempt};
	out.request.origin = {"flow", run->root, kick->parent.empty() ? std::nullopt : std::optional(kick->parent), run->id, kick->step, run->flow, run->flow_rev};
	out.request.idem = kick->idem;
	out.request.input_hash = kick->input_hash;
	out.request.args = kick->args;
	out.request.accept_by = kick->accept_by;
	out.request.deadline = kick->deadline;
	out.request.wait_ms = action->exec.wait_ms;
	if (action->auth.human_approval) out.request.approval_id = kick->approval;
	if (!kick->previous.empty()) out.request.previous_kick = kick->previous;
	out.kick = std::move(*kick);
	return out;
}

bool Engine::send(const std::string& kick_id) {
	std::optional<Outgoing> out;
	commit([&](LedgerTx& tx) { out = take(tx, kick_id); });
	if (!out) return false;
	const auto reply = guarded<ExecuteReply>(deps_.services.client(out->kick.pin.service), [&out](ProviderClient& client) { return client.execute(out->request, out->auth); });
	commit([&](LedgerTx& tx) {
		auto kick = *ledger::kick(tx, kick_id);
		if (reply) {
			trace(tx, kick, Operation::execute, out->request.ctx, nullptr, reply->chain_state, reply->trace);
			return absorb(tx, kick, reply->data.snapshot, reply->data.result, true);
		}
		trace(tx, kick, Operation::execute, out->request.ctx, &reply.error(), {}, reply.error().trace);
		//応答より先に知らせが届いていれば、もう受け付けられている
		if (kick.observation != KickObservation::sent) return;
		if (reply.error().kind == CallFailure::Kind::refused) refused(tx, kick, reply.error());
		else lost_sight(tx, kick, reply.error().message);
	});
	return true;
}

std::optional<CallAuth> Engine::query_auth(const Kick& kick) const {
	CallAuth auth;
	if (kick.operator_id.empty()) return auth;
	auth.subject_proof = deps_.vault.proof(kick.operator_id, kick.pin, kick.project);
	if (!auth.subject_proof && deps_.policy.query_needs_subject) return std::nullopt;
	return auth;
}

bool Engine::probe(const std::string& kick_id) {
	std::optional<Kick> kick;
	CallAuth auth;
	commit([&](LedgerTx& tx) {
		auto current = ledger::kick(tx, kick_id);
		if (!current || !current->unresolved() || current->probe_at > now()) return;
		if (auto allowed = query_auth(*current)) {
			auth = std::move(*allowed);
			current->probe_at = now() + deps_.policy.poll_ms;	//問い合わせの途中で止まっても、次の回で続ける
			ledger::save(tx, *current);
			kick = std::move(current);
			return;
		}
		//本人の委譲が無い間は聞けない (U13)。取消中の run は待ちに戻さず、意図を持ったまま待つ
		current->probe_at = kNever;
		ledger::save(tx, *current);
		if (auto run = ledger::run(tx, current->run); run && run->active_kick == current->id && !is_terminal(run->status)) {
			hold(tx, *run, RunStatus::waiting_person, "reauth", "本人の認証が切れていて、結果を確かめられない");
		}
	});
	if (!kick) return false;

	const auto client = deps_.services.client(kick->pin.service);
	const Target target{kick->pin, kick->id, kick->attempt};
	const auto execution = kick->execution.empty() ? std::nullopt : std::optional(kick->execution);
	const GetStatusRequest status{context(*kick), target, execution, std::nullopt};
	const auto seen = guarded<Snapshot>(client, [&](ProviderClient& c) { return c.get_status(status, auth); });
	std::optional<CallResult<ExecuteReply>> final;
	GetResultRequest result{context(*kick), target, execution, std::nullopt};
	if (seen && is_terminal(seen->data.status)) {
		result.execution = seen->data.execution;
		result.result_id = seen->data.result_id;
		final = guarded<ExecuteReply>(client, [&](ProviderClient& c) { return c.get_result(result, auth); });
	}
	commit([&](LedgerTx& tx) {
		auto current = *ledger::kick(tx, kick_id);
		const CallFailure* failure = seen ? nullptr : &seen.error();
		trace(tx, current, Operation::get_status, status.ctx, failure, seen ? seen->chain_state : "", seen ? seen->trace : seen.error().trace);
		if (final) {
			failure = *final ? nullptr : &final->error();
			trace(tx, current, Operation::get_result, result.ctx, failure, *final ? (*final)->chain_state : "", *final ? (*final)->trace : final->error().trace);
		}
		if (!current.unresolved()) return;	//聞いている間に知らせで決着した
		if (failure == nullptr) {
			if (final) return absorb(tx, current, (*final)->data.snapshot, (*final)->data.result, true);
			absorb(tx, current, seen->data, std::nullopt, true);
			current = *ledger::kick(tx, kick_id);
			if (current.unresolved() && now() > current.deadline + deps_.policy.clock_skew_ms) lost_sight(tx, current, "期限を過ぎても終わりを確かめられない");
			return;
		}
		if (failure->kind == CallFailure::Kind::refused && failure->code == ErrorCode::not_found && current.execution.empty()) {
			//受付の期限の前は、まだ届く途中かもしれない (提案 C5)
			const auto certain_at = current.accept_by + deps_.policy.clock_skew_ms;
			if (now() <= certain_at) {
				current.observation = KickObservation::unknown;
				current.probe_at = certain_at + 1;
				ledger::save(tx, current);
				return;
			}
			const auto action = deps_.services.action(current.pin);
			//読取は効果が無いので、台帳を確かめられない相手でも観測をやり直してよい
			if (client->durable_ledger() || (action && !action->exec.write)) return not_accepted(tx, current, "受付の期限を過ぎても受付の記録が無い");
		}
		if (failure->kind == CallFailure::Kind::refused && failure->code == ErrorCode::gone) {
			auto run = ledger::run(tx, current.run);
			if (run && run->active_kick == current.id && !is_terminal(run->status)) return give_up_looking(tx, *run, current, "提供者の記録の保持が終わっている");
		}
		lost_sight(tx, current, failure->message);
	});
	return true;
}

bool Engine::send_cancel(const std::string& run_id) {
	std::optional<Kick> kick;
	CancelRequest request;
	CallAuth auth;
	commit([&](LedgerTx& tx) {
		auto run = ledger::run(tx, run_id);
		if (!run || is_terminal(run->status) || !run->cancel || run->cancel->accepted || run->cancel->given_up) return;
		auto current = ledger::kick(tx, run->active_kick);
		//実行の ID が分かり、今も動いていると見えているときだけ出す。それ以外は先に照会する
		if (!current || !current->unresolved() || current->observation == KickObservation::unknown || !current->snapshot) return;
		auto& intent = *run->cancel;
		const auto stop = [&](const std::string& why) {
			intent.given_up = true;
			intent.note = why;
			ledger::save(tx, *run);
			note(tx, run_id, "cancel.given-up", {{"cancel", intent.id}, {"why", why}});
		};
		const auto action = deps_.services.action(current->pin);
		if (!action || !action->exec.cooperative_cancel) return stop("この機能は途中で止められない。終わるのを待つ");
		if (now() >= intent.valid_until) return stop("取消の期限を過ぎた");
		if (intent.tries >= deps_.policy.max_cancel_tries) return stop("取消を受け付けてもらえない");
		auto allowed = query_auth(*current);
		if (!allowed) return;
		auth = std::move(*allowed);
		++intent.tries;
		ledger::save(tx, *run);
		note(tx, run_id, "cancel.sent", {{"cancel", intent.id}, {"kick", current->id}, {"seq", current->snapshot->seq}});
		request = {context(*current), {current->pin, current->id, current->attempt}, current->execution, intent.id, current->snapshot->seq, intent.valid_until, intent.reason, std::nullopt};
		kick = std::move(current);
	});
	if (!kick) return false;
	const auto reply = guarded<CancelReply>(deps_.services.client(kick->pin.service), [&](ProviderClient& client) { return client.cancel(request, auth); });
	commit([&](LedgerTx& tx) {
		auto current = *ledger::kick(tx, kick->id);
		trace(tx, current, Operation::cancel, request.ctx, reply ? nullptr : &reply.error(), reply ? reply->chain_state : "", reply ? reply->trace : reply.error().trace);
		auto run = ledger::run(tx, run_id);
		if (is_terminal(run->status) || !run->cancel || !current.unresolved()) return;
		if (reply) {
			run->cancel->accepted = reply->data.disposition != CancelDisposition::already_terminal;
			ledger::save(tx, *run);
			current.probe_at = now();	//止まったことは別に確かめる
			ledger::save(tx, current);
			return absorb(tx, current, reply->data.snapshot, std::nullopt, true);
		}
		//取消への拒否は、元の仕事の失敗ではない
		const auto& failure = reply.error();
		if (failure.kind == CallFailure::Kind::refused && failure.code != ErrorCode::stale_cancel && !failure.retryable) {
			run->cancel->given_up = true;
			run->cancel->note = std::string("取消を断られた: ") + std::string(name_of(failure.code));
			ledger::save(tx, *run);
			note(tx, run_id, "cancel.given-up", {{"cancel", run->cancel->id}, {"why", run->cancel->note}});
			return;
		}
		//seq が古いか、届いたか分からない。今の状態を読んでから、同じ cancelId で出し直す (提案 C7)
		current.observation = KickObservation::unknown;
		current.probe_at = now();
		ledger::save(tx, current);
	});
	return true;
}

void Engine::conflict(LedgerTx& tx, const Kick& kick, const std::string& what) {
	note(tx, kick.run, "conflict", {{"kick", kick.id}, {"what", what}});
	auto run = ledger::run(tx, kick.run);
	if (!run || is_terminal(run->status) || run->conflict) return;
	const auto status = run->status == RunStatus::paused ? run->paused_from.value_or(RunStatus::running) : run->status;
	run->conflict = Conflict{kick.id, what, kick.result ? result_digest(*kick.result) : "", status, run->reason, run->message, false};
	hold(tx, *run, RunStatus::blocked, "conflict", what);
}

void Engine::clear_conflict(LedgerTx& tx, Run& run) {
	const auto before = *run.conflict;
	run.conflict.reset();
	note(tx, run.id, "conflict.cleared", {{"kick", before.kick}});
	move(run, run.cancel ? RunStatus::cancelling : before.from, before.reason, before.message);
	run.updated_at = now();
	ledger::save(tx, run);
	resolve(tx, run);
}

bool Engine::verify(const std::string& run_id) {
	std::optional<Kick> kick;
	CallAuth auth;
	commit([&](LedgerTx& tx) {
		auto run = ledger::run(tx, run_id);
		if (!run || !run->conflict || !run->conflict->checking) return;
		run->conflict->checking = false;	//1 回の頼みで 1 回だけ聞く
		ledger::save(tx, *run);
		kick = ledger::kick(tx, run->conflict->kick);
		if (auto allowed = query_auth(*kick)) auth = std::move(*allowed);
		else kick.reset();
	});
	if (!kick) return false;
	const GetResultRequest request{context(*kick), {kick->pin, kick->id, kick->attempt}, std::nullopt, std::nullopt};
	const auto client = deps_.services.client(kick->pin.service);
	const auto reply = guarded<ExecuteReply>(client, [&](ProviderClient& c) { return c.get_result(request, auth); });
	commit([&](LedgerTx& tx) {
		auto run = ledger::run(tx, run_id);
		if (!run->conflict || run->conflict->kick != kick->id) return;
		trace(tx, *kick, Operation::get_result, request.ctx, reply ? nullptr : &reply.error(), reply ? reply->chain_state : "", reply ? reply->trace : reply.error().trace);
		//先に受けた結果 (無ければ「受け付けられていない」という記録) を提供者が認めれば、食い違いは解けた
		const bool confirmed = reply ? reply->data.result && result_digest(*reply->data.result) == run->conflict->result
			: kick->disposition == KickDisposition::not_accepted && reply.error().kind == CallFailure::Kind::refused && reply.error().code == ErrorCode::not_found &&
				client->durable_ledger();
		if (confirmed) clear_conflict(tx, *run);
		else note(tx, run_id, "conflict.remains", {{"kick", kick->id}});
	});
	return true;
}

void Engine::absorb(LedgerTx& tx, Kick& kick, const Snapshot& snapshot, const std::optional<Result>& result, bool authoritative) {
	if (kick.disposition != KickDisposition::none) return conflict(tx, kick, "受け付けられていないと確かめた依頼に、実行の記録が届いた");
	if (!kick.execution.empty() && kick.execution != snapshot.execution) return conflict(tx, kick, "同じ依頼に別の実行の記録が届いた");
	if (kick.observation == KickObservation::terminal) {
		if (snapshot.seq < kick.snapshot->seq) return;
		if (snapshot != *kick.snapshot || (result && to_json(*result) != to_json(*kick.result))) conflict(tx, kick, "確定した結果と違う結果が届いた");
		return;
	}
	if (kick.snapshot) {
		if (snapshot.seq < kick.snapshot->seq) return;
		if (snapshot.seq == kick.snapshot->seq && snapshot.status != kick.snapshot->status) return conflict(tx, kick, "同じ版の記録の内容が違う");
		if (snapshot.status != kick.snapshot->status && !can_move(kick.snapshot->status, snapshot.status)) return conflict(tx, kick, "実行の状態が巻き戻った");
	}
	kick.execution = snapshot.execution;
	if (is_terminal(snapshot.status) && !result) {
		//結果の本体が要る。今の写しは変えず、すぐ取りに行く
		kick.probe_at = now();
		ledger::save(tx, kick);
		return;
	}
	auto run = ledger::run(tx, kick.run);
	const bool active = run && run->active_kick == kick.id && !is_terminal(run->status);
	if (result) {
		const auto action = deps_.services.action(kick.pin);
		const auto error = action ? check_result(*result, snapshot, {kick.pin, kick.id, kick.attempt}, *action) : std::optional(ContractError{"pin", "固定した宣言が無い"});
		if (error) {
			kick.observation = KickObservation::unknown;
			kick.probe_at = kNever;	//同じ答えが返るだけなので、人が確かめ直すまで聞かない
			ledger::save(tx, kick);
			note(tx, kick.run, "result.rejected", {{"kick", kick.id}, {"why", error->text()}});
			if (active) hold(tx, *run, RunStatus::blocked, "bad-result", "結果が宣言と合わない: " + error->text());
			return;
		}
	}
	kick.snapshot = snapshot;
	if (authoritative) kick.through_seq = std::max(kick.through_seq, snapshot.seq);
	kick.observation = result ? KickObservation::terminal : snapshot.status == ExecStatus::accepted ? KickObservation::accepted : KickObservation::running;
	kick.result = result;
	kick.probe_at = now() + deps_.policy.poll_ms;
	ledger::save(tx, kick);
	//期限を過ぎても終わらない実行は、答えが返っていても見失ったものとして数える
	if (active && run->step.lost_at && (result || now() <= kick.deadline + deps_.policy.clock_skew_ms)) {
		run->step.lost_at.reset();
		run->step.probes = 0;
		ledger::save(tx, *run);
	}
	if (!result) return;
	note(tx, kick.run, "result." + std::string(name_of(result->status)),
		{{"kick", kick.id}, {"result", result->id}, {"outcome", result->outcome.value_or("")}, {"effect", std::string(name_of(result->effect))},
			{"error", result->error ? result->error->kind : ""}});
	//代替の読取を使った後に、元の読取の答えが届いた
	for (const auto& other : ledger::kicks_of_run(tx, kick.run)) {
		const bool pair = other.parent == kick.id || kick.parent == other.id;
		if (pair && other.result && (other.result->outcome != result->outcome || other.result->refs != result->refs)) {
			return conflict(tx, kick, "元の読取と代替の読取の答えが違う");
		}
	}
	if (!kick.told.empty() && kick.told != result_digest(*result)) return conflict(tx, kick, "終わりの知らせと、照会した結果が違う");
	if (active) resolve(tx, *run);
}

void Engine::refused(LedgerTx& tx, Kick& kick, const CallFailure& failure) {
	const std::string code(name_of(failure.code));
	note(tx, kick.run, "kick.refused", {{"kick", kick.id}, {"code", code}});
	if (failure.code == ErrorCode::expired || failure.code == ErrorCode::approval_required) return not_accepted(tx, kick, "受け付ける前に断られた: " + code);
	if (failure.retryable || failure.code == ErrorCode::busy || failure.code == ErrorCode::unavailable) return lost_sight(tx, kick, "提供者が受け付けられない: " + code);
	//同じ内容で出し直しても解けない。権限か版を人が直す
	kick.observation = KickObservation::unknown;
	kick.refused = code;
	ledger::save(tx, kick);
	auto run = ledger::run(tx, kick.run);
	if (!run || run->active_kick != kick.id || is_terminal(run->status)) return;
	if (run->cancel) return settle_cancel(tx, *run);
	hold(tx, *run, RunStatus::blocked, "refused", "提供者が依頼を断った: " + code + (failure.message.empty() ? "" : " (" + failure.message + ")"));
}

void Engine::lost_sight(LedgerTx& tx, Kick& kick, const std::string& message) {
	kick.observation = KickObservation::unknown;
	auto run = ledger::run(tx, kick.run);
	if (!run || is_terminal(run->status)) {
		kick.probe_at = kNever;	//もう使わない観測は追わない
		ledger::save(tx, kick);
		return;
	}
	if (run->active_kick != kick.id) {
		//代替に替えた後の元の読取。戻ってきたら答えが同じかを見るので、間を空けて聞き続ける
		kick.probe_at = now() + deps_.policy.slow_poll_ms;
		ledger::save(tx, kick);
		return;
	}
	const auto& fallback = state_of(tx, *run).fallback;
	if (!run->step.lost_at) run->step.lost_at = now();
	else ++run->step.probes;
	note(tx, run->id, "kick.unknown", {{"kick", kick.id}, {"probes", run->step.probes}, {"why", message}});
	if (run->step.probes >= fallback.max_probes || now() - *run->step.lost_at >= fallback.budget_ms) return give_up_looking(tx, *run, kick, message);
	kick.probe_at = now() + std::min(fallback.backoff_ms << std::min<std::int64_t>(run->step.probes, 20), kMaxDurationMs);
	ledger::save(tx, kick);
	run->updated_at = now();
	ledger::save(tx, *run);
}

void Engine::give_up_looking(LedgerTx& tx, Run& run, Kick& kick, const std::string& message) {
	kick.observation = KickObservation::unknown;
	kick.probe_at = kNever;
	ledger::save(tx, kick);
	const auto& fallback = state_of(tx, run).fallback;
	const auto action = deps_.services.action(kick.pin);
	const bool may_switch = fallback.read_subject && !run.step.fallback_used && !run.cancel && run.status == RunStatus::running && action && !action->exec.write;
	if (!may_switch) return hold(tx, run, RunStatus::blocked, "unconfirmed", "結果を確かめられない: " + message);
	const Pin pin = run.pins.at(*fallback.read_subject);
	const auto hash = input_hash({run.tenant, run.project, "concordia", "service", run.id, run.step.id, pin, run.step.args});
	if (!hash) return hold(tx, run, RunStatus::blocked, "unconfirmed", hash.error().text());
	run.step.fallback_used = true;
	run.step.pin = pin;
	run.step.idem = deps_.new_id("idem");
	run.step.input_hash = *hash;
	run.step.attempt = 1;
	run.step.previous.clear();
	note(tx, run.id, "fallback", {{"from", kick.id}, {"subject", pin.subject}, {"why", message}});
	kick.probe_at = now() + deps_.policy.slow_poll_ms;
	ledger::save(tx, kick);
	issue(tx, run, nullptr, now(), kick.id);
}

void Engine::not_accepted(LedgerTx& tx, Kick& kick, const std::string& why) {
	kick.disposition = KickDisposition::not_accepted;
	ledger::save(tx, kick);
	note(tx, kick.run, "kick.not-accepted", {{"kick", kick.id}, {"why", why}});
	auto run = ledger::run(tx, kick.run);
	if (run && run->active_kick == kick.id && !is_terminal(run->status)) resolve(tx, *run);
}

void Engine::resolve(LedgerTx& tx, Run& run) {
	if (run.cancel) return settle_cancel(tx, run);
	if (run.status != RunStatus::running) return;	//止まっている間に決着した事実は、再開か確かめ直しのときに使う
	const auto kick = ledger::kick(tx, run.active_kick);
	if (!kick) return;
	if (kick->observation == KickObservation::terminal) take_result(tx, run, *kick);
	else if (kick->disposition == KickDisposition::not_accepted) reissue(tx, run, *kick);
}

void Engine::reissue(LedgerTx& tx, Run& run, const Kick& kick) {
	if (++run.step.reissues > deps_.policy.max_reissues) return hold(tx, run, RunStatus::blocked, "not-accepted", "依頼を受け付けてもらえない");
	run.step.previous = kick.id;
	auto copy = kick;
	if (!approval_holds(tx, run, state_of(tx, run), copy)) return;
	auto approval = ledger::approval(tx, kick.approval);
	issue(tx, run, approval ? &*approval : nullptr, now());
}

void Engine::take_result(LedgerTx& tx, Run& run, const Kick& kick) {
	const auto& result = *kick.result;
	if (result.effect == Effect::partial || result.effect == Effect::unknown) {
		return hold(tx, run, RunStatus::blocked, "effect-unresolved", "どこまで反映されたかが確かめられない");
	}
	const auto& state = state_of(tx, run);
	if (result.status == ExecStatus::succeeded) return take_success(tx, run, state, kick);
	if (result.status == ExecStatus::failed) {
		if (retry(tx, run, state, kick)) return;
		if (const auto action = deps_.services.action(kick.pin)) return enter(tx, run, after_failure(state, *action, result.error->kind));
	}
	enter(tx, run, state.result.at(std::string(name_of(result.status))));
}

void Engine::take_success(LedgerTx& tx, Run& run, const FlowState& state, const Kick& kick) {
	const auto& outcome = *kick.result->outcome;
	if (state.repoll && has(state.repoll->on, outcome)) {
		if (++run.step.rounds >= state.repoll->max_rounds) {
			return hold(tx, run, state.repoll->exceeded_blocks ? RunStatus::blocked : RunStatus::waiting_person, state.repoll->reason, state.summary + ": まだ " + outcome);
		}
		run.step.idem = deps_.new_id("idem");	//間を空けた新しい観測
		run.step.attempt = 1;
		run.step.reissues = 0;
		run.step.previous.clear();
		run.reason = state.repoll->reason;
		issue(tx, run, nullptr, now() + state.repoll->every_ms);
		return;
	}
	const auto action = deps_.services.action(kick.pin);
	const auto& gives = action->outcome(outcome)->gives;
	for (const auto& [name, binding] : state.expect) {
		if (!gives.contains(name)) continue;	//この結論には無い出力
		const auto got = kick.result->refs.find(name);
		if (got == kick.result->refs.end() || value_of(run, binding) != *got) {
			note(tx, run.id, "result.mismatch", {{"kick", kick.id}, {"field", name}});
			return hold(tx, run, RunStatus::blocked, "mismatch", state.summary + ": 対象と違う物の答えが返った (" + name + ")");
		}
	}
	for (const auto& [name, field] : gives) run.refs.erase(name);	//今回無かった任意の値に、前の値を残さない
	run.refs.update(kick.result->refs);
	auto revision = kick.task_revision;
	if (kick.run != run.id) {
		const auto work = ledger::work(tx, run.work);	//前の run から引き継いだ書込は、今の条件で始めた人が引き受けている
		revision = work->basis ? work->basis->revision : "";
	}
	mark_met(run, flow_of(tx, run), state.id, outcome, revision);
	enter(tx, run, state.result.at(outcome));
}

bool Engine::retry(LedgerTx& tx, Run& run, const FlowState& state, const Kick& kick) {
	const auto& result = *kick.result;
	const auto action = deps_.services.action(kick.pin);
	if (!result.error->retryable || result.effect != Effect::none || !state.retry || !action) return false;
	if (run.step.attempt >= std::min(state.retry->max_attempts, action->exec.max_attempts)) return false;
	++run.step.attempt;
	run.step.reissues = 0;
	run.step.previous = kick.id;
	note(tx, run.id, "step.retried", {{"attempt", run.step.attempt}, {"after", result.error->kind}});
	//許可は試行に結び付くので、取り直す
	if (approval_need(state, action.get()).required) {
		open_decision(tx, run, state, nullptr);
		return true;
	}
	issue(tx, run, nullptr, result.finished_at + std::max(state.retry->backoff_ms, result.error->retry_after_ms.value_or(0)));
	return true;
}

void Engine::request_cancel(LedgerTx& tx, Run& run, const std::string& by, const std::string& reason) {
	if (run.cancel) return;	//取消の意図は 1 つ。重ねて頼まれても同じ
	run.cancel = CancelIntent{.id = deps_.new_id("cancel"), .reason = reason, .by = by, .requested_at = now(), .valid_until = now() + deps_.policy.cancel_valid_ms, .note = {}};
	note(tx, run.id, "cancel.requested", {{"cancel", run.cancel->id}, {"by", by}, {"reason", reason}});
	run.paused_from.reset();
	run.status = RunStatus::cancelling;
	if (run.conflict) run.status = RunStatus::blocked;	//食い違いが解けるまで、取消でも閉じない
	else {
		run.reason = "cancel";
		run.message = "取消を確かめている";
	}
	run.step.lost_at.reset();
	run.step.probes = 0;
	run.updated_at = now();
	ledger::save(tx, run);
	if (auto kick = ledger::kick(tx, run.active_kick); kick && kick->unresolved()) {
		kick->probe_at = now();
		ledger::save(tx, *kick);
	}
	settle_cancel(tx, run);
}

bool Engine::publication_undecided(LedgerTx& tx, const Run& run, const FlowDefinition& flow) const {
	//この run が出した変更だけを見届ける。前からある変更を見るだけの run は、やめても公開に関わらない
	if (!flow.publication || flow.publication->pr.source != Binding::Source::ref) return false;
	const auto pr = value_of(run, flow.publication->pr);
	if (!pr) return false;	//まだ何も出していない
	const auto bundle = ledger::evidence(tx, *ledger::work(tx, run.work));
	if (!bundle.publication || Json(bundle.publication->pr_id) != *pr) return true;
	return bundle.publication->push_state != PushState::failed;	//公開されていれば、完了まで揃うのを見届ける
}

void Engine::settle_cancel(LedgerTx& tx, Run& run) {
	if (run.conflict) return;
	auto kick = ledger::kick(tx, run.active_kick);
	if (kick && kick->unresolved()) return;	//止まったことを確かめるまで閉じない
	if (kick && kick->waiting_to_send()) withdraw(tx, *kick);
	if (kick && kick->refused == name_of(ErrorCode::idem_conflict)) {
		return hold(tx, run, RunStatus::blocked, "refused", "取り消したが、提供者に同じ仕事の別の記録がある");
	}
	const auto& flow = flow_of(tx, run);
	const auto& state = state_of(tx, run);
	if (publication_undecided(tx, run, flow)) {
		if (state.end && completion(tx, run, flow).complete) return settle(tx, run, RunStatus::completed, run.cancel->reason, "取消は間に合わず、公開まで済んだ");
		return hold(tx, run, RunStatus::blocked, "publication", "取り消したが、出した変更が公開されたかがまだ決まっていない");
	}
	if (!kick || kick->observation != KickObservation::terminal) return settle(tx, run, RunStatus::cancelled, run.cancel->reason, "取り消した");

	const auto& result = *kick->result;
	CancelSettleInput input{result.status, result.effect, false};
	if (result.status == ExecStatus::succeeded && !(state.repoll && has(state.repoll->on, *result.outcome))) {
		//この結果で最後の工程まで揃ったなら、取消は間に合わなかった
		const auto* next = flow.state(state.result.at(*result.outcome));
		Run after = run;
		after.refs.update(result.refs);
		mark_met(after, flow, state.id, *result.outcome, kick->task_revision);
		const bool matches = std::ranges::all_of(state.expect, [&](const auto& item) {
			return !result.refs.contains(item.first) || value_of(run, item.second) == std::optional<Json>(result.refs.at(item.first));
		});
		input.completes_run = matches && next->end == RunStatus::completed && completion(tx, after, flow).complete;
	}
	const auto end = settle_while_cancelling(input);
	if (end == RunStatus::blocked) return hold(tx, run, end, "effect-unresolved", "取り消したが、どこまで反映されたかが確かめられない");
	settle(tx, run, end, run.cancel->reason, end == RunStatus::cancelled ? "取り消した" : end == RunStatus::completed ? "取消は間に合わず、最後まで済んだ" : "取り消す前に終わった");
}

std::expected<ReportEventReply, ErrorCode> Engine::report_event(const std::string& reporter, const ReportEventRequest& event) {
	std::expected<ReportEventReply, ErrorCode> out = std::unexpected(ErrorCode::origin_rejected);
	commit([&](LedgerTx& tx) {
		out = std::unexpected(ErrorCode::origin_rejected);
		auto kick = ledger::kick(tx, event.target.kick);
		if (!kick || kick->pin.service != reporter || event.target != Target{kick->pin, kick->id, kick->attempt} || event.ctx.tenant != kick->tenant ||
			event.ctx.project != kick->project || kick->observation == KickObservation::prepared || (!kick->execution.empty() && kick->execution != event.snapshot.execution)) {
			note(tx, kick ? kick->run : "", "event.rejected", {{"reporter", reporter}, {"event", event.event_id}});
			return;
		}
		const auto action = deps_.services.action(kick->pin);
		const auto catalog = deps_.services.catalog(kick->pin.decl_rev);
		if (event.fact) {
			const EventDecl* declared = catalog && action && has(action->events, event.fact->subject) ? catalog->event(event.fact->subject) : nullptr;
			if (declared == nullptr || check_values(declared->fields, event.fact->fields, "fact.fields") || (declared->of && (!event.fact->entity || event.fact->entity->of != *declared->of))) {
				out = std::unexpected(ErrorCode::invalid_argument);
				return;
			}
		}
		//送り直しで変わる経路の情報と、知らせ自身の ID は比べない
		Json content = to_json(event);
		content.erase("ctx");
		content.erase("eventId");
		const auto digest = cbor::digest(content);
		if (!digest) {
			out = std::unexpected(ErrorCode::invalid_argument);
			return;
		}
		auto known = ledger::event_by_id(tx, kick->tenant, reporter, event.event_id);
		if (!known) known = ledger::event_by_seq(tx, kick->id, kick->attempt, event.snapshot.execution, event.snapshot.seq);
		if (known) {
			if (known->digest == *digest) out = ReportEventReply{event.event_id, Receipt::duplicate, kick->through_seq};
			else {
				note(tx, kick->run, "event.conflict", {{"event", event.event_id}, {"seq", event.snapshot.seq}});
				out = std::unexpected(ErrorCode::event_conflict);
			}
			return;
		}

		if (kick->disposition != KickDisposition::none) {
			//受け付けられていないと確かめた依頼が、実は動いていた
			ledger::save_event(tx, {kick->tenant, reporter, event.event_id, kick->id, kick->attempt, event.snapshot.execution, event.snapshot.seq, *digest, "stored", now()});
			out = ReportEventReply{event.event_id, Receipt::stored, kick->through_seq};
			return conflict(tx, *kick, "受け付けられていないと確かめた依頼に、実行の記録が届いた");
		}
		const bool settled = kick->observation == KickObservation::terminal;
		auto receipt = Receipt::stored;
		auto through = kick->through_seq;
		const auto seq = event.snapshot.seq;
		if (settled || seq <= through) receipt = Receipt::stale;
		else if (event.kind == EventKind::terminal) {
			//不変の終端が宣言どおりと確かめられれば、それより小さい欠番は済んだことになる (提案 C7)
			if (action && !check_result(*event.result, event.snapshot, event.target, *action)) through = seq;
		} else if (seq == through + 1) {
			through = seq;
			auto seqs = ledger::event_seqs(tx, kick->id);
			while (std::ranges::find(seqs, through + 1) != seqs.end()) ++through;
		} else {
			receipt = Receipt::buffered;
		}
		ledger::save_event(tx, {kick->tenant, reporter, event.event_id, kick->id, kick->attempt, event.snapshot.execution, seq, *digest, std::string(name_of(receipt)), now()});
		note(tx, kick->run, "event.received", {{"event", event.event_id}, {"kind", std::string(name_of(event.kind))}, {"seq", seq}, {"receipt", std::string(name_of(receipt))}});
		out = ReportEventReply{event.event_id, receipt, through};
		if (settled) {
			if (event.kind == EventKind::terminal) absorb(tx, *kick, event.snapshot, event.result, false);	//食い違えば隔離する
			return;
		}
		if (receipt == Receipt::stale) return;
		kick->through_seq = through;
		if (event.kind == EventKind::terminal && !deps_.policy.terminal_event_suffices) {
			//知らせだけでは進めず、確定した結果を取りに行く (U14)
			kick->execution = event.snapshot.execution;
			kick->told = result_digest(*event.result);
			kick->probe_at = now();
			ledger::save(tx, *kick);
			return;
		}
		absorb(tx, *kick, event.snapshot, event.result, false);
		if (receipt != Receipt::buffered) return;
		auto current = *ledger::kick(tx, kick->id);
		if (!current.unresolved()) return;
		current.probe_at = now();	//抜けた所を照会で確かめる
		ledger::save(tx, current);
	});
	return out;
}

bool Engine::drive() {
	const std::scoped_lock lock(drive_mutex_);
	std::vector<std::string> sends;
	std::vector<std::string> probes;
	std::vector<std::string> cancels;
	std::vector<std::string> checks;
	std::vector<std::pair<Work, std::string>> looks;
	commit([&](LedgerTx& tx) {
		for (auto& decision : ledger::open_decisions(tx)) {
			auto run = ledger::run(tx, decision.run);
			if (!run || run->status != RunStatus::waiting_person || run->step.decision != decision.key()) continue;
			if (now() >= decision.expires_at) expire(tx, *run, decision);
			else if (const auto changed = changed_binding(tx, *run, state_of(tx, *run), decision); !changed.empty()) supersede(tx, *run, decision, changed);
		}
		for (const auto& kick : ledger::outbox(tx)) {
			if (kick.send_after <= now()) sends.push_back(kick.id);
		}
		for (const auto& kick : ledger::unresolved(tx)) {
			if (kick.probe_at <= now()) probes.push_back(kick.id);
		}
		for (const auto& run : ledger::open_runs(tx)) {
			if (run.cancel) cancels.push_back(run.id);
			if (run.conflict && run.conflict->checking) checks.push_back(run.id);
			if (run.cancel && run.reason == "publication" && deps_.look_at_publication && now() >= next_look_) {
				if (const auto pr = value_of(run, flow_of(tx, run).publication->pr)) looks.emplace_back(*ledger::work(tx, run.work), pr->get<std::string>());
			}
		}
	});
	bool acted = false;
	for (const auto& id : sends) acted |= send(id);
	for (const auto& id : probes) acted |= probe(id);
	for (const auto& id : cancels) acted |= send_cancel(id);
	for (const auto& id : checks) acted |= verify(id);
	if (!looks.empty()) next_look_ = now() + deps_.policy.slow_poll_ms;
	for (const auto& [work, pr] : looks) deps_.look_at_publication(work, pr);
	return acted;
}

} // namespace concordia::ana
