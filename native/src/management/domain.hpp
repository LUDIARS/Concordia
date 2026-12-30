// Domain: management
// CDGD のマネジメント (dots サイドカー) の入力の規則と状態の移り方 (TS 版 src/management/domain.ts。計画の決定 63、P9)。
// 任務・依頼・変更は TS 版の応答と同じ形の JSON で持つ。入出力の無い関数だけ。
// Thread-safety: 関数だけ
#pragma once
#include "management/event_log.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::management {

using lapilli::json::Json;

//口がそのまま status にする断り
class ManagementError : public std::runtime_error {
public:
	ManagementError(std::string error_code, const std::string& message, int http_status) : std::runtime_error(message), code(std::move(error_code)), status(http_status) {}
	std::string code;
	int status;
};

inline constexpr std::size_t kTextLimit = 4000;
inline constexpr std::int64_t kMaxSafeInteger = 9007199254740991;
//払い出しの前後で、同じ対象の新しい依頼を合流させる状態
inline const std::vector<std::string> kOpenStates = {"waiting_human", "queued", "launching", "launch_unknown", "dispatched"};
//同時の依頼の数に数える状態
inline const std::vector<std::string> kActiveStates = {"queued", "launching", "launch_unknown", "dispatched"};

//本文の欄を読む。合わなければ EventInputError (TS 版 ManagementInputError)。無い欄は null と同じ
std::string text_field(const Json& body, const char* field, std::size_t limit = kTextLimit);
std::optional<std::string> optional_text(const Json& body, const char* field, std::size_t limit = kTextLimit);
std::string key_field(const Json& body, const char* field);
std::optional<std::string> optional_key(const Json& body, const char* field);
std::string kind_field(const Json& body, const char* field);
std::string project_field(const Json& body, const char* field);
std::string source_field(const Json& body, const char* field);
std::string choice_field(const Json& body, const char* field, const std::vector<std::string>& choices);	//origin・verdict
std::vector<std::int64_t> seqs_field(const Json& body, const char* field);	//小さい順、重なりなし
std::vector<std::string> kind_list(const Json& body, const char* field);
std::vector<std::string> project_list(const Json& body, const char* field);
std::vector<std::string> string_list(const Json& body, const char* field, std::size_t max);
std::int64_t int_field(const Json& body, const char* field, std::int64_t fallback, std::int64_t min, std::int64_t max);
bool flag_field(const Json& body, const char* field);
//JS の整数 (5.0 も整数)。違えば nullopt
std::optional<std::int64_t> as_integer(const Json& value);

bool contains(const Json& list, const std::string& value);

//受付の判断。冪等の照合は呼ぶ側で先に行う
struct Intake {
	const Json& mission;
	std::string kind;
	std::string project_code;
	const std::vector<Json>& evidence;	//任務から見えた変更
	std::size_t evidence_count = 0;	//名指しされた数
	bool same_target_open = false;
	std::int64_t active_count = 0;
	std::int64_t today_count = 0;
};
//通れば attached・queued・waiting_human。断るなら ManagementError
std::string decide_intake(const Intake& input);

bool is_human_action(std::string_view action);
//人の操作の移り方。許さない組み合わせは nullopt
std::optional<std::string> human_transition(const std::string& state, const std::string& action, bool requires_effect_check);
std::vector<std::string> available_human_actions(const std::string& state, bool requires_effect_check);
//新しいカードを出す状態。ほかはカードがあるときだけ書き換える
bool needs_human_attention(const std::string& state, bool requires_effect_check, bool autonomous);
//dots が評価してよい依頼か
bool is_autonomous_target(const Json& mission, const Json& request);
bool can_record_outcome(const std::string& state);
std::int64_t start_of_jst_day(std::int64_t now);

//トークンの控えを外へ出さない
Json public_mission(Json mission);

//自走ループの遮断
struct BreakerSignals {
	std::int64_t failures = 0;
	struct Start {
		std::int64_t target_attempts = 0;
		std::int64_t active = 0;
		std::int64_t total_attempts = 0;
	};
	std::optional<Start> start;
};
//config は {consecutive_failures, target_oscillation, concurrency_limit, trigger_rate_limit, cooldown_ms}
std::optional<std::string> breaker_reason(const Json& config, const BreakerSignals& signals);
//target は {project_code, target_key, session_id} か null
std::string breaker_alert(const std::string& reason, const Json& target);

} // namespace concordia::management
