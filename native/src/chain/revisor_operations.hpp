// Domain: service-chain
// Revisor の仕事の口 (pr/revisor_work.hpp) の実装。マージ・提出・審査のやり直しを、Revisor のチェーンとして頼む。
//   - 仕事ごとに糸を 1 本使って終わりまで追う。呼んだ人が待つのは決めた時間まで
//   - 頼んだ物は控え (operation_ledger) に書く。再起動の後は resume が続きを受け取る。同じ番号なので、二度は動かない
#pragma once
#include "chain/follower.hpp"
#include "chain/operation_ledger.hpp"
#include "chain/revisor_contract.hpp"
#include "pr/revisor_work.hpp"

#include <celeritas/node.hpp>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace concordia::chain {

struct RevisorOperationsOptions {
	FollowTiming timing;
	std::int64_t accept_ms = 30000;	//頼んでから、受け付けられるまでの期限
	std::int64_t merge_wait_ms = 20000;	//マージを頼んだ人を待たせる長さ
	std::int64_t submit_wait_ms = 60000;	//提出の番号が決まるまで待つ長さ
	std::size_t max_followed = 64;	//同時に追う仕事
};

//Thread-safety: thread-safe。再入: settled は仕事の糸から、錠の外で呼ぶ。そこから merge・submit・review は呼んでよいが、stop は呼ばない
class RevisorOperations final : public pr::RevisorWork {
public:
	struct Deps {
		celeritas::Peer peer;
		std::function<std::string()> service_auth{};
		std::function<void()> auth_refused{};
		OperationLedger* ledger = nullptr;
		std::function<std::int64_t()> now_ms{};
		std::function<std::string()> new_id{};
		pr::RevisorSettledHandler settled{};
		std::function<void(const std::string&)> log{};
	};
	RevisorOperations(RevisorOperationsOptions options, Deps deps);
	~RevisorOperations() override;
	RevisorOperations(const RevisorOperations&) = delete;
	RevisorOperations& operator=(const RevisorOperations&) = delete;

	void merge(const std::string& id, const std::string& head_sha) override;
	pr::LocalPrSummary submit(const pr::SubmitLocalPrInput& input) override;
	void review(const std::string& id, const std::optional<std::string>& session_id) override;

	//前の回が残した仕事を追い始める。起動の時に一度だけ呼ぶ
	void resume();
	//待っている人を起こし、糸を止める。続きは次の起動で行う。重ねて呼んでよい
	void stop();

private:
	struct Task;
	struct Ending;

	std::shared_ptr<Task> begin(const char* kind, const RevisorOperation& operation, const std::string& local_pr_id, const std::string& repository,
		lapilli::Json params);
	void launch(const std::shared_ptr<Task>& task, OperationLedger::Operation operation, const RevisorOperation& spec, bool fresh);
	void pursue(const std::shared_ptr<Task>& task, const OperationLedger::Operation& operation, const RevisorOperation& spec, bool fresh);
	void settle(const std::shared_ptr<Task>& task, const Ending& ending);
	void reap();
	void log(const std::string& message) const;

	const RevisorOperationsOptions options_;
	const Deps deps_;
	StopSwitch stop_;
	std::mutex mutex_;
	bool stopping_ = false;
	std::uint64_t next_ = 1;
	std::map<std::uint64_t, std::jthread> threads_;
	std::vector<std::uint64_t> finished_;	//終わった糸。次の launch で片付ける
	std::map<std::string, std::weak_ptr<Task>> merges_;	//PR → 進んでいるマージ
};

} // namespace concordia::chain
