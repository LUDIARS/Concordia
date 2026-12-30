// Domain: session-message-webui
// Web Push で使う P-256 (prime256v1) の小さな包み。OpenSSL 3 の EVP と EC_POINT だけを使い、自前の暗号の計算はしない。
// TS 版は web-push パッケージ (Node の crypto) に任せていた部分 (src/push/service.ts)。
//   - 鍵の表し方は web-push と同じ: 公開鍵は非圧縮の点 65 バイト (0x04 || X || Y)、秘密鍵は 32 バイトのスカラー
//   - ECDH の共有の値は X 座標の 32 バイト
//   - ES256 の署名は JWS の形 (r || s を 32 バイトずつ、計 64 バイト)
// 鍵の値は例外の文言に出さない。
#pragma once
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace concordia::web_push {

class CryptoError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

inline constexpr std::size_t kP256PublicKeyBytes = 65;
inline constexpr std::size_t kP256PrivateKeyBytes = 32;

struct P256KeyPair {
	std::string public_key;	//65 バイト
	std::string private_key;	//32 バイト
};

//新しい鍵の組
P256KeyPair generate_p256();
//秘密鍵から公開鍵を求める (範囲外・形違いは CryptoError)
std::string p256_public_from_private(std::string_view private_key);
//曲線の上の非圧縮の点か
bool is_valid_p256_public(std::string_view public_key);
//ECDH。相手の点が不正なら CryptoError
std::string p256_ecdh(std::string_view private_key, std::string_view peer_public_key);
//ES256 (SHA-256 の ECDSA) の署名、r || s の 64 バイト
std::string p256_sign_es256(std::string_view private_key, std::string_view message);

} // namespace concordia::web_push
