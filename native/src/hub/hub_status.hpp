// Domain: service-hub
// hub-status v1 (spec/design/hub-status.md §2) の型と、その型の検査 (純関数)。
// 知らない項目は無視する (§6)。型に合わないものは検査の失敗として返し、Cc は unreachable と表示する。
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace concordia::hub {

inline constexpr std::string_view kHubStatusSchemaV1 = "ludiars.hub-status/v1";
inline constexpr std::size_t kMaxBodyBytes = 64 * 1024;
inline constexpr std::size_t kMaxSummaryChars = 200;
inline constexpr std::size_t kMaxMetrics = 20;
inline constexpr std::size_t kMaxAttention = 50;

enum class ServiceState { ok, degraded, blocked, unknown };
enum class AttentionKind { human_judgment, human_action, failure };

const char* state_name(ServiceState state) noexcept;
const char* attention_kind_name(AttentionKind kind) noexcept;

struct ServiceInfo {
	std::string code;
	std::string name;
	std::optional<std::string> version;
	std::optional<std::string> revision;
};

struct Metric {
	std::string key;
	std::string label;
	//null は「数えられない」
	std::optional<std::int64_t> value;
	std::optional<std::string> unit;
};

struct Attention {
	std::string id;
	AttentionKind kind = AttentionKind::failure;
	std::string title;
	std::int64_t since_ms = 0;
	std::string since;
	std::optional<std::string> link;
	//個人に紐付く要件だけ、持ち主の Cernere の利用者 ID
	std::optional<std::string> owner;
};

struct HubStatus {
	ServiceInfo service;
	std::int64_t observed_at_ms = 0;
	std::string observed_at;
	ServiceState state = ServiceState::unknown;
	std::string summary;
	std::vector<Metric> metrics;
	std::vector<Attention> attention;
	std::optional<std::string> ui_link;
};

struct ValidationError {
	//どの項目が合わないか ("metrics[2].key" など)。値そのものは入れない
	std::string path;
	std::string reason;
};

using ValidationResult = std::variant<HubStatus, ValidationError>;

//JSON の値を型に照らす
ValidationResult validate_hub_status(const lapilli::Json& value);

//応答の本体 (文字列) を大きさ・JSON・型の順に照らす
ValidationResult parse_hub_status(std::string_view body);

//UTF-8 の文字数 (コードポイント数)。壊れた UTF-8 は nullopt
std::optional<std::size_t> utf8_length(std::string_view text);

//metric の key: 小文字の `<対象>.<状態>` (a-z0-9_ を . でつなぐ 2 段以上)
bool is_metric_key(std::string_view key);

//http / https の絶対 URL か
bool is_http_url(std::string_view text);

} // namespace concordia::hub
