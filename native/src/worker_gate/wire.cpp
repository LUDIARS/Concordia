// Domain: worker-gate
#include "worker_gate/wire.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <array>
#include <utility>

namespace concordia::worker_gate {

using lapilli::Json;
using lapilli::crypto::base64url_decode;
using lapilli::crypto::base64url_encode;
using lapilli::crypto::CryptoError;

namespace {

constexpr std::size_t kKeyBytes = 32;
constexpr std::size_t kSignatureBytes = 64;
constexpr std::size_t kMaxSender = 64;
constexpr std::string_view kInvitationPrefix = "ccw1.";

const unsigned char* bytes(std::string_view text) {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL はバイト列を unsigned char で受ける
	return reinterpret_cast<const unsigned char*>(text.data());
}
unsigned char* bytes(std::string& text) {
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): 同上
	return reinterpret_cast<unsigned char*>(text.data());
}

std::shared_ptr<EVP_PKEY> own(EVP_PKEY* key) { return {key, EVP_PKEY_free}; }

std::string_view name_of(Direction direction) {
	switch (direction) {
	case Direction::Ask: return "ask";
	case Direction::Answer: return "answer";
	}
	return "";
}

//どの項目にも改行は入らない (送り手の名前は parse_frame、契約と向きは定数)。最後の中身だけが任意
std::string signed_text(Direction direction, std::string_view sender, std::string_view payload) {
	std::string out = kGateContract;
	out += '\n';
	out += name_of(direction);
	out += '\n';
	out += sender;
	out += '\n';
	out += payload;
	return out;
}

bool is_sender(std::string_view name) {
	return !name.empty() && name.size() <= kMaxSender && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
}

//SubjectPublicKeyInfo の、Ed25519 の決まった頭 (RFC 8410)
std::string spki(std::string_view public_key) {
	std::string out("\x30\x2a\x30\x05\x06\x03\x2b\x65\x70\x03\x21\x00", 12);
	out += public_key;
	return out;
}

std::optional<std::string> decoded(const Json& object, const char* name, std::size_t size) {
	const auto it = object.find(name);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	auto out = base64url_decode(it->get<std::string>());
	return out && out->size() == size ? out : std::nullopt;
}

} // namespace

PrivateKey PrivateKey::generate() {
	auto key = own(EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519"));
	if (!key) throw CryptoError("ed25519: keygen failed");
	return PrivateKey(std::move(key));
}

std::optional<PrivateKey> PrivateKey::from_pem(const std::string& pem) {
	const std::unique_ptr<BIO, decltype(&BIO_free)> in(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), &BIO_free);
	if (!in) return std::nullopt;
	auto key = own(PEM_read_bio_PrivateKey(in.get(), nullptr, nullptr, nullptr));
	if (!key || EVP_PKEY_get_id(key.get()) != EVP_PKEY_ED25519) return std::nullopt;
	return PrivateKey(std::move(key));
}

std::optional<PrivateKey> PrivateKey::from_seed(std::string_view seed) {
	if (seed.size() != kKeyBytes) return std::nullopt;
	auto key = own(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, bytes(seed), seed.size()));
	if (!key) return std::nullopt;
	return PrivateKey(std::move(key));
}

std::string PrivateKey::seed() const {
	std::string out(kKeyBytes, '\0');
	std::size_t size = out.size();
	if (EVP_PKEY_get_raw_private_key(key_.get(), bytes(out), &size) != 1 || size != out.size()) throw CryptoError("ed25519: the key cannot be read");
	return out;
}

std::string PrivateKey::public_key() const {
	std::string out(kKeyBytes, '\0');
	std::size_t size = out.size();
	if (EVP_PKEY_get_raw_public_key(key_.get(), bytes(out), &size) != 1 || size != out.size()) throw CryptoError("ed25519: the public key cannot be read");
	return out;
}

std::string PrivateKey::sign(std::string_view message) const {
	const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
	std::string out(kSignatureBytes, '\0');
	std::size_t size = out.size();
	if (!context || EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key_.get()) != 1 || EVP_DigestSign(context.get(), bytes(out), &size, bytes(message), message.size()) != 1 ||
		size != out.size())
		throw CryptoError("ed25519: sign failed");
	return out;
}

bool verify(std::string_view public_key, std::string_view message, std::string_view signature) {
	if (public_key.size() != kKeyBytes || signature.size() != kSignatureBytes) return false;
	const auto key = own(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, bytes(public_key), public_key.size()));
	const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
	return key && context && EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
		EVP_DigestVerify(context.get(), bytes(signature), signature.size(), bytes(message), message.size()) == 1;
}

std::string key_fingerprint(std::string_view public_key) { return lapilli::crypto::sha256_hex(spki(public_key)); }

std::string public_key_pem(std::string_view public_key) { return "-----BEGIN PUBLIC KEY-----\n" + lapilli::crypto::base64_encode(spki(public_key)) + "\n-----END PUBLIC KEY-----\n"; }

std::string seal(const PrivateKey& key, Direction direction, std::string_view sender, std::string_view payload) {
	std::string out(sender);
	out += '.';
	out += base64url_encode(key.public_key());
	out += '.';
	out += base64url_encode(key.sign(signed_text(direction, sender, payload)));
	out += '.';
	out += payload;
	return out;
}

std::optional<Frame> parse_frame(std::string_view text) {
	if (text.size() > kMaxFrame) return std::nullopt;
	//頭の 3 つを、上限の長さの中で切り出す
	const auto next = [&text](std::size_t max) -> std::optional<std::string_view> {
		const auto end = text.substr(0, max + 1).find('.');
		if (end == std::string_view::npos) return std::nullopt;
		const auto out = text.substr(0, end);
		text.remove_prefix(end + 1);
		return out;
	};
	const auto sender = next(kMaxSender);
	const auto key_text = next(2 * kKeyBytes);
	const auto signature_text = next(2 * kSignatureBytes);
	if (!sender || !is_sender(*sender) || !key_text || !signature_text) return std::nullopt;
	auto key = base64url_decode(*key_text);
	auto signature = base64url_decode(*signature_text);
	if (!key || key->size() != kKeyBytes || !signature || signature->size() != kSignatureBytes) return std::nullopt;
	return Frame{.sender = std::string(*sender), .public_key = std::move(*key), .signature = std::move(*signature), .payload = std::string(text)};
}

bool opens(const Frame& frame, Direction direction) { return verify(frame.public_key, signed_text(direction, frame.sender, frame.payload), frame.signature); }

std::string encode_invitation(const Invitation& invitation) {
	return std::string(kInvitationPrefix) + base64url_encode(lapilli::json::stringify(Json{{"url", invitation.url}, {"worker", invitation.worker}, {"control", base64url_encode(invitation.control_key)}}));
}

std::optional<Invitation> parse_invitation(std::string_view text) {
	if (!text.starts_with(kInvitationPrefix) || text.size() > 4096) return std::nullopt;
	const auto raw = base64url_decode(text.substr(kInvitationPrefix.size()));
	const auto body = raw ? lapilli::json::try_parse(*raw) : std::nullopt;
	if (!body || !body->is_object() || body->size() != 3 || !body->contains("url") || !body->at("url").is_string() || !body->contains("worker") || !body->at("worker").is_string()) return std::nullopt;
	auto control = decoded(*body, "control", kKeyBytes);
	const auto url = parse_gate_url(body->at("url").get<std::string>());
	Invitation out{.url = url ? url->base : "", .worker = body->at("worker").get<std::string>(), .control_key = control.value_or("")};
	if (!url || !control || !is_sender(out.worker)) return std::nullopt;
	return out;
}

std::optional<GateUrl> parse_gate_url(const std::string& text) {
	const auto url = lapilli::url::parse(text);
	if (!url || !url->search.empty() || (url->pathname != "/" && !url->pathname.empty())) return std::nullopt;
	const bool here = url->bare_hostname() == "127.0.0.1" || url->bare_hostname() == "::1";
	if (url->protocol != "https:" && !(url->protocol == "http:" && here)) return std::nullopt;
	const GateUrl out{.base = url->protocol + "//" + url->host(), .host = url->host()};
	//利用者名やハッシュが付いた物は受けない
	if (text != out.base && text != out.base + "/") return std::nullopt;
	return out;
}

} // namespace concordia::worker_gate
