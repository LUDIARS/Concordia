// GLab-UnityHub の契約 v1 の形 (TS 版 src/glab-unity-hub/domain/{protocol,methods}.ts、計画の決定 67)。
// フレーム・メソッド名・誤りの語彙・閉じる番号は Unity 側と共有しているので変えない。
// Thread-safety: 純関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::unity_hub {

using lapilli::json::Json;

enum class ErrorCode { unauthorized, forbidden, not_found, invalid_request, rate_limited, upstream_unavailable, internal };
std::string_view name_of(ErrorCode code);
int http_status_of(ErrorCode code);

inline constexpr int kCloseUnauthorized = 4401;	//失効・期限切れ・未知のトークン
inline constexpr int kCloseForbidden = 4403;	//GLab から抜けた人・許可国の外
inline constexpr int kCloseTooMany = 1008;
inline constexpr int kCloseGoingAway = 1001;
inline constexpr int kCloseTryAgainLater = 1013;
inline constexpr std::size_t kMaxFrameBytes = 64 * 1024;

//相手に見せてよい失敗。ほかの例外は internal にして文言を出さない
class HubError : public std::runtime_error {
public:
	HubError(ErrorCode code, const std::string& message) : std::runtime_error(message), code(code) {}
	ErrorCode code;
};
//今投げられている例外を契約の誤りに直す (catch の中で呼ぶ)
HubError current_error();

struct Frame {
	enum class Kind { request, auth, invalid };
	Kind kind = Kind::invalid;
	std::optional<std::string> id;	//request では必ずある
	std::string type;
	Json payload = Json::object();
	std::string token;	//auth のとき
	std::string problem;	//invalid のとき
};
Frame parse_frame(std::string_view text);
std::string result_frame(const std::string& id, const Json& payload);
std::string error_frame(const std::optional<std::string>& id, ErrorCode code, const std::string& message);
std::string event_frame(const std::string& event, const Json& data);

const std::vector<std::string>& method_names();
bool is_method(std::string_view name);
//投稿として数えるメソッド (1 人毎分 10 件)
bool is_posting_method(std::string_view name);
//検査を通った payload (前後の空白を落とした値)。形が違えば invalid_request を投げる
Json check_payload(const std::string& method, const Json& payload);

//zod の最初の issue を「場所: 文言」にする (場所が無ければ root)
std::string first_issue(const std::vector<Json>& issues, std::string_view root);

//"owner/name" の形か
bool is_repo_name(std::string_view text);
//プロジェクトコードなどの英数字と ._- だけか (空は通す)
bool is_code(std::string_view text);
//Discord の ID (数字 5〜25 桁)
bool is_discord_id(std::string_view text);

} // namespace concordia::unity_hub
