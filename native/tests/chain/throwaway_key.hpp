// Domain: service-chain
// 試験のたびに作る、使い捨ての鍵。本番の物は使わない。
#pragma once
#include <celeritas/identity.hpp>
#include <portus/tls_mutual.hpp>

#include <openssl/evp.h>
#include <openssl/pem.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace concordia::test {

using OwnedKey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;

inline OwnedKey make_key(const char* type = "ED25519") {
	OwnedKey key(std::string(type) == "EC" ? EVP_EC_gen("P-256") : EVP_PKEY_Q_keygen(nullptr, nullptr, type), EVP_PKEY_free);
	if (!key) throw std::runtime_error("no key for the test");
	return key;
}
//秘密鍵の PEM
inline std::string pem(const OwnedKey& key) {
	const std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()), BIO_free);
	PEM_write_bio_PrivateKey(bio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr);
	char* data = nullptr;
	const long size = BIO_get_mem_data(bio.get(), &data);
	return {data, static_cast<std::size_t>(size)};
}
inline std::string new_key(const char* type = "ED25519") { return pem(make_key(type)); }

inline celeritas::Identity identity_of(const std::string& key_pem) { return {.certificate_pem = portus::tls_self_signed(key_pem), .private_key_pem = key_pem}; }
inline std::string fingerprint(const std::string& key_pem) { return portus::tls_key_sha256(identity_of(key_pem).certificate_pem).value(); }

} // namespace concordia::test
