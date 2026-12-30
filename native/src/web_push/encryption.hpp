// Domain: session-message-webui
// Web Push の本文の暗号化 (RFC 8291、Content-Encoding: aes128gcm の 1 レコード)。
// TS 版は web-push パッケージ (http_ece) に任せていた。形は web-push の既定と同じ:
//   本文 = salt (16) || rs (4、ビッグエンディアン、4096) || idlen (1) = 65 || keyid = 送り手の一時の公開鍵 (65) || 暗号文 || tag (16)
//   平文の後ろに区切り 0x02 を置き、詰め物は足さない
// 一時の鍵と salt は既定では毎回作る。試験 (RFC 8291 付録 A の値) のときだけ外から渡せる。
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::web_push {

inline constexpr std::size_t kSaltBytes = 16;
inline constexpr std::size_t kAuthSecretMinBytes = 16;
inline constexpr std::uint32_t kRecordSize = 4096;
//ヘッダー (16 + 4 + 1 + 65) と tag (16) と区切り (1)
inline constexpr std::size_t kEncryptionOverhead = 86 + 16 + 1;
//送れる平文の上限 (本文全体を 4096 バイト以内にする。押し出し側のサービスは 4096 バイトまでを受ける)
inline constexpr std::size_t kMaxPlaintextBytes = 4096 - kEncryptionOverhead;

class EncryptionError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct EncryptionOverride {
	std::string sender_private_key;	//32 バイト
	std::string salt;	//16 バイト
};

//ua_public_key は購読の p256dh (65 バイト)、auth_secret は購読の auth (16 バイト以上。web-push と同じく全体を鍵に使う)。
//鍵が不正・平文が長すぎれば EncryptionError
std::string encrypt_aes128gcm(std::string_view plaintext, std::string_view ua_public_key, std::string_view auth_secret,
	const std::optional<EncryptionOverride>& fixed = std::nullopt);

} // namespace concordia::web_push
