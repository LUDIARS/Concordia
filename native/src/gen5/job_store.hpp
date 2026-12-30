// Domain: gen5-flow
// 送り手の永続ジョブの表 gen5_jobs (TS 版 migration 185 / 186 の後の形、adapters/job-store.ts の写し)。
// 表が無ければ同じ形で作る。あれば要る列と kind の implement を確かめる (足りなければ投げる。TS 版の移行を先に当てる)。
#pragma once
#include "gen5/driver_ports.hpp"

#include <lapilli/sqlite.hpp>

#include <mutex>
#include <stdexcept>

namespace concordia::gen5 {

class JobStoreSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class SqliteJobStore final : public JobStore {
public:
	explicit SqliteJobStore(lapilli::sqlite::Database db);

	bool enqueue(const NewJob& job, std::int64_t now) override;
	std::vector<Job> due(const std::vector<JobKind>& kinds, std::int64_t now, int limit) override;
	bool claim(const std::string& key, std::int64_t now) override;
	void finish(const std::string& key, JobState state, std::int64_t now, const PayloadPatch& payload,
		const std::optional<std::string>& last_error) override;
	void retry(const std::string& key, std::int64_t next_attempt_at, std::int64_t now, int attempts,
		const PayloadPatch& payload, const std::optional<std::string>& last_error) override;
	int recover_running(std::int64_t now) override;
	std::optional<Job> find(const std::string& key);

private:
	std::optional<Job> find_locked(const std::string& key);
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::gen5
