// Domain: ana-engine
#include "ana/contract/state.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace concordia::ana {

namespace {

template <class E, std::size_t N>
using Table = std::array<std::pair<E, std::string_view>, N>;

constexpr Table<ExecStatus, 6> kExec{{{ExecStatus::accepted, "accepted"}, {ExecStatus::running, "running"}, {ExecStatus::succeeded, "succeeded"},
	{ExecStatus::failed, "failed"}, {ExecStatus::cancelled, "cancelled"}, {ExecStatus::timed_out, "timed_out"}}};
constexpr Table<Effect, 4> kEffect{{{Effect::none, "none"}, {Effect::committed, "committed"}, {Effect::partial, "partial"}, {Effect::unknown, "unknown"}}};
constexpr Table<KickObservation, 6> kObservation{{{KickObservation::prepared, "prepared"}, {KickObservation::sent, "sent"},
	{KickObservation::accepted, "accepted"}, {KickObservation::running, "running"}, {KickObservation::unknown, "unknown"}, {KickObservation::terminal, "terminal"}}};
constexpr Table<KickDisposition, 3> kDisposition{{{KickDisposition::none, "none"}, {KickDisposition::withdrawn_before_send, "withdrawn-before-send"},
	{KickDisposition::not_accepted, "not-accepted"}}};
constexpr Table<RunStatus, 9> kRun{{{RunStatus::running, "running"}, {RunStatus::waiting_person, "waiting_person"}, {RunStatus::blocked, "blocked"},
	{RunStatus::paused, "paused"}, {RunStatus::cancelling, "cancelling"}, {RunStatus::completed, "completed"}, {RunStatus::failed, "failed"},
	{RunStatus::cancelled, "cancelled"}, {RunStatus::timed_out, "timed_out"}}};
constexpr Table<DecisionStatus, 5> kDecision{{{DecisionStatus::open, "open"}, {DecisionStatus::consumed, "consumed"}, {DecisionStatus::denied, "denied"},
	{DecisionStatus::expired, "expired"}, {DecisionStatus::superseded, "superseded"}}};
constexpr Table<DecisionChoice, 4> kChoice{{{DecisionChoice::allow, "allow"}, {DecisionChoice::deny, "deny"}, {DecisionChoice::hold, "hold"},
	{DecisionChoice::request_cancel, "request-cancel"}}};

template <class E, std::size_t N>
constexpr std::string_view name_in(const Table<E, N>& table, E value) {
	const auto found = std::ranges::find(table, value, &std::pair<E, std::string_view>::first);
	return found == table.end() ? std::string_view("?") : found->second;
}
template <class E, std::size_t N>
constexpr std::optional<E> parse_in(const Table<E, N>& table, std::string_view text) {
	const auto found = std::ranges::find(table, text, &std::pair<E, std::string_view>::second);
	return found == table.end() ? std::nullopt : std::optional(found->first);
}

} // namespace

std::string_view name_of(ExecStatus value) { return name_in(kExec, value); }
std::string_view name_of(Effect value) { return name_in(kEffect, value); }
std::string_view name_of(KickObservation value) { return name_in(kObservation, value); }
std::string_view name_of(KickDisposition value) { return name_in(kDisposition, value); }
std::string_view name_of(RunStatus value) { return name_in(kRun, value); }
std::string_view name_of(DecisionStatus value) { return name_in(kDecision, value); }
std::string_view name_of(DecisionChoice value) { return name_in(kChoice, value); }

std::optional<ExecStatus> parse_exec_status(std::string_view text) { return parse_in(kExec, text); }
std::optional<Effect> parse_effect(std::string_view text) { return parse_in(kEffect, text); }
std::optional<KickObservation> parse_kick_observation(std::string_view text) { return parse_in(kObservation, text); }
std::optional<KickDisposition> parse_kick_disposition(std::string_view text) { return parse_in(kDisposition, text); }
std::optional<RunStatus> parse_run_status(std::string_view text) { return parse_in(kRun, text); }
std::optional<DecisionStatus> parse_decision_status(std::string_view text) { return parse_in(kDecision, text); }
std::optional<DecisionChoice> parse_decision_choice(std::string_view text) { return parse_in(kChoice, text); }

bool can_move(ExecStatus from, ExecStatus to) {
	if (is_terminal(from)) return false;
	if (from == to) return true;
	return from == ExecStatus::accepted || is_terminal(to);
}

bool can_move(KickObservation from, KickObservation to) {
	using K = KickObservation;
	if (from == K::terminal || to == K::prepared) return false;
	if (from == K::prepared) return to == K::sent;
	if (to == K::sent) return false;
	//進捗の後の accepted は古い知らせ
	if (from == K::running && to == K::accepted) return false;
	return true;
}

bool can_move(RunStatus from, RunStatus to) {
	using R = RunStatus;
	if (is_terminal(from)) return false;
	if (from == to) return true;
	if (from == R::cancelling) return is_terminal(to) || to == R::blocked;
	return true;
}

AnswerVerdict judge_answer(const AnswerInput& input) {
	if (input.choice == DecisionChoice::request_cancel) return AnswerVerdict::cancel_path;
	switch (input.status) {
	case DecisionStatus::open:
		if (input.past_expiry) return AnswerVerdict::expire;
		if (input.choice == DecisionChoice::allow) return AnswerVerdict::consume;
		if (input.choice == DecisionChoice::deny) return AnswerVerdict::deny;
		return AnswerVerdict::keep_open;
	case DecisionStatus::consumed:
	case DecisionStatus::denied:
		return input.same_person && input.settled_choice == input.choice ? AnswerVerdict::replay : AnswerVerdict::conflict;
	case DecisionStatus::expired:
	case DecisionStatus::superseded:
		return AnswerVerdict::not_open;
	}
	return AnswerVerdict::not_open;
}

RunStatus settle_while_cancelling(const CancelSettleInput& input) {
	//効果が分からない・部分的なら、人が照合するまで終端にしない
	if (input.effect == Effect::partial || input.effect == Effect::unknown) return RunStatus::blocked;
	switch (input.status) {
	case ExecStatus::succeeded: return input.completes_run ? RunStatus::completed : RunStatus::cancelled;
	case ExecStatus::failed: return RunStatus::failed;
	case ExecStatus::timed_out: return RunStatus::timed_out;
	case ExecStatus::cancelled: return RunStatus::cancelled;
	case ExecStatus::accepted:
	case ExecStatus::running: break;
	}
	return RunStatus::cancelling;
}

} // namespace concordia::ana
