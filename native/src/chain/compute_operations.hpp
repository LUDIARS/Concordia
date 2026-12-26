// Domain: service-chain
// 計算の仕事の口 (excubitor/compute.hpp) の実装。AWS、Colab、Revisor のビルドを、Excubitor のチェーンとして頼む。
//   - 頼んだ仕事ごとに糸を 1 本使って終わりまで追う。頼んだ人が待つのは、受け付けられるまで
//   - 頼んだ物は控え (operation_ledger) に書く。再起動の後は resume が続きを受け取る
//   - Excubitor が再起動すると、仕事は続くがチェーンは切れる。そのときは、同じ仕事の番号のまま新しいチェーンで聞き直す。二度は動かない
#pragma once
#include "chain/compute_contract.hpp"
#include "chain/follower.hpp"
#include "chain/operation_ledger.hpp"
#include "chain/work_threads.hpp"
#include "excubitor/compute.hpp"

#include <celeritas/node.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::chain {

struct ComputeOperationsOptions {
	FollowTiming timing;
	std::int64_t accept_ms = 30000;	//頼んでから、受け付けられるまでの期限
	std::int64_t submit_wait_ms = 60000;	//頼んだ人を待たせる長さの上限
	std::int64_t again_ms = 5000;	//聞き直すまでの間
	int again_limit = 20;	//一つの仕事で聞き直す回数
	std::chrono::milliseconds read_wait{10000};	//一度だけ答える操作を待つ長さ
	std::chrono::milliseconds file_wait{30000};
	std::size_t max_followed = 64;	//同時に追う仕事
};

//Thread-safety: thread-safe。再入: settled は仕事の糸から、錠の外で呼ぶ。そこから頼んでも読んでもよいが、stop は呼ばない。
//  頼んだ人が submit_… から戻る前に、settled を呼ぶこともある
class ComputeOperations final : public excubitor::ComputeWork {
public:
	struct Deps {
		celeritas::Peer peer;
		std::function<std::string()> service_auth{};
		std::function<void()> auth_refused{};
		std::function<celeritas::Answer(std::uint16_t operation, const lapilli::Json& params, std::chrono::milliseconds wait)> single{};
		OperationLedger* ledger = nullptr;
		std::function<std::int64_t()> now_ms{};
		std::function<std::string()> new_id{};
		excubitor::ComputeSettledHandler settled{};
		std::function<void(const std::string&)> log{};
	};
	ComputeOperations(ComputeOperationsOptions options, Deps deps);
	~ComputeOperations() override;
	ComputeOperations(const ComputeOperations&) = delete;
	ComputeOperations& operator=(const ComputeOperations&) = delete;

	lapilli::Json submit_aws(const lapilli::Json& job) override;
	lapilli::Json submit_colab(const std::string& site, const lapilli::Json& job) override;
	void dispatch_build(const std::string& request_id) override;
	lapilli::Json aws_targets() override;
	lapilli::Json aws_job(const std::string& operation_id) override;
	lapilli::Json aws_job_of(const std::string& job_id) override;
	lapilli::Json aws_cancel(const std::string& operation_id) override;
	lapilli::Json colab_job(const std::string& site, const std::string& id) override;
	lapilli::Json colab_cancel(const std::string& site, const std::string& id) override;
	lapilli::Json colab_files(const std::string& site, const std::string& id) override;
	excubitor::ComputeFile colab_file(const std::string& site, const std::string& id, const std::string& name) override;

	//前の回が残した仕事を追い始める。起動の時に一度だけ呼ぶ
	void resume();
	//待っている人を起こし、糸を止める。続きは次の起動で行う。重ねて呼んでよい
	void stop();

private:
	struct Task;
	struct Heard;

	lapilli::Json submit(const ComputeRun& kind, const std::string& site, const std::string& key, lapilli::Json params);
	OperationLedger::Operation order(const ComputeOperation& operation, const std::string& run, const std::string& call, const char* step, lapilli::Json params) const;
	OperationLedger::Operation next_order(const Task& task, const char* step, lapilli::Json params);
	void launch(const std::shared_ptr<Task>& task, OperationLedger::Operation operation, bool fresh);
	void pursue(const std::shared_ptr<Task>& task, OperationLedger::Operation operation, bool fresh);
	bool hear(const std::shared_ptr<Task>& task, const OperationLedger::Operation& operation, const portus::ChainCall& call);
	static Heard read_end(const Task& task, const Followed& followed, bool before, bool here, bool fresh);
	Followed ask_chain(const OperationLedger::Operation& operation, bool fresh, const ComputeOperation& spec, const FollowTiming& timing,
		const std::function<void(const portus::ChainCall&)>& advanced);
	void settle(const std::shared_ptr<Task>& task, excubitor::ComputeSettled settled, bool retryable);
	//呼んだ糸で終わりまで待つ短いチェーン。控えない
	lapilli::Json ask_site(const ComputeOperation& operation, lapilli::Json params, bool changes);
	lapilli::Json ask_once(std::uint16_t operation, const lapilli::Json& params, std::chrono::milliseconds wait, bool changes) const;
	void log(const std::string& message) const;

	const ComputeOperationsOptions options_;
	const Deps deps_;
	StopSwitch stop_;
	std::mutex mutex_;	//tasks_ の錠
	std::map<std::string, std::weak_ptr<Task>> tasks_;	//種類と番号 → 進んでいる仕事
	WorkThreads threads_;	//ほかの部分を使うので、先に終わらせる
};

} // namespace concordia::chain
