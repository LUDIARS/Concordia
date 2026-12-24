// Domain: session-message-webui
// @spec セッションメッセージ層 — 後続フェーズ設計 / 1. WebUI / 1.4 通知 (Web Push・確定)
#include "web_push/vapid.hpp"

#include "web_push/p256.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

namespace concordia::web_push {

std::optional<std::string> vapid_audience(std::string_view endpoint) {
	const auto url = lapilli::url::parse(endpoint);
	if (!url || !url->special || url->hostname.empty()) return std::nullopt;
	return url->origin();
}

bool is_valid_vapid_subject(std::string_view subject) {
	if (subject.rfind("mailto:", 0) == 0) return subject.size() > 7;
	const auto url = lapilli::url::parse(subject);
	return url && url->protocol == "https:" && !url->hostname.empty();
}

std::string make_vapid_jwt(std::string_view audience, std::string_view subject, std::int64_t expires_at_seconds, const VapidKeys& keys) {
	//キーの順は web-push (jws) と同じ
	const std::string header = R"({"typ":"JWT","alg":"ES256"})";
	lapilli::Json claims = lapilli::Json::object();
	claims["aud"] = std::string(audience);
	claims["exp"] = expires_at_seconds;
	claims["sub"] = std::string(subject);
	const std::string signing_input =
		lapilli::crypto::base64url_encode(header) + "." + lapilli::crypto::base64url_encode(lapilli::json::stringify(claims));
	return signing_input + "." + lapilli::crypto::base64url_encode(p256_sign_es256(keys.private_key, signing_input));
}

std::string vapid_authorization(std::string_view jwt, const VapidKeys& keys) {
	return "vapid t=" + std::string(jwt) + ", k=" + lapilli::crypto::base64url_encode(keys.public_key);
}

std::optional<VapidKeys> decode_vapid_keys(std::string_view public_b64url, std::string_view private_b64url) {
	auto pub = lapilli::crypto::base64url_decode(public_b64url);
	auto priv = lapilli::crypto::base64url_decode(private_b64url);
	if (!pub || !priv || pub->size() != kP256PublicKeyBytes || priv->size() != kP256PrivateKeyBytes) {
		if (priv) lapilli::crypto::cleanse(*priv);
		return std::nullopt;
	}
	try {
		if (p256_public_from_private(*priv) != *pub) {
			lapilli::crypto::cleanse(*priv);
			return std::nullopt;
		}
	} catch (const CryptoError&) {
		lapilli::crypto::cleanse(*priv);
		return std::nullopt;
	}
	return VapidKeys{std::move(*pub), std::move(*priv)};
}

VapidKeys generate_vapid_keys() {
	auto pair = generate_p256();
	return VapidKeys{std::move(pair.public_key), std::move(pair.private_key)};
}

} // namespace concordia::web_push
