// Domain: ana-engine
// 外のエージェントの側の Nexus のふり。台帳・保存・フレームの読み書きは本物で、受けて返す相手だけが偽物。
#pragma once
#include "ana/surface_bench.hpp"
#include "federation/task_ledger.hpp"
#include "federation/task_store.hpp"

#include <atomic>
#include <deque>
#include <mutex>

namespace concordia::ana::test {

class FakeNexus {
public:
	explicit FakeNexus(std::function<std::int64_t()> now, std::string site = "dots-cloud") : site_(std::move(site)), store_(open()), ledger(deps(std::move(now))) {}

	//空きを申告する。受け入れを止めている Nexus は 0
	void claim(int capacity = 1, const std::function<void(federation::TaskCapabilities&)>& change = {}) {
		linked_ = true;
		federation::TaskClaimFrame frame;
		frame.request_id = "c-1";
		frame.capacity = capacity;
		frame.capabilities = {federation::RunnerKind::Personal, {"dots"}, {"p1"}, {federation::TaskContract::Subscription}, federation::TaskDataClass::Internal};
		if (change) change(frame.capabilities);
		send(frame);
	}
	//渡された仕事を 1 つ取る。空きが無ければ、申告し直してから見る
	std::optional<federation::TaskAssignment> poll() {
		if (auto got = taken()) return got;
		claim();
		return taken();
	}
	federation::TaskAssignment next() {
		auto got = poll();
		LAPILLI_CHECK(got.has_value());
		return *got;
	}
	void beat(const federation::TaskAssignment& task) { send(federation::TaskHeartbeatFrame{{task.assignment_id}}); }
	//結果を返し、受け取りの答えを読む。返事が無ければ "silent"
	std::string result(const federation::TaskAssignment& task, const std::string& text, federation::TaskOutcome outcome = federation::TaskOutcome::Done, std::optional<std::string> url = std::nullopt) {
		{
			const std::lock_guard lock(mutex_);
			ack_ = "silent";
		}
		send(federation::TaskResultFrame{task.assignment_id, outcome, text, std::move(url), std::nullopt});
		const std::lock_guard lock(mutex_);
		return ack_;
	}
	//台帳が気付く前に線が切れた。次に送る物は届かない
	void cut() { linked_ = false; }
	void drop() {
		cut();
		ledger.detach(site_);
	}
	[[nodiscard]] int made() const { return made_; }

private:
	//線の上の文にしてから読ませる。長さや形の制限も本物と同じになる
	void send(const federation::Frame& frame) {
		const auto read = federation::parse_frame(federation::serialize_frame(frame));
		if (!read.frame) throw std::runtime_error("the frame was refused: " + read.detail);
		ledger.handle_frame(site_, *read.frame);
	}
	std::optional<federation::TaskAssignment> taken() {
		const std::lock_guard lock(mutex_);
		if (box_.empty()) return std::nullopt;
		auto out = std::move(box_.front());
		box_.pop_front();
		return out;
	}
	bool receive(const federation::Frame& frame) {
		if (!linked_) return false;
		const auto read = federation::parse_frame(federation::serialize_frame(frame));
		LAPILLI_CHECK(read.frame.has_value());
		const std::lock_guard lock(mutex_);
		if (const auto* assign = std::get_if<federation::TaskAssignFrame>(&*read.frame)) box_.insert(box_.end(), assign->assignments.begin(), assign->assignments.end());
		if (const auto* ack = std::get_if<federation::TaskResultAckFrame>(&*read.frame)) ack_ = (ack->accepted ? "accepted" : "refused") + (ack->reason ? ":" + *ack->reason : std::string());
		return true;
	}
	lapilli::sqlite::Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return lapilli::sqlite::Database::open(dir_.file("tasks.db"), options);
	}
	federation::TaskLedgerDeps deps(std::function<std::int64_t()> now) {
		federation::TaskLedgerDeps out;
		out.send = [this](const std::string&, const federation::Frame& frame) { return receive(frame); };
		out.now = std::move(now);
		out.new_id = [this](std::string_view prefix) {
			if (prefix == "task") ++made_;
			return std::string(prefix) + "-" + std::to_string(++serial_);
		};
		out.save = [this](const std::vector<const federation::LedgerTask*>& changed) { store_.save(changed); };
		out.forget = [this](const std::vector<std::string>& ids) { store_.forget(ids); };
		return out;
	}

	TempDir dir_;
	std::string site_;
	std::atomic<bool> linked_ = false;
	std::atomic<int> made_ = 0;
	int serial_ = 0;	//台帳の鍵の中でだけ増える
	std::mutex mutex_;	//下の 2 つ。台帳の鍵を持ったまま取ることがあるので、持ったまま台帳を呼ばない
	std::deque<federation::TaskAssignment> box_;
	std::string ack_;
	federation::TaskStore store_;

public:
	federation::TaskLedger ledger;
};

} // namespace concordia::ana::test
