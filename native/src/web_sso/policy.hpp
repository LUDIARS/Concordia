// Domain: web-access
// 公開ホストの判定と Cookie の扱い (spec/feature/web-sso.md CC-SSO-INV-03 / INV-04)。TS 版 src/web-sso/policy.ts と同じ。
// 入出力は文字列だけにして、HTTP と WS の両方から使う。
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::web_sso {

inline constexpr std::string_view kSsoCookie = "__Host-cc-sso";

//名前 (小文字) からヘッダーの値。無ければ nullopt
using HeaderReader = std::function<std::optional<std::string>(std::string_view name)>;

//Host ヘッダーからポートを外して小文字にする。IPv6 の [..] はそのまま残す
std::string host_without_port(const std::optional<std::string>& host);

//公開側の要求か。Host が公開ホストに一致するか、トンネル由来のヘッダー (cf-ray / cf-connecting-ip / cf-access-jwt-assertion) があれば公開側
bool is_public_request(std::string_view public_host, const HeaderReader& header);

//トンネル由来のヘッダー (cf-ray / cf-connecting-ip / cf-access-jwt-assertion) があるか
bool has_tunnel_headers(const HeaderReader& header);

//公開ホストで通す組織ロール (owner / admin)
bool role_allowed(std::string_view role);

//Cookie ヘッダーから 1 つの値を読む。無い・読めなければ空文字
std::string read_cookie(std::string_view name, const std::optional<std::string>& cookie_header);
//Cookie ヘッダーから SSO の token を読む。無い・読めなければ空文字
std::string read_sso_cookie(const std::optional<std::string>& cookie_header);

//SSO token を置く Set-Cookie。max_age_seconds は Cernere が返した期限までの秒数
std::string sso_cookie(std::string_view token, double max_age_seconds);

//SSO token を消す Set-Cookie
std::string clear_sso_cookie();

} // namespace concordia::web_sso
