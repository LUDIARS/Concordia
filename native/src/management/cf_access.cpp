// Domain: management
#include "management/cf_access.hpp"

#include "shared/narrow.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>

#include <algorithm>
#include <memory>
#include <regex>
#include <stdexcept>
#include <vector>

namespace concordia::management {

using lapilli::json::Json;

namespace {

constexpr std::int64_t kKeyTtlMs = 10 * 60000;
constexpr std::int64_t kUnknownKidRetryMs = 60000;
constexpr std::size_t kMaxAssertion = 8192;

template <auto Free>
struct Freed {
	template <class T>
	void operator()(T* p) const {
		Free(p);
	}
};
using Bn = std::unique_ptr<BIGNUM, Freed<BN_free>>;
using Pkey = std::unique_ptr<EVP_PKEY, Freed<EVP_PKEY_free>>;
using PkeyCtx = std::unique_ptr<EVP_PKEY_CTX, Freed<EVP_PKEY_CTX_free>>;
using MdCtx = std::unique_ptr<EVP_MD_CTX, Freed<EVP_MD_CTX_free>>;
using ParamBuilder = std::unique_ptr<OSSL_PARAM_BLD, Freed<OSSL_PARAM_BLD_free>>;
using Params = std::unique_ptr<OSSL_PARAM, Freed<OSSL_PARAM_free>>;

//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
const unsigned char* bytes(std::string_view text) { return reinterpret_cast<const unsigned char*>(text.data()); }

std::string text_at(const Json& object, const char* name) {
	const auto it = object.find(name);
	return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

Bn number(const Json& jwk, const char* name) {
	const auto raw = lapilli::crypto::base64url_decode(text_at(jwk, name));
	return raw && !raw->empty() ? Bn(BN_bin2bn(bytes(*raw), shared::narrow<int>(raw->size()), nullptr)) : nullptr;
}

Pkey rsa_key(const Json& jwk) {
	const auto n = number(jwk, "n");
	const auto e = number(jwk, "e");
	const ParamBuilder builder(OSSL_PARAM_BLD_new());
	if (!n || !e || !builder || !OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_N, n.get()) || !OSSL_PARAM_BLD_push_BN(builder.get(), OSSL_PKEY_PARAM_RSA_E, e.get())) {
		return nullptr;
	}
	const Params params(OSSL_PARAM_BLD_to_param(builder.get()));
	const PkeyCtx ctx(EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr));
	EVP_PKEY* key = nullptr;
	if (!params || !ctx || EVP_PKEY_fromdata_init(ctx.get()) <= 0 || EVP_PKEY_fromdata(ctx.get(), &key, EVP_PKEY_PUBLIC_KEY, params.get()) <= 0) return nullptr;
	return Pkey(key);
}

bool verify_rs256(std::string_view input, std::string_view signature, const Json& jwk) {
	const auto key = rsa_key(jwk);
	const MdCtx ctx(EVP_MD_CTX_new());
	return key && ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) == 1 &&
		EVP_DigestVerify(ctx.get(), bytes(signature), signature.size(), bytes(input), input.size()) == 1;
}

struct Jwt {
	Json header;
	Json payload;
	std::string signing_input;
	std::string signature;
};
std::optional<Jwt> decode(std::string_view token) {
	const auto parts = lapilli::text::split(std::string(token), '.');
	if (parts.size() != 3) return std::nullopt;
	std::vector<std::string> raw;
	for (const auto& part : parts) {
		auto decoded = part.empty() ? std::nullopt : lapilli::crypto::base64url_decode(part);
		if (!decoded) return std::nullopt;
		raw.push_back(std::move(*decoded));
	}
	auto header = lapilli::json::try_parse(raw[0]);
	auto payload = lapilli::json::try_parse(raw[1]);
	if (!header || !header->is_object() || !payload || !payload->is_object()) return std::nullopt;
	return Jwt{std::move(*header), std::move(*payload), parts[0] + "." + parts[1], std::move(raw[2])};
}

bool claims_accepted(const Json& payload, const CfAccessConfig& config, std::int64_t now_ms) {
	const auto now = static_cast<double>(now_ms / 1000);
	const auto get = [&](const char* name) { return payload.value(name, Json(nullptr)); };
	const auto aud = get("aud");
	const bool for_us = aud.is_array() ? std::find(aud.begin(), aud.end(), Json(config.audience)) != aud.end() : aud == config.audience;
	const auto exp = get("exp");
	const auto nbf = get("nbf");
	return get("iss") == config.team_domain && for_us && exp.is_number() && exp.get<double>() > now && (!payload.contains("nbf") || (nbf.is_number() && nbf.get<double>() <= now));
}

} // namespace

std::optional<CfAccessConfig> parse_cf_access(const std::string& team_domain, const std::string& audience) {
	static const std::regex kAudience("[A-Fa-f0-9]{32,128}");
	const auto team = lapilli::text::js_trim(team_domain);
	const auto aud = lapilli::text::js_trim(audience);
	if (team.empty() && aud.empty()) return std::nullopt;
	if (team.empty() || aud.empty()) throw std::invalid_argument("Cloudflare Access の team domain と audience は両方必要です");
	const auto url = lapilli::url::parse(team);
	if (!url || url->protocol != "https:" || url->origin() != team) throw std::invalid_argument("Cloudflare Access の team domain が不正です");
	if (!std::regex_match(aud, kAudience)) throw std::invalid_argument("Cloudflare Access の audience tag が不正です");
	return CfAccessConfig{.team_domain = team, .audience = aud};
}

CfAccessVerifier::CfAccessVerifier(CfAccessConfig config, FetchKeys fetch_keys, std::function<std::int64_t()> now_ms)
	: config_(std::move(config)), fetch_keys_(std::move(fetch_keys)), now_ms_(std::move(now_ms)) {}

void CfAccessVerifier::refresh() {
	fetched_at_ = now_ms_();
	Json body;
	try {
		body = fetch_keys_(config_.team_domain + "/cdn-cgi/access/certs");
	} catch (const std::exception&) {
		return;	//前の鍵を持ち続ける
	}
	keys_.clear();
	const auto keys = body.is_object() ? body.value("keys", Json::array()) : Json::array();
	for (const auto& key : keys) {
		if (key.is_object() && text_at(key, "kty") == "RSA" && !text_at(key, "kid").empty()) keys_[text_at(key, "kid")] = key;
	}
}

const Json* CfAccessVerifier::key_for(const std::string& kid) {
	const auto age = [&] { return fetched_at_ ? now_ms_() - *fetched_at_ : INT64_MAX; };
	if (keys_.empty() || age() > kKeyTtlMs) refresh();
	if (!keys_.contains(kid) && age() > kUnknownKidRetryMs) refresh();
	const auto it = keys_.find(kid);
	return it == keys_.end() ? nullptr : &it->second;
}

bool CfAccessVerifier::verify(std::string_view assertion) {
	if (assertion.empty() || assertion.size() > kMaxAssertion) return false;
	const auto jwt = decode(assertion);
	if (!jwt || text_at(jwt->header, "alg") != "RS256" || text_at(jwt->header, "kid").empty()) return false;
	const std::lock_guard lock(mutex_);
	const auto* key = key_for(text_at(jwt->header, "kid"));
	return key && verify_rs256(jwt->signing_input, jwt->signature, *key) && claims_accepted(jwt->payload, config_, now_ms_());
}

} // namespace concordia::management
