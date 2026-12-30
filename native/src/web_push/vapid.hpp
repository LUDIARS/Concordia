// Domain: session-message-webui
// VAPID (RFC 8292) の名乗り。TS 版は web-push パッケージの setVapidDetails / getVapidHeaders に任せていた。
// 形は web-push の既定と同じ:
//   JWT のヘッダーは {"typ":"JWT","alg":"ES256"}、本体は {"aud":<押し出し先の origin>,"exp":<今 + 12 時間>,"sub":<連絡先>}
//   Authorization: vapid t=<JWT>, k=<公開鍵の base64url>
// 連絡先は TS 版と同じ mailto:concordia@localhost を既定にする (env で変えられる。mailto: か https: だけ)。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::web_push {

inline constexpr std::string_view kDefaultVapidSubject = "mailto:concordia@localhost";
//web-push の既定と同じ 12 時間
inline constexpr std::int64_t kVapidExpirySeconds = 12 * 60 * 60;

struct VapidKeys {
	std::string public_key;	//65 バイト
	std::string private_key;	//32 バイト
};

//押し出し先の origin (JWT の aud)。URL として読めなければ nullopt
std::optional<std::string> vapid_audience(std::string_view endpoint);
//web-push と同じく mailto: か https: の URL だけを連絡先にする
bool is_valid_vapid_subject(std::string_view subject);
std::string make_vapid_jwt(std::string_view audience, std::string_view subject, std::int64_t expires_at_seconds, const VapidKeys& keys);
std::string vapid_authorization(std::string_view jwt, const VapidKeys& keys);

//保存の形 (web-push の generateVAPIDKeys と同じ base64url、詰め物なし) から読む。形が違う・組が合わなければ nullopt
std::optional<VapidKeys> decode_vapid_keys(std::string_view public_b64url, std::string_view private_b64url);
VapidKeys generate_vapid_keys();

} // namespace concordia::web_push
