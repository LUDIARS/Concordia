// Domain: federation
// 連合のタスク台帳の行を置く表 (federation_tasks)。C++ 版だけの物で、TS 版は台帳をメモリに持つ。
// 渡す前と、結果を受け取ったと答える前に書くので、管制が止まっても、仕事は消えず、二度は渡らない (task_ledger.hpp)。
// 依頼文は、もう配らない行からは消す。行は、終わってから kTaskRetentionMs で台帳が消す。
#pragma once
#include "federation/task_ledger.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace concordia::federation {

//Thread-safety: thread-safe
class TaskStore {
public:
	//表が無ければ作る
	explicit TaskStore(lapilli::sqlite::Database db);

	//全部の行 (登録順)。読めない行は飛ばして log に ID を出し、表には残す (直せば、次の起動で戻る)
	std::vector<LedgerTask> load(const std::function<void(const std::string&)>& log);
	void save(const std::vector<const LedgerTask*>& tasks);
	void forget(const std::vector<std::string>& task_ids);

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::federation
