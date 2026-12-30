// Domain: runtime-orchestration
#include "app/retention_runtime.hpp"

#include "retention/personal_data.hpp"
#include "retention/sweep.hpp"
#include "shared/iso_time.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <system_error>

namespace concordia::app {

RetentionRuntime::RetentionRuntime(RetentionRuntimeDeps deps) : db_(lapilli::sqlite::Database::open(deps.db_path, deps.db_options)) {
	retention::ensure_schema_meta(db_);
	retention::ensure_privacy_erasure_log_schema(db_);
	if (!deps.sweep) return;
	auto* db = &db_;
	auto* db_mutex = &mutex_;
	const auto policy = deps.policy;
	const auto log = deps.log;
	//掃除: 10 分ごとに判定し、夜間窓 (JST 01:00–02:59) でまだなら・24 時間を超えて止まっていたら走らせる (TS 版の sweeper の周期)
	const auto last_attempt = std::make_shared<std::optional<std::int64_t>>();
	sweep_ = std::make_unique<shared::Periodic>("retention sweep", std::chrono::minutes(10),
		[db, db_mutex, policy, last_attempt, log] {
			const std::lock_guard lock(*db_mutex);
			const auto now = shared::now_ms();
			const retention::RetentionScheduleInput input{now, retention::in_retention_night_window(now), retention::read_last_retention_success(*db), *last_attempt};
			if (!retention::should_run_retention_sweep(input)) return;
			*last_attempt = now;
			retention::run_retention_once(retention::RetentionRunDeps{db, policy, shared::now_ms, log, log});
		},
		log);
	//WAL の見張り: 5 分ごとに PASSIVE の checkpoint をし、読み手に阻まれた・大きすぎるを知らせる (TS 版 wal-guard)
	const auto wal_path = deps.db_path + "-wal";
	wal_guard_ = std::make_unique<shared::Periodic>("wal guard", std::chrono::minutes(5),
		[db, db_mutex, wal_path, log] {
			retention::WalCheckpointResult result;
			{
				const std::lock_guard lock(*db_mutex);
				result = retention::wal_checkpoint(*db, "PASSIVE");
			}
			std::error_code missing;
			const auto size = std::filesystem::file_size(wal_path, missing);
			if (missing && missing != std::errc::no_such_file_or_directory) throw std::runtime_error("wal size could not be read: " + missing.message());
			const auto bytes = missing ? std::int64_t{0} : static_cast<std::int64_t>(size);
			const auto health = retention::assess_wal_health(result, bytes);
			const auto fields = " busy=" + std::to_string(result.busy) + " log=" + std::to_string(result.log) + " checkpointed=" +
				std::to_string(result.checkpointed) + " wal_bytes=" + std::to_string(bytes) + " pending_frames=" + std::to_string(health.pending_frames);
			if (health.starved) log("WAL checkpoint starved: a long-lived read transaction is holding the snapshot" + fields);
			else if (health.oversized) log("WAL file exceeds journal_size_limit; checkpoint has not completed since it grew" + fields);
		},
		log);
	//空き領域の点検: 毎時見て JST 3 時台に 1 日 1 回。10% 以上なら保守窓での VACUUM を勧める (VACUUM はしない。TS 版 nightly-vacuum)
	const auto checked_day = std::make_shared<std::int64_t>(-1);
	vacuum_check_ = std::make_unique<shared::Periodic>("vacuum inspection", std::chrono::hours(1),
		[db, db_mutex, checked_day, log] {
			const auto jst = shared::now_ms() + 9LL * 3600 * 1000;
			const auto day = jst / 86400000;
			if ((jst % 86400000) / 3600000 != 3 || *checked_day == day) return;
			*checked_day = day;
			retention::FreePageStats stats;
			{
				const std::lock_guard lock(*db_mutex);
				stats = retention::read_free_page_stats(*db);
			}
			const auto fields = " freelist_pages=" + std::to_string(stats.freelist_pages) + " page_count=" + std::to_string(stats.page_count);
			if (retention::vacuum_recommended(stats)) {
				log("vacuum recommended: run VACUUM in a maintenance window via Excubitor peer operations (stop -> VACUUM -> start)" + fields);
			} else {
				log("nightly vacuum skipped" + fields);
			}
		},
		log);
	std::cerr << "concordia: retention sweep on (erasure log after " << policy.personal_metadata_days << " days), wal guard and vacuum inspection on\n";
}

void RetentionRuntime::start() {
	if (sweep_) sweep_->start();
	if (wal_guard_) wal_guard_->start();
	if (vacuum_check_) vacuum_check_->start();
}

void RetentionRuntime::stop() {
	if (vacuum_check_) vacuum_check_->stop();
	if (wal_guard_) wal_guard_->stop();
	if (sweep_) sweep_->stop();
}

} // namespace concordia::app
