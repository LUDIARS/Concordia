// Domain: persistence
#include "shared/secret_box.hpp"

#include "shared/narrow.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <openssl/evp.h>

#include <fstream>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

namespace concordia::shared {

namespace {

constexpr std::string_view kPrefix = "enc:v1:";
constexpr std::size_t kIvBytes = 12;
constexpr std::size_t kTagBytes = 16;
constexpr std::size_t kKeyBytes = 32;

struct CtxFree {
	void operator()(EVP_CIPHER_CTX* ctx) const noexcept { EVP_CIPHER_CTX_free(ctx); }
};
using Ctx = std::unique_ptr<EVP_CIPHER_CTX, CtxFree>;

//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
const unsigned char* bytes(std::string_view s) { return reinterpret_cast<const unsigned char*>(s.data()); }

std::vector<std::string_view> split3(std::string_view body) {
	std::vector<std::string_view> parts;
	std::size_t start = 0;
	while (true) {
		const auto colon = body.find(':', start);
		if (colon == std::string_view::npos) {
			parts.push_back(body.substr(start));
			return parts;
		}
		parts.push_back(body.substr(start, colon - start));
		start = colon + 1;
	}
}

} // namespace

SecretBox::SecretBox(std::string key) : key_(std::move(key)) {
	if (key_.size() != kKeyBytes) {
		lapilli::crypto::cleanse(key_);
		throw SecretBoxError("secret-box: key must be 32 bytes");
	}
}

SecretBox::~SecretBox() { lapilli::crypto::cleanse(key_); }

bool is_encrypted(std::string_view value) { return value.substr(0, kPrefix.size()) == kPrefix; }

std::string SecretBox::encrypt(std::string_view plain) const {
	if (!std::in_range<int>(plain.size())) throw SecretBoxError("secret-box: encrypt failed");
	const std::string iv = lapilli::crypto::random_bytes(kIvBytes);
	Ctx ctx(EVP_CIPHER_CTX_new());
	if (!ctx) throw SecretBoxError("secret-box: cipher context");
	std::string ct(plain.size(), '\0');
	std::string tag(kTagBytes, '\0');
	int len = 0;
	int total = 0;
	if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
		EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(kIvBytes), nullptr) != 1 ||
		EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, bytes(key_), bytes(iv)) != 1 ||
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		EVP_EncryptUpdate(ctx.get(), reinterpret_cast<unsigned char*>(ct.data()), &len, bytes(plain), narrow<int>(plain.size())) != 1) {
		throw SecretBoxError("secret-box: encrypt failed");
	}
	total = len;
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	if (EVP_EncryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char*>(ct.data()) + total, &len) != 1 ||
		EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, static_cast<int>(kTagBytes), tag.data()) != 1) {
		throw SecretBoxError("secret-box: encrypt failed");
	}
	ct.resize(static_cast<std::size_t>(total + len));
	return std::string(kPrefix) + lapilli::crypto::base64_encode(iv) + ":" + lapilli::crypto::base64_encode(tag) + ":" +
		lapilli::crypto::base64_encode(ct);
}

std::optional<std::string> SecretBox::decrypt(std::string_view enc) const {
	if (!is_encrypted(enc)) return std::nullopt;
	const auto parts = split3(enc.substr(kPrefix.size()));
	if (parts.size() != 3) return std::nullopt;
	const auto iv = lapilli::crypto::base64_decode(parts[0]);
	const auto tag = lapilli::crypto::base64_decode(parts[1]);
	const auto ct = lapilli::crypto::base64_decode(parts[2]);
	//node は 12 バイト以外の IV も受けるが、TS 版の暗号化は 12 バイトだけを作る。タグは 16 バイト
	if (!iv || !tag || !ct || iv->empty() || tag->size() != kTagBytes) return std::nullopt;
	if (!std::in_range<int>(iv->size()) || !std::in_range<int>(ct->size())) return std::nullopt;
	Ctx ctx(EVP_CIPHER_CTX_new());
	if (!ctx) return std::nullopt;
	std::string plain(ct->size(), '\0');
	int len = 0;
	if (EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
		EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv->size()), nullptr) != 1 ||
		EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, bytes(key_), bytes(*iv)) != 1 ||
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		EVP_DecryptUpdate(ctx.get(), reinterpret_cast<unsigned char*>(plain.data()), &len, bytes(*ct), static_cast<int>(ct->size())) != 1) {
		lapilli::crypto::cleanse(plain);
		return std::nullopt;
	}
	const int total = len;
	std::string tag_copy = *tag;
	if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, static_cast<int>(kTagBytes), tag_copy.data()) != 1 ||
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		EVP_DecryptFinal_ex(ctx.get(), reinterpret_cast<unsigned char*>(plain.data()) + total, &len) != 1) {
		lapilli::crypto::cleanse(plain);
		return std::nullopt;
	}
	plain.resize(static_cast<std::size_t>(total + len));
	return plain;
}

std::optional<std::string> resolve_secret_key(std::optional<std::string_view> env_value, const std::string& key_file) {
	if (env_value) {
		const std::string trimmed = lapilli::text::js_trim(*env_value);
		if (!trimmed.empty()) return lapilli::crypto::sha256_raw(trimmed);
	}
	std::ifstream in(key_file, std::ios::binary);
	if (!in) return std::nullopt;
	std::stringstream buffer;
	buffer << in.rdbuf();
	std::string text = buffer.str();
	auto key = lapilli::crypto::base64_decode(lapilli::text::js_trim(text));
	lapilli::crypto::cleanse(text);
	if (!key || key->size() != kKeyBytes) throw SecretBoxError("secret-box: key file " + key_file + " is invalid (expected 32-byte base64)");
	return key;
}

} // namespace concordia::shared
