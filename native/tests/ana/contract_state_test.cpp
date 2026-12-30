// Domain: ana-engine
#include "ana/contract/state.hpp"

#include <lapilli/test/check.hpp>

#include <string>

using namespace concordia::ana;

LAPILLI_TEST("terminal executions never move") {
	for (const auto from : {ExecStatus::succeeded, ExecStatus::failed, ExecStatus::cancelled, ExecStatus::timed_out}) {
		for (const auto to : {ExecStatus::accepted, ExecStatus::running, ExecStatus::succeeded, ExecStatus::failed}) LAPILLI_CHECK(!can_move(from, to));
	}
	LAPILLI_CHECK(can_move(ExecStatus::accepted, ExecStatus::succeeded));
	LAPILLI_CHECK(!can_move(ExecStatus::running, ExecStatus::accepted));
}

LAPILLI_TEST("a kick is sent once and unknown is not a terminal") {
	using K = KickObservation;
	LAPILLI_CHECK(can_move(K::prepared, K::sent));
	LAPILLI_CHECK(!can_move(K::prepared, K::unknown));
	LAPILLI_CHECK(!can_move(K::unknown, K::sent));
	LAPILLI_CHECK(!can_move(K::sent, K::prepared));
	LAPILLI_CHECK(can_move(K::sent, K::unknown));
	LAPILLI_CHECK(can_move(K::unknown, K::running));
	LAPILLI_CHECK(!can_move(K::terminal, K::unknown));
}

LAPILLI_TEST("a cancelling run never returns to work") {
	using R = RunStatus;
	for (const auto to : {R::running, R::waiting_person, R::paused}) LAPILLI_CHECK(!can_move(R::cancelling, to));
	for (const auto to : {R::cancelled, R::failed, R::timed_out, R::completed, R::blocked}) LAPILLI_CHECK(can_move(R::cancelling, to));
	LAPILLI_CHECK(!can_move(R::completed, R::running));
}

LAPILLI_TEST("answers follow the C3 table") {
	using V = AnswerVerdict;
	using C = DecisionChoice;
	using D = DecisionStatus;
	LAPILLI_CHECK(judge_answer({.status = D::open, .choice = C::allow}) == V::consume);
	LAPILLI_CHECK(judge_answer({.status = D::open, .choice = C::deny}) == V::deny);
	LAPILLI_CHECK(judge_answer({.status = D::open, .choice = C::hold}) == V::keep_open);
	LAPILLI_CHECK(judge_answer({.status = D::open, .choice = C::allow, .past_expiry = true}) == V::expire);
	LAPILLI_CHECK(judge_answer({.status = D::consumed, .choice = C::allow, .settled_choice = C::allow, .same_person = true}) == V::replay);
	LAPILLI_CHECK(judge_answer({.status = D::consumed, .choice = C::allow, .settled_choice = C::allow, .same_person = false}) == V::conflict);
	LAPILLI_CHECK(judge_answer({.status = D::consumed, .choice = C::deny, .settled_choice = C::allow, .same_person = true}) == V::conflict);
	LAPILLI_CHECK(judge_answer({.status = D::superseded, .choice = C::allow}) == V::not_open);
	LAPILLI_CHECK(judge_answer({.status = D::expired, .choice = C::hold}) == V::not_open);
	for (const auto status : {D::open, D::consumed, D::denied, D::expired, D::superseded}) {
		LAPILLI_CHECK(judge_answer({.status = status, .choice = C::request_cancel}) == V::cancel_path);
	}
}

LAPILLI_TEST("cancel, failure and expiry stay distinct when they race") {
	LAPILLI_CHECK(settle_while_cancelling({.status = ExecStatus::cancelled}) == RunStatus::cancelled);
	LAPILLI_CHECK(settle_while_cancelling({.status = ExecStatus::failed}) == RunStatus::failed);
	LAPILLI_CHECK(settle_while_cancelling({.status = ExecStatus::timed_out}) == RunStatus::timed_out);
	LAPILLI_CHECK(settle_while_cancelling({.status = ExecStatus::succeeded, .effect = Effect::committed}) == RunStatus::cancelled);
	LAPILLI_CHECK(settle_while_cancelling({.status = ExecStatus::succeeded, .effect = Effect::committed, .completes_run = true}) == RunStatus::completed);
	LAPILLI_CHECK(settle_while_cancelling({.status = ExecStatus::failed, .effect = Effect::partial}) == RunStatus::blocked);
	LAPILLI_CHECK(settle_while_cancelling({.status = ExecStatus::cancelled, .effect = Effect::unknown}) == RunStatus::blocked);
}

LAPILLI_TEST("every state name round-trips") {
	for (int i = 0; i <= static_cast<int>(RunStatus::timed_out); ++i) {
		const auto value = static_cast<RunStatus>(i);
		LAPILLI_CHECK(parse_run_status(name_of(value)) == value);
	}
	for (int i = 0; i <= static_cast<int>(KickObservation::terminal); ++i) {
		const auto value = static_cast<KickObservation>(i);
		LAPILLI_CHECK(parse_kick_observation(name_of(value)) == value);
	}
	LAPILLI_CHECK(!parse_run_status("done"));
}
