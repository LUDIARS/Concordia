// Domain: management
// 自走ループの遮断器 (TS 版 src/management/circuit-breaker-{repo,service}.ts。計画の決定 63、P9)。
// 依頼の払い出しと、外のループの開始・結果を同じ表で数え、上限に当たれば OPEN にして新しい開始を止める。
// OPEN は人が解くか cooldown_ms が過ぎるまで続く (起動し直しても解けない)。
// C++ 版の Cc は LLM を起こさないので、費用の上限 (daily_cost_limit) では遮断しない。
// Thread-safety: 関数だけ。呼ぶ側の Tx (書き込みのトランザクション) の中で使う
#pragma once
#include "management/domain.hpp"
#include "org/store.hpp"

#include <functional>
#include <optional>
#include <string>

namespace concordia::management::breaker {

void ensure_schema(lapilli::sqlite::Database& db);

//{status, config, consecutive_failures, opened_at, reason, target}。過ぎた cooldown はここで解く
Json snapshot(org::Tx& tx, std::int64_t now);
Json trip(org::Tx& tx, const Json& target, std::int64_t now);	//人の遮断 (target は null でもよい)
Json reset(org::Tx& tx, std::int64_t now);
Json configure(org::Tx& tx, const Json& patch, std::int64_t now);

//外のループの開始の確認と結果。{breaker} か {error: run_id_conflict | run_already_finished | run_not_found}
Json check(org::Tx& tx, const std::string& run_id, const Json& target, std::int64_t now);
Json report(org::Tx& tx, const std::string& run_id, const std::string& result, const std::optional<std::string>& session_id, std::int64_t now);

//依頼の払い出し。OPEN なら claim を呼ばず false。claim が true なら開始を数える
bool admit_managed(org::Tx& tx, const Json& target, std::int64_t now, const std::function<bool()>& claim);
void record_result(org::Tx& tx, bool success, const Json& target, std::int64_t now, const std::optional<std::string>& run_id = std::nullopt);

struct Alert {
	std::int64_t id = 0;
	std::string text;
};
std::optional<Alert> next_alert(org::Tx& tx);
void mark_alert_delivered(org::Tx& tx, std::int64_t id, std::int64_t now);

} // namespace concordia::management::breaker
