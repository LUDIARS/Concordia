// 外部エージェント宛て指令の業務判断 (spec/feature/agent-instructions-bridge.md)。I/O を持たない純関数だけを置く。
// TS 版 src/agent-instructions/instruction-policy.ts の写し。状態の所有者は agent_instructions テーブル (Cc)。
// ローカル起動の Cc (Muse の VM 内) では、Muse 側 hook が pending 行を検知してセッションを起こす受け手になる。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <lapilli/json.hpp>

namespace concordia::agent_instructions {

//宛先・出し手エージェントの許可リスト (TS 版 INSTRUCTION_AGENTS)。増やすときは指示書の改訂として扱う
bool is_instruction_agent(std::string_view value);
//指令 type の許可リスト (指示書 §3.3 + card_triage)
bool is_instruction_type(std::string_view value);
bool is_instruction_status(std::string_view value);

inline constexpr std::size_t kTitleMaxChars = 200;
inline constexpr std::size_t kBodyMaxChars = 4000;
inline constexpr std::size_t kParamsMaxBytes = 8000;
inline constexpr std::size_t kRequestSummaryMaxChars = 400;
inline constexpr std::size_t kStoredSummaryMaxChars = 2000;
inline constexpr std::size_t kDetailMaxBytes = 16000;
inline constexpr std::int64_t kPollDefaultLimit = 10;
inline constexpr std::int64_t kPollMinLimit = 1;
inline constexpr std::int64_t kPollMaxLimit = 20;
//acked のまま result が来ないとき、pending に戻すまでの時間 (指示書 §3.4)
inline constexpr std::int64_t kAckRedeliveryMs = 30LL * 60 * 1000;

//秒精度の ISO 8601 UTC (`2026-11-21T00:00:00Z`)。epoch ミリ秒から
std::string iso_seconds(std::int64_t epoch_ms);
//`inst:<agent>:<YYYYMMDDTHHMMSSZ>:<6 桁 hex>`。suffix は呼び出し側が乱数で作る
std::string new_instruction_id(std::string_view agent, std::int64_t epoch_ms, std::string_view suffix_hex);
//上の形かどうか (TS 版 INSTRUCTION_ID_PATTERN)
bool is_instruction_id(std::string_view id);

//重複判定キー dedupe_key を確定する。params に空でない文字列で入っていればそのまま使い、無ければ
//issue() の値 (dk_<32 桁 hex>) を入れる。確定した params とキーを返す
struct ParamsWithDedupeKey {
	lapilli::Json params;
	std::string dedupe_key;
};
ParamsWithDedupeKey with_dedupe_key(lapilli::Json params, const std::string& issued_key);

//キー順に依存しない JSON。同一結果の再送判定に使う (TS 版 canonicalJson)
std::string canonical_json(const lapilli::Json& value);
//保存する要約。2000 文字で切り詰める (コードポイント単位)
std::string stored_summary(std::string_view summary);

enum class AckDecision { accept, duplicate, conflict };
//ack の判定。status は保存値 (pending / acked / done / failed)
AckDecision decide_ack(std::string_view status);

enum class ResultDecision { accept, duplicate, conflict };
//result の判定。終端は同一結果 (status・保存済み要約・canonical な detail) だけを重複として受け、違えば衝突。
//detail は canonical_json 済み文字列、省略時は nullopt
ResultDecision decide_result(std::string_view current_status, const std::optional<std::string>& current_summary,
	const std::optional<std::string>& current_detail, std::string_view incoming_status, const std::string& incoming_summary,
	const std::optional<std::string>& incoming_detail);

//acked のまま再配信に戻す境界時刻 (これより前に acked されたもの、ISO 秒)
std::string redelivery_cutoff(std::int64_t now_ms);

} // namespace concordia::agent_instructions
