// Domain: data-retention
// 保存期間の方針と掃除の判定 (P7k)。説明は policy.hpp。
#include "retention/policy.hpp"

#include <array>
#include <utility>

namespace concordia::retention {

namespace {

constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kJstOffsetMs = 9LL * 60 * 60 * 1000;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string trimmed(std::string_view text) {
	std::size_t begin = 0;
	std::size_t end = text.size();
	while (begin < end && is_space(text[begin])) ++begin;
	while (end > begin && is_space(text[end - 1])) --end;
	return std::string(text.substr(begin, end - begin));
}

//TS 版の Number(raw) (10 進の数字だけ)。大きすぎる値は誤り
std::optional<std::int64_t> digits_value(const std::string& raw) {
	if (raw.empty()) return std::nullopt;
	std::int64_t value = 0;
	for (const char c : raw) {
		if (c < '0' || c > '9') return std::nullopt;
		if (value > (INT64_MAX - (c - '0')) / 10) return std::nullopt;
		value = value * 10 + (c - '0');
	}
	return value;
}

} // namespace

RetentionPolicy resolve_retention_policy(const EnvReader& env) {
	RetentionPolicy policy;
	const std::array<std::pair<const char*, std::int64_t*>, 8> fields = {{
		{"CONCORDIA_LOG_ARCHIVE_RETENTION_DAYS", &policy.log_archive_days},
		{"CONCORDIA_CHANNEL_ARCHIVE_RETENTION_DAYS", &policy.channel_archive_days},
		{"CONCORDIA_HUMAN_MESSAGE_BODY_RETENTION_DAYS", &policy.human_message_body_days},
		{"CONCORDIA_DELIVERED_INPUT_BODY_RETENTION_DAYS", &policy.delivered_input_body_days},
		{"CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS", &policy.personal_metadata_days},
		{"CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS", &policy.one_shot_prompt_days},
		{"CONCORDIA_ONE_SHOT_AUDIT_RETENTION_DAYS", &policy.one_shot_audit_days},
		{"CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS", &policy.policy_violation_block_days},
	}};
	for (const auto& [name, target] : fields) {
		const auto value = env ? env(name) : std::nullopt;
		if (!value) continue;
		const auto raw = trimmed(*value);
		if (raw.empty()) continue;
		const auto days = digits_value(raw);
		if (!days || *days <= 0) throw RetentionPolicyError(std::string(name) + " must be a positive integer (days): " + raw);
		*target = *days;
	}
	if (policy.one_shot_audit_days < policy.one_shot_prompt_days) {
		throw RetentionPolicyError("CONCORDIA_ONE_SHOT_AUDIT_RETENTION_DAYS (" + std::to_string(policy.one_shot_audit_days) +
			") must not be shorter than CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS (" + std::to_string(policy.one_shot_prompt_days) + ")");
	}
	if (policy.personal_metadata_days < policy.human_message_body_days) {
		throw RetentionPolicyError("CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS (" + std::to_string(policy.personal_metadata_days) +
			") must not be shorter than CONCORDIA_HUMAN_MESSAGE_BODY_RETENTION_DAYS (" + std::to_string(policy.human_message_body_days) + ")");
	}
	return policy;
}

std::int64_t retention_cutoff_ms(std::int64_t now_ms, std::int64_t days) { return now_ms - days * kDayMs; }

bool should_run_retention_sweep(const RetentionScheduleInput& input) {
	if (input.last_attempt_ms && input.now_ms - *input.last_attempt_ms < kRetentionRetryAfterMs &&
		(!input.last_success_ms || *input.last_attempt_ms > *input.last_success_ms)) {
		return false;
	}
	if (!input.last_success_ms) return true;
	const auto since_success = input.now_ms - *input.last_success_ms;
	if (input.in_night_window) return since_success >= kRetentionWindowMs;
	return since_success > kRetentionCatchUpAfterMs;
}

bool in_retention_night_window(std::int64_t now_ms) {
	const auto of_day = ((now_ms + kJstOffsetMs) % kDayMs + kDayMs) % kDayMs;
	return of_day >= 60LL * 60 * 1000 && of_day < 3LL * 60 * 60 * 1000;
}

} // namespace concordia::retention
