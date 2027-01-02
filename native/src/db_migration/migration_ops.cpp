// Domain: persistence
// @spec db-copy / C-11 二重書き・毎晩の比較・読み替え・戻し
#include "db_migration/migration_ops.hpp"

#include <cstdio>

namespace concordia::db_migration {

namespace {
Decision deny(Phase phase, std::string reason) { return {.allowed = false, .next = phase, .reason = std::move(reason)}; }
Decision allow(Phase next) { return {.allowed = true, .next = next, .reason = "ok"}; }
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kJstOffsetMs = 9LL * 60 * 60 * 1000;
} // namespace

std::string_view phase_name(Phase phase) {
	switch (phase) {
	case Phase::idle: return "idle";
	case Phase::dual_write: return "dual_write";
	case Phase::verifying: return "verifying";
	case Phase::read_switched: return "read_switched";
	case Phase::rolling_back: return "rolling_back";
	}
	return "unknown";
}

Decision decide(Phase phase, Event event, const Facts& facts) {
	//戻しは、進んでいる段階ならいつでも始められる。ただし書く手 (reverse) の前提として停止宣言が要る。
	if (event == Event::start_rollback) {
		if (phase == Phase::idle || phase == Phase::rolling_back) return deny(phase, "nothing_to_roll_back");
		if (!facts.service_stopped) return deny(phase, "service_not_stopped");
		return allow(Phase::rolling_back);
	}
	switch (phase) {
	case Phase::idle:
		if (event != Event::start_dual_write) return deny(phase, "dual_write_not_started");
		if (!facts.target_configured) return deny(phase, "target_not_configured");
		return allow(Phase::dual_write);
	case Phase::dual_write:
		if (event == Event::begin_verifying) return allow(Phase::verifying);
		if (event == Event::nightly_verify_passed || event == Event::nightly_verify_failed) return allow(Phase::verifying);
		return deny(phase, "not_verifying_yet");
	case Phase::verifying:
		if (event == Event::nightly_verify_passed || event == Event::nightly_verify_failed) return allow(phase);
		if (event == Event::switch_reads) {
			if (facts.consecutive_verify_passes < kVerifyPassesToSwitch) return deny(phase, "verify_passes_insufficient");
			return allow(Phase::read_switched);
		}
		return deny(phase, "already_verifying");
	case Phase::read_switched:
		//読み替え後の比較失敗は、自動では戻さない (戻しは人の判断)。記録だけ進める。
		if (event == Event::nightly_verify_passed || event == Event::nightly_verify_failed) return allow(phase);
		return deny(phase, "already_read_switched");
	case Phase::rolling_back:
		if (event == Event::rollback_verified) return allow(Phase::idle);
		if (event == Event::rollback_failed) return deny(phase, "rollback_failed_needs_operator");
		return deny(phase, "rollback_in_progress");
	}
	return deny(phase, "unknown");
}

std::int64_t next_nightly_ms(std::int64_t now_ms, NightlySchedule schedule) {
	const std::int64_t at_ms = (static_cast<std::int64_t>(schedule.hour_jst) * 60 + schedule.minute_jst) * 60 * 1000;
	//JST のその日の予定時刻 (epoch ms)。JST は UTC+9 固定 (夏時間なし)。
	const std::int64_t jst_day_start = ((now_ms + kJstOffsetMs) / kDayMs) * kDayMs - kJstOffsetMs;
	std::int64_t candidate = jst_day_start + at_ms;
	if (candidate <= now_ms) candidate += kDayMs;
	return candidate;
}

bool nightly_due(std::int64_t now_ms, std::optional<std::int64_t> last_run_ms, NightlySchedule schedule) {
	//直近の予定時刻 = 次回の 1 日前。それ以降に走っていれば、今は走らせない。
	const std::int64_t latest_scheduled = next_nightly_ms(now_ms, schedule) - kDayMs;
	if (latest_scheduled > now_ms) return false;
	return !last_run_ms || *last_run_ms < latest_scheduled;
}

std::string nightly_key(std::int64_t scheduled_ms) {
	//JST 日付 (YYYY-MM-DD)。civil-from-days (Howard Hinnant の算法)。
	const std::int64_t days = (scheduled_ms + kJstOffsetMs) / kDayMs;
	std::int64_t z = days + 719468;
	const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	const unsigned doe = static_cast<unsigned>(z - era * 146097);
	const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
	const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const unsigned mp = (5 * doy + 2) / 153;
	const unsigned d = doy - (153 * mp + 2) / 5 + 1;
	const unsigned m = mp < 10 ? mp + 3 : mp - 9;
	const std::int64_t year = y + (m <= 2 ? 1 : 0);
	char buffer[32];
	std::snprintf(buffer, sizeof(buffer), "%04lld-%02u-%02u", static_cast<long long>(year), m, d);
	return buffer;
}

namespace {
Step step(std::string name, std::vector<std::string> argv, bool writes, bool stopped) {
	return {.name = std::move(name), .argv = std::move(argv), .writes = writes, .requires_service_stopped = stopped};
}
} // namespace

std::vector<Step> nightly_verify_plan(const PlanConfig& config) {
	std::vector<Step> out;
	for (const auto& store : config.stores) {
		out.push_back(step("verify", {"verify", "--store", store.store, "--db", store.db_path, "--target-database", config.database, "--json"}, false, false));
	}
	return out;
}

std::vector<Step> plan_for(Phase phase, const PlanConfig& config, bool service_stopped) {
	std::vector<Step> out;
	for (const auto& store : config.stores) {
		switch (phase) {
		case Phase::idle:
			break;
		case Phase::dual_write:
			//初回の写し: scan → copy (試し実行) → 本番 copy → verify。停止宣言が無ければ試し実行まで。
			out.push_back(step("scan", {"scan", "--store", store.store, "--db", store.db_path, "--json"}, false, false));
			out.push_back(step("copy_dry_run", {"copy", "--store", store.store, "--db", store.db_path, "--target-database", config.database, "--dry-run", "--json"}, false, false));
			if (service_stopped) {
				out.push_back(step("copy", {"copy", "--store", store.store, "--db", store.db_path, "--target-database", config.database, "--service-stopped", "--json"}, true, true));
				out.push_back(step("verify", {"verify", "--store", store.store, "--db", store.db_path, "--target-database", config.database, "--json"}, false, false));
			}
			break;
		case Phase::verifying:
		case Phase::read_switched:
			out.push_back(step("verify", {"verify", "--store", store.store, "--db", store.db_path, "--target-database", config.database, "--json"}, false, false));
			break;
		case Phase::rolling_back:
			//戻し: reverse (試し実行) → 本番 reverse。置き換え自体は人が行う (道具は既存ファイルを上書きしない)。
			out.push_back(step("reverse_dry_run", {"reverse", "--store", store.store, "--out", store.db_path, "--source-database", config.database, "--dry-run", "--json"}, false, false));
			if (service_stopped) {
				out.push_back(step("reverse", {"reverse", "--store", store.store, "--out", store.db_path, "--source-database", config.database, "--service-stopped", "--json"}, true, true));
			}
			break;
		}
	}
	return out;
}

} // namespace concordia::db_migration
