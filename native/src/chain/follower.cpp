// Domain: service-chain
#include "chain/follower.hpp"

#include "chain/json_bridge.hpp"

#include <portus/cbor.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

namespace concordia::chain {

namespace {

//契約に合わない封筒を続けて送る相手に、確かめ直しを続けない
constexpr int kMaxBroken = 3;

struct Leaving {};	//続きを待っている接続が畳まれる

struct Heard {
	std::uint64_t turn = 0;	//送った回
	bool push = false;
	//封筒、断り、切れた、畳まれる。空は契約に合わない封筒
	std::variant<std::monostate, portus::ChainEnvelope, celeritas::Refused, celeritas::Lost, Leaving> what;
};

//接続の糸から、待っている糸へ渡す。Thread-safety: thread-safe
class Mailbox {
public:
	void put(Heard heard) {
		{
			const std::lock_guard lock(mutex_);
			heard_.push_back(std::move(heard));
		}
		changed_.notify_all();
	}
	void stop() {
		{
			const std::lock_guard lock(mutex_);
			stopped_ = true;
		}
		changed_.notify_all();
	}
	//何か来るか、止まるか、wait が過ぎるまで待つ
	std::optional<Heard> take(std::chrono::milliseconds wait) {
		std::unique_lock lock(mutex_);
		changed_.wait_for(lock, wait, [this] { return stopped_ || !heard_.empty(); });
		if (stopped_ || heard_.empty()) return std::nullopt;
		auto out = std::move(heard_.front());
		heard_.pop_front();
		return out;
	}

private:
	std::mutex mutex_;
	std::condition_variable changed_;
	std::deque<Heard> heard_;
	bool stopped_ = false;
};

//登録を必ず外す
class Registered {
public:
	Registered(StopSwitch& stop, std::function<void()> wake) : stop_(stop), id_(stop.add(std::move(wake))) {}
	~Registered() { stop_.remove(id_); }
	Registered(const Registered&) = delete;
	Registered& operator=(const Registered&) = delete;

private:
	StopSwitch& stop_;
	const std::uint64_t id_;
};

class Following {
public:
	Following(const OperationLedger::Operation& operation, const FollowDeps& deps, const FollowTiming& timing)
		: operation_(operation), deps_(deps), timing_(timing), retry_ms_(timing.first_retry_ms), answered_(operation.envelope.has_value()),
		  call_(context(operation), call_timing(operation, deps.now_ms(), timing), deps.now_ms()) {}

	Followed run(bool fresh) {
		const Registered registered(*deps_.stop, [box = box_] { box->stop(); });
		plan(fresh ? Ask::execute : Ask::read, deps_.now_ms());
		while (!end_) {
			if (deps_.stop->stopped()) {
				end_ = FollowEnd::stopped;
				break;
			}
			const auto now = deps_.now_ms();
			if (now >= give_up_at()) {
				end_ = FollowEnd::unknown;
				break;
			}
			if (ask_ == Ask::none && !asking_ && call_.check_due().value_or(now + 1) <= now) plan(Ask::read, now);
			if (ask_ != Ask::none && ask_at_ <= now) send(now);
			if (const auto heard = box_->take(std::chrono::milliseconds(next_look(deps_.now_ms())))) hear(*heard);
		}
		forget_all();
		return {*end_, std::move(call_), std::move(refused_)};
	}

private:
	enum class Ask : std::uint8_t { none, execute, read };

	static portus::ChainContext context(const OperationLedger::Operation& operation) {
		portus::ChainContext out;
		out.chain = operation.run;
		out.call = operation.call;
		out.unit_limit = operation.order.at("ctx").at("unitLimit").get<std::size_t>();
		out.wait_ms = operation.wait_ms;
		out.deadline_ms = operation.deadline;
		return out;
	}
	static portus::ChainCallTiming call_timing(const OperationLedger::Operation& operation, std::int64_t now, const FollowTiming& timing) {
		portus::ChainCallTiming out;
		out.wait_ms = operation.wait_ms;
		out.timeout_ms = std::max<std::int64_t>(operation.deadline - now, 0);
		out.margin_ms = timing.margin_ms;
		return out;
	}
	[[nodiscard]] std::int64_t give_up_at() const { return operation_.deadline + timing_.margin_ms + timing_.give_up_ms; }
	//この後に受け付けられることが無くなる時刻
	[[nodiscard]] std::int64_t closed_at() const { return operation_.accept_by + timing_.margin_ms; }

	[[nodiscard]] std::int64_t next_look(std::int64_t now) const {
		auto at = give_up_at();
		if (ask_ != Ask::none) at = std::min(at, ask_at_);
		else if (!asking_) at = std::min(at, call_.check_due().value_or(at));
		return std::max<std::int64_t>(at - now, 0);
	}
	void plan(Ask ask, std::int64_t at) {
		ask_ = ask;
		ask_at_ = at;
	}
	std::int64_t back_off() { return std::exchange(retry_ms_, std::min(retry_ms_ * 2, timing_.longest_retry_ms)); }

	void send(std::int64_t now) {
		const bool execute = ask_ == Ask::execute;
		if (execute && now >= operation_.accept_by) {
			//一度も送っていないまま、受け付ける期限が過ぎた
			end_ = FollowEnd::not_accepted;
			return;
		}
		auto auth = deps_.service_auth();
		const auto params = execute ? to_portus(operation_.order) : portus::to_json(call_.read_request());
		auto body = portus::cbor_encode(params).bytes;
		if (auth.empty() || !body) return plan(ask_, deps_.now_ms() + back_off());
		ask_ = Ask::none;
		asking_ = true;
		asked_ = execute ? Ask::execute : Ask::read;
		if (!execute) call_.read_sent(now);
		const auto turn = ++turn_;
		const auto chain = operation_.run;
		const auto call = operation_.call;
		//封筒の形はここ (接続の糸) で確かめる。合わなければ接続を切らせる
		const auto envelope = [box = box_, turn, chain, call](const portus::Json& body_json, bool push) {
			auto parsed = portus::parse_chain_envelope(body_json).value;
			const bool good = parsed && parsed->chain == chain && parsed->call == call;
			const bool pending = good && parsed->state == portus::ChainState::pending;
			Heard heard{turn, push, {}};
			if (good) heard.what = std::move(*parsed);
			box->put(std::move(heard));
			return !good ? celeritas::Next::Broken : pending ? celeritas::Next::Pending : celeritas::Next::Finished;
		};
		//答えが来たら、続きの届け先はこの要求へ移る。前の要求は終わりの印が来ないので、ここで渡さないと番号が空かない
		auto replaces = tickets_;
		tickets_.push_back(deps_.peer.send(
			{.operation = execute ? deps_.spec.operation : portus::kReadChainOperation,
				.contract_version = execute ? deps_.spec.contract_version : portus::kChainContractVersion,
				.service_auth = std::move(auth),
				.subject_auth = {},
				.params = std::move(*body)},
			std::chrono::milliseconds(operation_.wait_ms + timing_.margin_ms),
			{.response = [envelope](const portus::Json& json) { return envelope(json, false); },
				.error = [box = box_, turn](const celeritas::Refused& refused) { box->put({turn, false, refused}); },
				.push = [envelope](const portus::Json& json) { return envelope(json, true); },
				.lost = [box = box_, turn](celeritas::Lost lost, const std::string&) { box->put({turn, false, lost}); },
				.leaving = [box = box_, turn] { box->put({turn, false, Leaving{}}); }},
			std::move(replaces)));
	}

	void hear(const Heard& heard) {
		if (const auto* envelope = std::get_if<portus::ChainEnvelope>(&heard.what)) return on_envelope(*envelope, heard);
		if (const auto* refused = std::get_if<celeritas::Refused>(&heard.what)) return on_refused(*refused, heard);
		if (const auto* lost = std::get_if<celeritas::Lost>(&heard.what)) return on_lost(*lost, heard);
		if (std::holds_alternative<Leaving>(heard.what)) {
			//続きはこの接続でも届くが、長く続きうるので、新しい接続で受け取り直す
			if (heard.turn == turn_ && !asking_ && ask_ == Ask::none) plan(Ask::read, deps_.now_ms());
			return;
		}
		on_broken();
	}
	void on_broken() {
		//接続は切れる。続きは lost の後に確かめ直す
		if (++broken_ >= kMaxBroken) end_ = FollowEnd::unknown;
	}
	void on_envelope(const portus::ChainEnvelope& envelope, const Heard& heard) {
		const auto applied = call_.apply(envelope, deps_.now_ms());
		if (applied == portus::ChainCall::Applied::broken || applied == portus::ChainCall::Applied::other_chain) return on_broken();
		answered_ = true;
		retry_ms_ = timing_.first_retry_ms;
		if (!heard.push && heard.turn == turn_) asking_ = false;
		if (applied == portus::ChainCall::Applied::advanced && deps_.advanced) deps_.advanced(call_);
		if (call_.finished()) end_ = FollowEnd::finished;
	}
	void on_refused(const celeritas::Refused& refused, const Heard& heard) {
		if (heard.turn != turn_) return;
		asking_ = false;
		if (refused.code == deps_.spec.unauthenticated || refused.code == static_cast<std::uint16_t>(portus::ChainError::unauthenticated)) deps_.auth_refused();
		const auto now = deps_.now_ms();
		if (asked_ == Ask::execute) {
			refused_ = refused;
			//やり直してよい断りでも、受け付けられていないことを確かめてから返す
			if (refused.retryable) return plan(Ask::read, now);
			end_ = FollowEnd::refused;
			return;
		}
		//受け付けないという答えはもう聞いている。違うと分かる物が来なければ、そのまま返す
		if (refused_ && !answered_) {
			end_ = FollowEnd::refused;
			return;
		}
		const bool absent = refused.code == static_cast<std::uint16_t>(portus::ChainError::not_found);
		if (absent && !answered_) {
			if (deps_.spec.resend_absent) return plan(Ask::execute, now + back_off());
			if (now >= closed_at()) end_ = FollowEnd::not_accepted;
			else plan(Ask::read, std::min(now + back_off(), closed_at()));	//まだ届いていないだけかもしれない
			return;
		}
		if (absent || refused.code == static_cast<std::uint16_t>(portus::ChainError::gone)) {
			end_ = FollowEnd::unknown;
			return;
		}
		plan(Ask::read, now + back_off());
	}
	void on_lost(celeritas::Lost lost, const Heard& heard) {
		if (heard.turn != turn_) return;
		asking_ = false;
		const auto now = deps_.now_ms();
		if (refused_ && !answered_) {
			end_ = FollowEnd::refused;
			return;
		}
		if (lost == celeritas::Lost::NotSent && asked_ == Ask::execute) return plan(Ask::execute, now + back_off());
		//続きを待つ間の切断は、すぐに確かめる
		plan(Ask::read, lost == celeritas::Lost::Interrupted ? now : now + back_off());
	}
	void forget_all() {
		for (const auto ticket : tickets_) deps_.peer.forget(ticket);
	}

	const OperationLedger::Operation& operation_;
	const FollowDeps& deps_;
	const FollowTiming timing_;
	const std::shared_ptr<Mailbox> box_ = std::make_shared<Mailbox>();
	std::int64_t retry_ms_;
	bool answered_;	//受け付けられたと分かっている
	portus::ChainCall call_;
	std::optional<FollowEnd> end_;
	std::optional<celeritas::Refused> refused_;
	Ask ask_ = Ask::none;
	std::int64_t ask_at_ = 0;
	Ask asked_ = Ask::none;	//最後に送った物
	bool asking_ = false;	//送って、答えを待っている
	std::uint64_t turn_ = 0;
	int broken_ = 0;
	std::vector<celeritas::Peer::Ticket> tickets_;
};

} // namespace

std::uint64_t StopSwitch::add(std::function<void()> wake) {
	std::unique_lock lock(mutex_);
	const auto id = next_++;
	if (stopped_) {
		lock.unlock();
		wake();
		return id;
	}
	wakes_.emplace(id, std::move(wake));
	return id;
}

void StopSwitch::remove(std::uint64_t id) {
	const std::lock_guard lock(mutex_);
	wakes_.erase(id);
}

void StopSwitch::stop() {
	const std::lock_guard lock(mutex_);
	stopped_ = true;
	changed_.notify_all();
	for (const auto& [id, wake] : wakes_) wake();
}

bool StopSwitch::wait_for(std::chrono::milliseconds pause) {
	std::unique_lock lock(mutex_);
	return changed_.wait_for(lock, pause, [this] { return stopped_; });
}

bool StopSwitch::stopped() const {
	const std::lock_guard lock(mutex_);
	return stopped_;
}

Followed follow(const OperationLedger::Operation& operation, bool fresh, const FollowDeps& deps, const FollowTiming& timing) {
	return Following(operation, deps, timing).run(fresh);
}

const portus::ChainProblem* first_failure(const portus::ChainCall& call) {
	const portus::ChainUnit* first = nullptr;
	for (const auto& [id, unit] : call.units()) {
		if (!unit.error || unit.status != portus::UnitStatus::failed || unit.error->kind == "child-failed") continue;
		if (first == nullptr || unit.seq < first->seq) first = &unit;
	}
	return first != nullptr ? &*first->error : nullptr;
}

celeritas::Answer ask(celeritas::Outgoing request, std::chrono::milliseconds wait, const celeritas::Peer& peer, StopSwitch& stop) {
	struct State {
		std::mutex mutex;
		std::condition_variable changed;
		std::optional<celeritas::Answer> answer;
		void put(celeritas::Answer value) {
			{
				const std::lock_guard lock(mutex);
				if (!answer) answer = std::move(value);
			}
			changed.notify_all();
		}
	};
	const auto state = std::make_shared<State>();
	const Registered registered(stop, [state] { state->put({}); });
	const auto ticket = peer.send(std::move(request), wait,
		{.response =
				[state](const portus::Json& body) {
					celeritas::Answer answer;
					answer.body = body;
					state->put(std::move(answer));
					return celeritas::Next::Finished;
				},
			.error =
				[state](const celeritas::Refused& refused) {
					celeritas::Answer answer;
					answer.refused = refused;
					state->put(std::move(answer));
				},
			.push = {},
			.lost =
				[state](celeritas::Lost lost, const std::string& reason) {
					celeritas::Answer answer;
					answer.lost = lost;
					answer.reason = reason;
					state->put(std::move(answer));
				}});
	std::unique_lock lock(state->mutex);
	state->changed.wait(lock, [&state] { return state->answer.has_value(); });
	auto out = std::move(*state->answer);
	lock.unlock();
	peer.forget(ticket);
	return out;
}

} // namespace concordia::chain
