// Domain: ana-engine
// 受入試験の提供者 (QA)。共通 IF 案 §7.1〜§7.4 の提供者側の約束だけから書いた。開発用の synthetic_provider とは別の物。
//   - 受付は kick と (idem, 試行) で一意。前の kick に受付があれば、新しい kick を受けずにその現状を返す (提案 C5)
//   - 受付の期限を過ぎた依頼・許可の無い書込は受け付けない。取消の同一性は cancelId・対象・理由 (提案 C7)
//   - 効果の確定は idem ごとに数える。通信の消失・遅着・例外は呼び出しごとに指定する
#pragma once
#include "ana/services/provider.hpp"

#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::ana::acceptance {

class Site final : public ProviderClient {
public:
	enum class Wire { ok, request_lost, reply_lost, late, broken };
	struct Row {
		ExecuteRequest request;
		std::vector<Snapshot> trail;	//seq ごとの写し
		std::optional<Result> result;
		std::string cancel_id;
		std::string cancel_reason;
		[[nodiscard]] const Snapshot& now() const { return trail.back(); }
	};

	Site(const Json& catalog, std::function<std::int64_t()> clock) : catalog_(parse_catalog(catalog).value()), clock_(std::move(clock)) {}

	bool online = true;
	bool durable = true;
	bool blind = false;	//受付の記録を見失い、照会に NOT_FOUND を返す
	std::deque<Wire> wires;	//Execute ごと。空なら ok
	std::deque<Wire> cancel_wires;
	std::deque<ErrorCode> refusals;
	std::vector<ExecuteRequest> called;	//Cc が出した Execute (届いたかは問わない)
	std::vector<std::optional<std::string>> proofs;
	std::vector<CancelRequest> cancels;
	std::int64_t requests = 0;	//Cc からの要求の総数 (Describe を除く)
	std::map<std::string, Row> rows;
	std::map<std::string, int> commits;	//idem → 確定した回数
	//受け付けた後の終わり方。無ければ accepted のまま
	std::function<std::optional<Result>(const ExecuteRequest&)> behave;
	std::function<void(const ExecuteRequest&, const CallAuth&)> watch;	//Execute が出た瞬間

	void replace_catalog(const Json& catalog) { catalog_ = parse_catalog(catalog).value(); }
	[[nodiscard]] int committed() const {
		int out = 0;
		for (const auto& [idem, count] : commits) out += count;
		return out;
	}
	[[nodiscard]] int most_committed() const {
		int out = 0;
		for (const auto& [idem, count] : commits) out = std::max(out, count);
		return out;
	}
	void deliver_late() {
		const auto waiting = std::exchange(late_, {});
		for (const auto& request : waiting) (void)receive(request);
	}

	void progress(const std::string& kick) { step(rows.at(kick), ExecStatus::running); }
	void finish(const std::string& kick, Result result) {
		auto& row = rows.at(kick);
		if (row.result) throw std::logic_error("site: 終端は変えられない");
		row.result = std::move(result);
		auto& snapshot = step(row, row.result->status);
		snapshot.effect = row.result->effect;
		snapshot.cancel_pending = false;
		snapshot.result_id = row.result->id;
		if (snapshot.effect == Effect::committed) ++commits[row.request.idem];
	}

	Result make(const ExecuteRequest& r, ExecStatus status, Effect effect = Effect::none) const {
		Result out;
		out.id = "end-" + r.target.kick;
		out.kick = r.target.kick;
		out.attempt = r.target.attempt;
		out.status = status;
		out.effect = effect;
		out.started_at = out.finished_at = clock_();
		return out;
	}
	Result good(const ExecuteRequest& r, std::string outcome, Json refs, Effect effect = Effect::none, std::vector<EntityState> entities = {}) const {
		auto out = make(r, ExecStatus::succeeded, effect);
		out.outcome = std::move(outcome);
		out.refs = std::move(refs);
		out.entities = std::move(entities);
		return out;
	}
	Result bad(const ExecuteRequest& r, std::string kind, bool retryable = false, Effect effect = Effect::none) const {
		auto out = make(r, ExecStatus::failed, effect);
		out.error = Problem{std::move(kind), retryable, std::nullopt};
		return out;
	}
	Result stopped(const std::string& kick) const {
		const auto& row = rows.at(kick);
		auto out = make(row.request, ExecStatus::cancelled);
		out.cancel_id = row.cancel_id;
		return out;
	}

	//seq 番目の写しの知らせ
	ReportEventRequest event(const std::string& kick, std::int64_t seq) const {
		const auto& row = rows.at(kick);
		ReportEventRequest out;
		out.ctx = {row.request.ctx.tenant, row.request.ctx.project, "ev-chain", "ev-call", std::nullopt};
		out.target = row.request.target;
		out.event_id = "ev-" + kick + "-" + std::to_string(seq);
		out.snapshot = row.trail.at(static_cast<std::size_t>(seq - 1));
		const auto status = out.snapshot.status;
		if (is_terminal(status)) {
			out.kind = EventKind::terminal;
			out.result = row.result;
		} else {
			out.kind = out.snapshot.cancel_pending ? EventKind::cancel_requested : status == ExecStatus::accepted ? EventKind::accepted : EventKind::running;
		}
		return out;
	}

	CallResult<DescribeReply> describe(const DescribeRequest&, const CallAuth&) override {
		if (!online) return lost<DescribeReply>();
		return Replied<DescribeReply>{{catalog_.raw, catalog_.decl_rev}, "complete", {}};
	}
	CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) override {
		++requests;
		called.push_back(request);
		proofs.push_back(auth.subject_proof);
		if (watch) watch(request, auth);
		const auto wire = next(wires);
		if (!online || wire == Wire::request_lost) return lost<ExecuteReply>();
		if (wire == Wire::broken) throw std::runtime_error("site: 接続が壊れた");
		if (wire == Wire::late) {
			late_.push_back(request);
			return lost<ExecuteReply>();
		}
		if (!refusals.empty()) {
			const auto code = refusals.front();
			refusals.pop_front();
			return refuse<ExecuteReply>(code);
		}
		const auto seen = receive(request);
		if (wire == Wire::reply_lost) return lost<ExecuteReply>();
		if (!seen) return refuse<ExecuteReply>(seen.error());
		const auto& row = rows.at(*seen);
		return Replied<ExecuteReply>{{row.now(), row.result}, "complete", {}};
	}
	CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth&) override {
		++requests;
		if (!online) return lost<Snapshot>();
		const auto found = rows.find(request.target.kick);
		if (blind || found == rows.end()) return refuse<Snapshot>(ErrorCode::not_found);
		return Replied<Snapshot>{found->second.now(), "complete", {}};
	}
	CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth&) override {
		++requests;
		if (!online) return lost<ExecuteReply>();
		const auto found = rows.find(request.target.kick);
		if (blind || found == rows.end()) return refuse<ExecuteReply>(ErrorCode::not_found);
		if (!found->second.result) return refuse<ExecuteReply>(ErrorCode::not_ready);
		return Replied<ExecuteReply>{{found->second.now(), found->second.result}, "complete", {}};
	}
	CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth&) override {
		++requests;
		cancels.push_back(request);
		const auto wire = next(cancel_wires);
		if (!online || wire == Wire::request_lost) return lost<CancelReply>();
		const auto reply = stop(request);
		if (wire == Wire::reply_lost) return lost<CancelReply>();
		return reply;
	}
	[[nodiscard]] bool durable_ledger() const override { return durable; }

private:
	static Wire next(std::deque<Wire>& queue) {
		if (queue.empty()) return Wire::ok;
		const auto out = queue.front();
		queue.pop_front();
		return out;
	}
	Snapshot& step(Row& row, ExecStatus status) {
		auto next = row.now();
		next.status = status;
		++next.seq;
		next.observed_at = clock_();
		row.trail.push_back(std::move(next));
		return row.trail.back();
	}
	//受け付けた (か、もう受け付けていた) kick。断るなら理由
	std::expected<std::string, ErrorCode> receive(const ExecuteRequest& request) {
		const auto& kick = request.target.kick;
		if (const auto known = rows.find(kick); known != rows.end()) {
			if (known->second.request.input_hash != request.input_hash || known->second.request.idem != request.idem) return std::unexpected(ErrorCode::idem_conflict);
			return kick;
		}
		if (request.previous_kick) {
			const auto before = rows.find(*request.previous_kick);
			if (before != rows.end() && before->second.request.target.attempt == request.target.attempt && before->second.request.idem == request.idem) {
				return before->first;
			}
		}
		for (const auto& [other, row] : rows) {
			if (row.request.idem != request.idem) continue;
			if (row.request.input_hash != request.input_hash || row.request.target.attempt >= request.target.attempt) return std::unexpected(ErrorCode::idem_conflict);
			//新しい試行は、前が「失敗・再試行可・効果なし」のときだけ
			if (!row.result || !row.result->error || !row.result->error->retryable || row.result->effect != Effect::none) return std::unexpected(ErrorCode::precondition_failed);
		}
		if (clock_() > request.accept_by) return std::unexpected(ErrorCode::expired);
		const auto* action = catalog_.action(request.target.pin.subject);
		if (action == nullptr || request.target.pin.decl_rev != catalog_.decl_rev) return std::unexpected(ErrorCode::pin_mismatch);
		if (action->auth.human_approval) {
			if (!request.approval_id) return std::unexpected(ErrorCode::approval_required);
			//1 つの許可は、受け付けた 1 つの kick だけに使える
			if (!approvals_.insert(*request.approval_id).second) return std::unexpected(ErrorCode::approval_required);
		}
		Snapshot first;
		first.execution = "run-" + kick;
		first.observed_at = clock_();
		rows.emplace(kick, Row{request, {first}, std::nullopt, {}, {}});
		if (behave) {
			if (auto done = behave(request)) finish(kick, std::move(*done));
		}
		return kick;
	}
	CallResult<CancelReply> stop(const CancelRequest& request) {
		const auto found = rows.find(request.target.kick);
		if (found == rows.end()) return refuse<CancelReply>(ErrorCode::not_found);
		auto& row = found->second;
		if (!row.cancel_id.empty()) {
			if (row.cancel_id != request.cancel_id || row.cancel_reason != request.reason) return refuse<CancelReply>(ErrorCode::idem_conflict);
			return Replied<CancelReply>{{row.result ? CancelDisposition::already_terminal : CancelDisposition::already_requested, row.now()}, "complete", {}};
		}
		if (clock_() > request.valid_until || request.target.attempt != row.request.target.attempt || request.execution != row.now().execution) {
			return refuse<CancelReply>(ErrorCode::stale_cancel);
		}
		if (row.result) return Replied<CancelReply>{{CancelDisposition::already_terminal, row.now()}, "complete", {}};
		if (request.expected_seq != row.now().seq) return refuse<CancelReply>(ErrorCode::stale_cancel);
		row.cancel_id = request.cancel_id;
		row.cancel_reason = request.reason;
		step(row, row.now().status).cancel_pending = true;
		return Replied<CancelReply>{{CancelDisposition::requested, row.now()}, "complete", {}};
	}
	template <class T>
	static CallResult<T> lost() {
		CallFailure failure;
		failure.message = "site: 応答が無い";
		return std::unexpected(std::move(failure));
	}
	template <class T>
	static CallResult<T> refuse(ErrorCode code) {
		CallFailure failure;
		failure.kind = CallFailure::Kind::refused;
		failure.code = code;
		return std::unexpected(std::move(failure));
	}

	Catalog catalog_;
	std::function<std::int64_t()> clock_;
	std::vector<ExecuteRequest> late_;
	std::set<std::string> approvals_;
};

} // namespace concordia::ana::acceptance
