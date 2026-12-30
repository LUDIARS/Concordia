// Domain: data-retention
// 保存期間の方針と、掃除を走らせるかの判定 (計画の決定 47、P7k)。TS 版 src/retention/policy.ts と sweep-schedule.ts の写し (純関数)。
// env の名前・既定・検査の文言は TS 版と同じ (8 つとも読む。C++ 版が手順を持たない期間も、値の誤りは TS 版と同じく起動を止める)。
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::retention {

struct RetentionPolicy {
	std::int64_t log_archive_days = 30;
	std::int64_t channel_archive_days = 30;
	std::int64_t human_message_body_days = 30;
	std::int64_t delivered_input_body_days = 3;
	std::int64_t personal_metadata_days = 180;
	std::int64_t one_shot_prompt_days = 30;
	std::int64_t one_shot_audit_days = 180;
	std::int64_t policy_violation_block_days = 365;
};

class RetentionPolicyError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

using EnvReader = std::function<std::optional<std::string>(std::string_view name)>;
//未設定・空は既定。正の整数 (10 進の数字だけ) でなければ投げる。監査の期間が本文の期間より短くても投げる (TS 版と同じ)
RetentionPolicy resolve_retention_policy(const EnvReader& env);

//now_ms から days 日前 (この時刻より古いものが期限切れ)
std::int64_t retention_cutoff_ms(std::int64_t now_ms, std::int64_t days);

inline constexpr std::int64_t kRetentionWindowMs = 3LL * 60 * 60 * 1000;
inline constexpr std::int64_t kRetentionCatchUpAfterMs = 24LL * 60 * 60 * 1000;
inline constexpr std::int64_t kRetentionRetryAfterMs = 60LL * 60 * 1000;

struct RetentionScheduleInput {
	std::int64_t now_ms = 0;
	bool in_night_window = false;
	std::optional<std::int64_t> last_success_ms;
	std::optional<std::int64_t> last_attempt_ms;
};
bool should_run_retention_sweep(const RetentionScheduleInput& input);

//JST 01:00–02:59 (TS 版の掃除の夜間窓)
bool in_retention_night_window(std::int64_t now_ms);

} // namespace concordia::retention
