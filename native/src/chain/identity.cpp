// Domain: service-chain
#include "chain/identity.hpp"

#include "shared/narrow.hpp"

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <array>
#include <limits>
#include <memory>
#include <string_view>

namespace concordia::chain {

namespace {

//時計のずれた相手にも、有効期間の内に見えるようにする
constexpr long kNotBefore = -24L * 3600;
constexpr long kNotAfter = 3650L * 24 * 3600;

struct Free {
	void operator()(BIO* p) const noexcept { BIO_free(p); }
	void operator()(X509* p) const noexcept { X509_free(p); }
	void operator()(EVP_PKEY* p) const noexcept { EVP_PKEY_free(p); }
};
template <class T>
using Owned = std::unique_ptr<T, Free>;

//鍵に合言葉があっても端末に聞きに行かない
int no_passphrase(char*, int, int, void*) { return -1; }

Owned<EVP_PKEY> read_key(const std::string& pem) {
	if (pem.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return nullptr;
	const Owned<BIO> bio(BIO_new_mem_buf(pem.data(), shared::narrow<int>(pem.size())));
	return Owned<EVP_PKEY>(bio ? PEM_read_bio_PrivateKey(bio.get(), nullptr, no_passphrase, nullptr) : nullptr);
}

//署名の中でハッシュまで決まっている鍵 (Ed25519 など) は、ハッシュを渡すと失敗する
const EVP_MD* digest_for(EVP_PKEY* key) {
	std::array<char, 64> name{};
	const bool fixed = EVP_PKEY_get_default_digest_name(key, name.data(), name.size()) == 2;
	return fixed && std::string_view(name.data()) == "UNDEF" ? nullptr : EVP_sha256();
}

bool fill(X509* certificate, EVP_PKEY* key, const std::string& common_name) {
	X509_NAME* const name = X509_get_subject_name(certificate);
	std::basic_string<unsigned char> text(common_name.begin(), common_name.end());
	return X509_set_version(certificate, X509_VERSION_3) == 1 && ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1) == 1 &&
		X509_gmtime_adj(X509_getm_notBefore(certificate), kNotBefore) != nullptr &&
		X509_gmtime_adj(X509_getm_notAfter(certificate), kNotAfter) != nullptr && X509_set_pubkey(certificate, key) == 1 &&
		X509_NAME_add_entry_by_NID(name, NID_commonName, MBSTRING_UTF8, text.data(), shared::narrow<int>(text.size()), -1, 0) == 1 &&
		X509_set_issuer_name(certificate, name) == 1 && X509_sign(certificate, key, digest_for(key)) > 0;
}

} // namespace

std::optional<celeritas::Identity> make_identity(const std::string& private_key_pem, const std::string& common_name) {
	const auto key = read_key(private_key_pem);
	const Owned<X509> certificate(X509_new());
	const Owned<BIO> out(BIO_new(BIO_s_mem()));
	const bool made = key && certificate && out && fill(certificate.get(), key.get(), common_name) &&
		PEM_write_bio_X509(out.get(), certificate.get()) == 1;
	ERR_clear_error();
	if (!made) return std::nullopt;
	char* data = nullptr;
	const long size = BIO_get_mem_data(out.get(), &data);
	if (size <= 0) return std::nullopt;
	return celeritas::Identity{.certificate_pem = std::string(data, static_cast<std::size_t>(size)), .private_key_pem = private_key_pem};
}

} // namespace concordia::chain
