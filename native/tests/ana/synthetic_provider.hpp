// Domain: ana-engine
// 合成の提供者 (実サービスの代わり)。受付の台帳を持ち、同じ依頼を二度実行しない。届かない・応答が消える・逆順などを起こせる。
// 台帳 (Books) は提供者の外に置けるので、提供者だけを作り直した「再起動」も試せる。
#pragma once
#include "ana/services/provider.hpp"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana::test {

struct Books {
	struct Row {
		ExecuteRequest request;
		Snapshot snapshot;
		std::optional<Result> result;
		std::string cancel_id;
	};
	std::map<std::string, Row> rows;	//kick → 受付
	std::int64_t effects = 0;	//確定した書込の回数
};

class SyntheticProvider : public ProviderClient {
public:
	//1 回の Execute に対する振る舞い
	enum class Delivery { normal, reply_lost, never_arrives };

	SyntheticProvider(Json catalog, std::shared_ptr<Books> books, std::function<std::int64_t()> now)
		: catalog_(parse_catalog(catalog).value()), books_(std::move(books)), now_(std::move(now)) {}

	bool durable = true;
	bool online = true;	//false なら全部の呼び出しが届かない
	std::vector<Delivery> deliveries;	//Execute ごとに前から使う。無くなれば normal
	std::vector<ErrorCode> refusals;	//受付の前に返す拒否。前から使う
	std::vector<ErrorCode> cancel_refusals;
	std::vector<ExecuteRequest> executes;	//届いた Execute
	std::vector<CancelRequest> cancels;
	std::vector<std::optional<std::string>> proofs;	//Execute に付いていた委譲
	//受け付けた依頼の終わり方。空なら進行中のまま (progress・complete で進める)
	std::function<std::optional<Result>(const ExecuteRequest&)> answer;

	Books::Row& row(const std::string& kick) { return books_->rows.at(kick); }
	Books& books() { return *books_; }

	void progress(const std::string& kick) {
		auto& r = row(kick);
		r.snapshot.status = ExecStatus::running;
		++r.snapshot.seq;
	}
	void complete(const std::string& kick, Result result) {
		auto& r = row(kick);
		r.snapshot.status = result.status;
		r.snapshot.effect = result.effect;
		r.snapshot.cancel_pending = false;
		r.snapshot.result_id = result.id;
		++r.snapshot.seq;
		if (result.effect == Effect::committed) ++books_->effects;
		r.result = std::move(result);
	}
	ReportEventRequest event(const std::string& kick, const std::string& event_id) {
		const auto& r = row(kick);
		ReportEventRequest out;
		out.ctx = {r.request.ctx.tenant, r.request.ctx.project, "ev-chain", "ev-" + event_id, std::nullopt};
		out.target = r.request.target;
		out.event_id = event_id;
		out.kind = r.result ? EventKind::terminal : r.snapshot.cancel_pending ? EventKind::cancel_requested : r.snapshot.status == ExecStatus::accepted ? EventKind::accepted : EventKind::running;
		out.snapshot = r.snapshot;
		out.result = r.result;
		return out;
	}

	Result result(const ExecuteRequest& request, ExecStatus status) const {
		Result out;
		out.id = "res-" + request.target.kick;
		out.kick = request.target.kick;
		out.attempt = request.target.attempt;
		out.status = status;
		out.started_at = out.finished_at = now_();
		return out;
	}
	Result succeeded(const ExecuteRequest& request, std::string outcome, Json refs, Effect effect = Effect::none, std::vector<EntityState> entities = {}) const {
		auto out = result(request, ExecStatus::succeeded);
		out.outcome = std::move(outcome);
		out.refs = std::move(refs);
		out.effect = effect;
		out.entities = std::move(entities);
		return out;
	}
	Result failed(const ExecuteRequest& request, std::string kind, bool retryable = false, Effect effect = Effect::none) const {
		auto out = result(request, ExecStatus::failed);
		out.error = Problem{std::move(kind), retryable, std::nullopt};
		out.effect = effect;
		return out;
	}
	Result cancelled(const std::string& kick) {
		auto out = result(row(kick).request, ExecStatus::cancelled);
		out.cancel_id = row(kick).cancel_id;
		return out;
	}

	CallResult<DescribeReply> describe(const DescribeRequest&, const CallAuth&) override {
		if (!online) return lost<DescribeReply>();
		return Replied<DescribeReply>{{catalog_.raw, catalog_.decl_rev}, "complete", {}};
	}
	CallResult<ExecuteReply> execute(const ExecuteRequest& request, const CallAuth& auth) override {
		const auto how = deliveries.empty() ? Delivery::normal : deliveries.front();
		if (!deliveries.empty()) deliveries.erase(deliveries.begin());
		if (!online || how == Delivery::never_arrives) return lost<ExecuteReply>();
		if (!refusals.empty()) {
			const auto code = refusals.front();
			refusals.erase(refusals.begin());
			return refuse<ExecuteReply>(code);
		}
		executes.push_back(request);
		proofs.push_back(auth.subject_proof);
		receive(request);
		if (how == Delivery::reply_lost) return lost<ExecuteReply>();
		const auto& r = row(request.target.kick);
		return Replied<ExecuteReply>{{r.snapshot, r.result}, "complete", {}};
	}
	//応答とは別に、遅れて届いた Execute。受付の期限を過ぎていれば何も起きない
	void arrive_late(const ExecuteRequest& request) {
		if (now_() <= request.accept_by) receive(request);
	}
	CallResult<Snapshot> get_status(const GetStatusRequest& request, const CallAuth&) override {
		if (!online) return lost<Snapshot>();
		const auto found = books_->rows.find(request.target.kick);
		if (found == books_->rows.end()) return refuse<Snapshot>(ErrorCode::not_found);
		return Replied<Snapshot>{found->second.snapshot, "complete", {}};
	}
	CallResult<ExecuteReply> get_result(const GetResultRequest& request, const CallAuth&) override {
		if (!online) return lost<ExecuteReply>();
		const auto found = books_->rows.find(request.target.kick);
		if (found == books_->rows.end()) return refuse<ExecuteReply>(ErrorCode::not_found);
		if (!found->second.result) return refuse<ExecuteReply>(ErrorCode::not_ready);
		return Replied<ExecuteReply>{{found->second.snapshot, found->second.result}, "complete", {}};
	}
	CallResult<CancelReply> cancel(const CancelRequest& request, const CallAuth&) override {
		cancels.push_back(request);
		if (!online) return lost<CancelReply>();
		if (!cancel_refusals.empty()) {
			const auto code = cancel_refusals.front();
			cancel_refusals.erase(cancel_refusals.begin());
			return refuse<CancelReply>(code);
		}
		auto& r = row(request.target.kick);
		if (r.result) return Replied<CancelReply>{{CancelDisposition::already_terminal, r.snapshot}, "complete", {}};
		if (request.expected_seq != r.snapshot.seq) return refuse<CancelReply>(ErrorCode::stale_cancel);
		r.cancel_id = request.cancel_id;
		r.snapshot.cancel_pending = true;
		++r.snapshot.seq;
		return Replied<CancelReply>{{CancelDisposition::requested, r.snapshot}, "complete", {}};
	}
	[[nodiscard]] bool durable_ledger() const override { return durable; }

private:
	void receive(const ExecuteRequest& request) {
		if (books_->rows.contains(request.target.kick)) return;
		Books::Row row;
		row.request = request;
		row.snapshot.execution = "exec-" + request.target.kick;
		row.snapshot.observed_at = now_();
		books_->rows.emplace(request.target.kick, std::move(row));
		if (answer) {
			if (auto done = answer(request)) complete(request.target.kick, std::move(*done));
		}
	}
	template <class T>
	static CallResult<T> lost() {
		CallFailure failure;
		failure.message = "synthetic: no reply";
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
	std::shared_ptr<Books> books_;
	std::function<std::int64_t()> now_;
};

} // namespace concordia::ana::test
