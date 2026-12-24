// Domain: session-message-webui
// @spec セッションメッセージ層 — 後続フェーズ設計 / 1. WebUI / 1.4 通知 (Web Push・確定)
#include "web_push/p256.hpp"

#include "shared/narrow.hpp"

#include <lapilli/crypto.hpp>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/param_build.h>

#include <vector>

namespace concordia::web_push {

namespace {

struct PkeyFree {
	void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
};
struct CtxFree {
	void operator()(EVP_PKEY_CTX* p) const { EVP_PKEY_CTX_free(p); }
};
struct MdCtxFree {
	void operator()(EVP_MD_CTX* p) const { EVP_MD_CTX_free(p); }
};
struct BnFree {
	void operator()(BIGNUM* p) const { BN_clear_free(p); }
};
struct GroupFree {
	void operator()(EC_GROUP* p) const { EC_GROUP_free(p); }
};
struct PointFree {
	void operator()(EC_POINT* p) const { EC_POINT_free(p); }
};
struct BldFree {
	void operator()(OSSL_PARAM_BLD* p) const { OSSL_PARAM_BLD_free(p); }
};
struct ParamFree {
	void operator()(OSSL_PARAM* p) const { OSSL_PARAM_free(p); }
};
struct SigFree {
	void operator()(ECDSA_SIG* p) const { ECDSA_SIG_free(p); }
};

using Pkey = std::unique_ptr<EVP_PKEY, PkeyFree>;
using Bn = std::unique_ptr<BIGNUM, BnFree>;

constexpr const char* kGroupName = "prime256v1";

//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
const unsigned char* bytes(std::string_view text) { return reinterpret_cast<const unsigned char*>(text.data()); }

std::unique_ptr<EC_GROUP, GroupFree> group() {
	std::unique_ptr<EC_GROUP, GroupFree> g(EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1));
	if (!g) throw CryptoError("p256: group unavailable");
	return g;
}

//範囲 (1 以上、位数未満) の 32 バイトのスカラー
Bn scalar(std::string_view private_key, const EC_GROUP& g) {
	if (private_key.size() != kP256PrivateKeyBytes) throw CryptoError("p256: private key must be 32 bytes");
	Bn d(BN_bin2bn(bytes(private_key), shared::narrow<int>(private_key.size()), nullptr));
	if (!d) throw CryptoError("p256: bignum failed");
	const BIGNUM* order = EC_GROUP_get0_order(&g);
	if (BN_is_zero(d.get()) || BN_cmp(d.get(), order) >= 0) throw CryptoError("p256: private key out of range");
	return d;
}

std::string point_bytes(const EC_GROUP& g, const EC_POINT& point) {
	std::string out(kP256PublicKeyBytes, '\0');
	const std::size_t written = EC_POINT_point2oct(&g, &point, POINT_CONVERSION_UNCOMPRESSED,
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		reinterpret_cast<unsigned char*>(out.data()), out.size(), nullptr);
	if (written != kP256PublicKeyBytes) throw CryptoError("p256: point encoding failed");
	return out;
}

Pkey from_params(OSSL_PARAM_BLD* bld, int selection) {
	std::unique_ptr<OSSL_PARAM, ParamFree> params(OSSL_PARAM_BLD_to_param(bld));
	if (!params) throw CryptoError("p256: params failed");
	std::unique_ptr<EVP_PKEY_CTX, CtxFree> ctx(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr));
	EVP_PKEY* raw = nullptr;
	if (!ctx || EVP_PKEY_fromdata_init(ctx.get()) != 1 || EVP_PKEY_fromdata(ctx.get(), &raw, selection, params.get()) != 1) {
		throw CryptoError("p256: key import failed");
	}
	return Pkey(raw);
}

Pkey public_pkey(std::string_view public_key) {
	if (public_key.size() != kP256PublicKeyBytes || static_cast<unsigned char>(public_key[0]) != 0x04) {
		throw CryptoError("p256: public key must be an uncompressed point");
	}
	//曲線の上の点かを先に確かめる (EC_POINT_oct2point は曲線の外の点を断る)
	auto g = group();
	std::unique_ptr<EC_POINT, PointFree> point(EC_POINT_new(g.get()));
	if (!point || EC_POINT_oct2point(g.get(), point.get(), bytes(public_key), public_key.size(), nullptr) != 1 ||
		EC_POINT_is_at_infinity(g.get(), point.get())) {
		throw CryptoError("p256: public key is not on the curve");
	}
	std::unique_ptr<OSSL_PARAM_BLD, BldFree> bld(OSSL_PARAM_BLD_new());
	if (!bld || OSSL_PARAM_BLD_push_utf8_string(bld.get(), OSSL_PKEY_PARAM_GROUP_NAME, kGroupName, 0) != 1 ||
		OSSL_PARAM_BLD_push_octet_string(bld.get(), OSSL_PKEY_PARAM_PUB_KEY, public_key.data(), public_key.size()) != 1) {
		throw CryptoError("p256: params failed");
	}
	return from_params(bld.get(), EVP_PKEY_PUBLIC_KEY);
}

Pkey private_pkey(std::string_view private_key) {
	auto g = group();
	const Bn d = scalar(private_key, *g);
	const std::string pub = p256_public_from_private(private_key);
	std::unique_ptr<OSSL_PARAM_BLD, BldFree> bld(OSSL_PARAM_BLD_new());
	if (!bld || OSSL_PARAM_BLD_push_utf8_string(bld.get(), OSSL_PKEY_PARAM_GROUP_NAME, kGroupName, 0) != 1 ||
		OSSL_PARAM_BLD_push_BN(bld.get(), OSSL_PKEY_PARAM_PRIV_KEY, d.get()) != 1 ||
		OSSL_PARAM_BLD_push_octet_string(bld.get(), OSSL_PKEY_PARAM_PUB_KEY, pub.data(), pub.size()) != 1) {
		throw CryptoError("p256: params failed");
	}
	return from_params(bld.get(), EVP_PKEY_KEYPAIR);
}

} // namespace

std::string p256_public_from_private(std::string_view private_key) {
	auto g = group();
	const Bn d = scalar(private_key, *g);
	std::unique_ptr<EC_POINT, PointFree> point(EC_POINT_new(g.get()));
	if (!point || EC_POINT_mul(g.get(), point.get(), d.get(), nullptr, nullptr, nullptr) != 1) throw CryptoError("p256: point multiply failed");
	return point_bytes(*g, *point);
}

P256KeyPair generate_p256() {
	auto g = group();
	const BIGNUM* order = EC_GROUP_get0_order(g.get());
	Bn d(BN_new());
	//1 以上、位数未満 (BN_priv_rand_range は OpenSSL の乱数源だけを使う)
	do {
		if (!d || BN_priv_rand_range(d.get(), order) != 1) throw CryptoError("p256: random failed");
	} while (BN_is_zero(d.get()));
	P256KeyPair pair;
	pair.private_key.assign(kP256PrivateKeyBytes, '\0');
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	if (BN_bn2binpad(d.get(), reinterpret_cast<unsigned char*>(pair.private_key.data()), static_cast<int>(kP256PrivateKeyBytes)) !=
		static_cast<int>(kP256PrivateKeyBytes)) {
		throw CryptoError("p256: encoding failed");
	}
	pair.public_key = p256_public_from_private(pair.private_key);
	return pair;
}

bool is_valid_p256_public(std::string_view public_key) {
	try {
		public_pkey(public_key);
		return true;
	} catch (const CryptoError&) {
		return false;
	}
}

std::string p256_ecdh(std::string_view private_key, std::string_view peer_public_key) {
	const Pkey own = private_pkey(private_key);
	const Pkey peer = public_pkey(peer_public_key);
	std::unique_ptr<EVP_PKEY_CTX, CtxFree> ctx(EVP_PKEY_CTX_new_from_pkey(nullptr, own.get(), nullptr));
	if (!ctx || EVP_PKEY_derive_init(ctx.get()) != 1 || EVP_PKEY_derive_set_peer(ctx.get(), peer.get()) != 1) {
		throw CryptoError("p256: ecdh init failed");
	}
	std::size_t length = 0;
	if (EVP_PKEY_derive(ctx.get(), nullptr, &length) != 1 || length != 32) throw CryptoError("p256: ecdh failed");
	std::string secret(length, '\0');
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	if (EVP_PKEY_derive(ctx.get(), reinterpret_cast<unsigned char*>(secret.data()), &length) != 1 || length != 32) {
		lapilli::crypto::cleanse(secret);
		throw CryptoError("p256: ecdh failed");
	}
	return secret;
}

std::string p256_sign_es256(std::string_view private_key, std::string_view message) {
	const Pkey key = private_pkey(private_key);
	std::unique_ptr<EVP_MD_CTX, MdCtxFree> md(EVP_MD_CTX_new());
	if (!md || EVP_DigestSignInit_ex(md.get(), nullptr, "SHA256", nullptr, nullptr, key.get(), nullptr) != 1) {
		throw CryptoError("p256: sign init failed");
	}
	std::size_t length = 0;
	if (EVP_DigestSign(md.get(), nullptr, &length, bytes(message), message.size()) != 1) throw CryptoError("p256: sign failed");
	std::vector<unsigned char> der(length);
	if (EVP_DigestSign(md.get(), der.data(), &length, bytes(message), message.size()) != 1) throw CryptoError("p256: sign failed");
	const unsigned char* cursor = der.data();
	std::unique_ptr<ECDSA_SIG, SigFree> sig(d2i_ECDSA_SIG(nullptr, &cursor, static_cast<long>(length)));
	if (!sig) throw CryptoError("p256: signature decode failed");
	const BIGNUM* r = nullptr;
	const BIGNUM* s = nullptr;
	ECDSA_SIG_get0(sig.get(), &r, &s);
	std::string out(64, '\0');
	//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
	auto* raw = reinterpret_cast<unsigned char*>(out.data());
	if (BN_bn2binpad(r, raw, 32) != 32 || BN_bn2binpad(s, raw + 32, 32) != 32) throw CryptoError("p256: signature encoding failed");
	return out;
}

} // namespace concordia::web_push
