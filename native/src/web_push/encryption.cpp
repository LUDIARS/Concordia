// Domain: session-message-webui
// @spec セッションメッセージ層 — 後続フェーズ設計 / 1. WebUI / 1.4 通知 (Web Push・確定)
#include "web_push/encryption.hpp"

#include "shared/narrow.hpp"
#include "web_push/p256.hpp"

#include <lapilli/crypto.hpp>

#include <openssl/evp.h>

#include <memory>
#include <utility>

namespace concordia::web_push {

namespace {

struct CipherFree {
	void operator()(EVP_CIPHER_CTX* p) const { EVP_CIPHER_CTX_free(p); }
};

//HKDF (RFC 5869) で 32 バイト以下を取り出す 1 ブロックだけの形
std::string hkdf_expand_one(std::string_view prk, std::string_view info, std::size_t length) {
	std::string block = lapilli::crypto::hmac_sha256(prk, std::string(info) + '\x01');
	block.resize(length);
	return block;
}

std::string aes128gcm_seal(std::string_view key, std::string_view nonce, std::string_view plain) {
	if (!std::in_range<int>(nonce.size()) || !std::in_range<int>(plain.size())) throw EncryptionError("aes128gcm: input too large");
	std::unique_ptr<EVP_CIPHER_CTX, CipherFree> ctx(EVP_CIPHER_CTX_new());
	if (!ctx || EVP_EncryptInit_ex(ctx.get(), EVP_aes_128_gcm(), nullptr, nullptr, nullptr) != 1 ||
		EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, shared::narrow<int>(nonce.size()), nullptr) != 1 ||
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, reinterpret_cast<const unsigned char*>(key.data()),
			//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
			reinterpret_cast<const unsigned char*>(nonce.data())) != 1) {
		throw EncryptionError("aes128gcm: init failed");
	}
	std::string out(plain.size() + 16, '\0');
	int written = 0;
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	if (EVP_EncryptUpdate(ctx.get(), reinterpret_cast<unsigned char*>(out.data()), &written,
			//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
			reinterpret_cast<const unsigned char*>(plain.data()), shared::narrow<int>(plain.size())) != 1) {
		throw EncryptionError("aes128gcm: encrypt failed");
	}
	int tail = 0;
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	if (EVP_EncryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char*>(out.data()) + written, &tail) != 1) {
		throw EncryptionError("aes128gcm: encrypt failed");
	}
	const std::size_t length = static_cast<std::size_t>(written + tail);
	if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, 16, out.data() + length) != 1) throw EncryptionError("aes128gcm: tag failed");
	out.resize(length + 16);
	return out;
}

} // namespace

std::string encrypt_aes128gcm(std::string_view plaintext, std::string_view ua_public_key, std::string_view auth_secret,
	const std::optional<EncryptionOverride>& fixed) {
	if (plaintext.size() > kMaxPlaintextBytes) throw EncryptionError("payload too large");
	if (auth_secret.size() < kAuthSecretMinBytes) throw EncryptionError("subscription auth secret is too short");
	if (!is_valid_p256_public(ua_public_key)) throw EncryptionError("subscription p256dh is not a P-256 point");

	P256KeyPair sender;
	std::string salt;
	if (fixed) {
		if (fixed->salt.size() != kSaltBytes) throw EncryptionError("salt must be 16 bytes");
		sender.private_key = fixed->sender_private_key;
		sender.public_key = p256_public_from_private(sender.private_key);
		salt = fixed->salt;
	} else {
		sender = generate_p256();
		salt = lapilli::crypto::random_bytes(kSaltBytes);
	}

	std::string ecdh = p256_ecdh(sender.private_key, ua_public_key);
	lapilli::crypto::cleanse(sender.private_key);
	//PRK_key = HMAC(auth_secret, ecdh)、IKM = HKDF-Expand(PRK_key, "WebPush: info" 0 || ua_public || as_public, 32)
	std::string prk_key = lapilli::crypto::hmac_sha256(auth_secret, ecdh);
	lapilli::crypto::cleanse(ecdh);
	std::string key_info("WebPush: info", 13);
	key_info.push_back('\0');
	key_info.append(ua_public_key);
	key_info.append(sender.public_key);
	std::string ikm = hkdf_expand_one(prk_key, key_info, 32);
	lapilli::crypto::cleanse(prk_key);
	//PRK = HMAC(salt, IKM)、CEK と NONCE を取り出す
	std::string prk = lapilli::crypto::hmac_sha256(salt, ikm);
	lapilli::crypto::cleanse(ikm);
	std::string cek = hkdf_expand_one(prk, std::string("Content-Encoding: aes128gcm\0", 28), 16);
	const std::string nonce = hkdf_expand_one(prk, std::string("Content-Encoding: nonce\0", 24), 12);
	lapilli::crypto::cleanse(prk);

	//最後のレコードの区切り 0x02 (詰め物なし)
	std::string record(plaintext);
	record.push_back('\x02');
	std::string sealed;
	try {
		sealed = aes128gcm_seal(cek, nonce, record);
	} catch (...) {
		lapilli::crypto::cleanse(cek);
		lapilli::crypto::cleanse(record);
		throw;
	}
	lapilli::crypto::cleanse(cek);
	lapilli::crypto::cleanse(record);

	std::string body = salt;
	body.push_back(static_cast<char>((kRecordSize >> 24) & 0xff));
	body.push_back(static_cast<char>((kRecordSize >> 16) & 0xff));
	body.push_back(static_cast<char>((kRecordSize >> 8) & 0xff));
	body.push_back(static_cast<char>(kRecordSize & 0xff));
	body.push_back(static_cast<char>(sender.public_key.size()));
	body.append(sender.public_key);
	body.append(sealed);
	return body;
}

} // namespace concordia::web_push
