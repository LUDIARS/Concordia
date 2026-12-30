// Domain: ana-engine
#include "ana/wire/tls_setup.hpp"

#include "shared/narrow.hpp"

#include <lapilli/crypto.hpp>

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <algorithm>
#include <limits>

namespace concordia::ana::wire {

namespace {

struct Free {
	void operator()(BIO* p) const noexcept { BIO_free(p); }
	void operator()(X509* p) const noexcept { X509_free(p); }
	void operator()(EVP_PKEY* p) const noexcept { EVP_PKEY_free(p); }
	void operator()(unsigned char* p) const noexcept { OPENSSL_free(p); }
};
template <class T>
using Owned = std::unique_ptr<T, Free>;

Owned<BIO> memory(const std::string& text) {
	if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return nullptr;
	return Owned<BIO>(BIO_new_mem_buf(text.data(), shared::narrow<int>(text.size())));
}

//鍵に合言葉があっても端末に聞きに行かない
int no_passphrase(char*, int, int, void*) { return -1; }

Owned<X509> read_certificate(const std::string& pem) {
	const auto bio = memory(pem);
	Owned<X509> out(bio ? PEM_read_bio_X509(bio.get(), nullptr, no_passphrase, nullptr) : nullptr);
	ERR_clear_error();
	return out;
}

std::string key_of(const X509* certificate) {
	unsigned char* raw = nullptr;
	const int size = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(certificate), &raw);
	const Owned<unsigned char> bytes(raw);
	if (size <= 0) return {};
	return lapilli::crypto::sha256_hex(std::string(bytes.get(), bytes.get() + size));
}

bool same_byte(char a, unsigned char b) { return static_cast<unsigned char>(a) == b; }

bool accepts(const TlsPeers& peers, const ssl_st* ssl, const X509* certificate) {
	if (ssl == nullptr || certificate == nullptr) return false;
	const unsigned char* name = nullptr;
	unsigned int size = 0;
	SSL_get0_alpn_selected(ssl, &name, &size);
	if (!std::equal(peers.alpn.begin(), peers.alpn.end(), name, name + size, same_byte)) return false;
	if (X509_cmp_current_time(X509_get0_notBefore(certificate)) >= 0 || X509_cmp_current_time(X509_get0_notAfter(certificate)) <= 0) return false;
	return peers.keys.contains(key_of(certificate));
}

//OpenSSL の証明書検証を丸ごと置き換える。ALPN を示さない相手には選択のコールバックが呼ばれないので、ここで併せて見る
int verify_peer(X509_STORE_CTX* store, void* arg) noexcept {
	try {
		const auto* ssl = static_cast<const SSL*>(X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
		if (accepts(*static_cast<const TlsPeers*>(arg), ssl, X509_STORE_CTX_get0_cert(store))) return 1;
	} catch (...) {
		//計算できなければ通さない
	}
	X509_STORE_CTX_set_error(store, X509_V_ERR_CERT_REJECTED);
	return 0;
}

int choose_alpn(SSL*, const unsigned char** out, unsigned char* out_size, const unsigned char* in, unsigned int in_size, void* arg) noexcept {
	const auto& wanted = static_cast<const TlsPeers*>(arg)->alpn;
	for (unsigned int at = 0; at < in_size && in[at] <= in_size - at - 1; at += 1u + in[at]) {
		if (!std::equal(wanted.begin(), wanted.end(), in + at + 1, in + at + 1 + in[at], same_byte)) continue;
		*out = in + at + 1;
		*out_size = in[at];
		return SSL_TLSEXT_ERR_OK;
	}
	return SSL_TLSEXT_ERR_ALERT_FATAL;
}

std::unexpected<ContractError> failure(const char* path, const char* message) {
	ERR_clear_error();
	return std::unexpected(ContractError{path, message});
}

Checked<SslContextPtr> make_context(const SSL_METHOD* method, const TlsIdentity& identity, const TlsPeers& peers) {
	if (peers.alpn.empty() || peers.alpn.size() > 255) return failure("alpn", "1〜255 bytes");
	if (peers.keys.empty()) return failure("peers", "登録した相手の公開鍵が無い");
	if (!std::ranges::all_of(peers.keys, is_hash)) return failure("peers", "公開鍵の指紋は SHA-256 の小文字 hex");
	SslContextPtr context(SSL_CTX_new(method));
	if (!context) return failure("tls", "TLS を用意できない");
	SSL_CTX* const ctx = context.get();
	if (SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION) != 1 || SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION) != 1) {
		return failure("tls", "TLS 1.3 に固定できない");
	}
	//再開した接続では相手の証明書を確かめ直さないので、チケットも session の使い回しも持たない
	SSL_CTX_set_options(ctx, SSL_OP_NO_TICKET | SSL_OP_NO_COMPRESSION);
	SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
	if (SSL_CTX_set_num_tickets(ctx, 0) != 1 || SSL_CTX_set_max_early_data(ctx, 0) != 1 || SSL_CTX_set_recv_max_early_data(ctx, 0) != 1) {
		return failure("tls", "early data を止められない");
	}

	const auto certificate = read_certificate(identity.certificate_pem);
	if (!certificate) return failure("identity.certificate", "証明書を読めない");
	const auto bio = memory(identity.private_key_pem);
	const Owned<EVP_PKEY> key(bio ? PEM_read_bio_PrivateKey(bio.get(), nullptr, no_passphrase, nullptr) : nullptr);
	if (!key) return failure("identity.private_key", "秘密鍵を読めない");
	if (SSL_CTX_use_certificate(ctx, certificate.get()) != 1 || SSL_CTX_use_PrivateKey(ctx, key.get()) != 1 || SSL_CTX_check_private_key(ctx) != 1) {
		return failure("identity", "証明書と秘密鍵が対でない");
	}

	SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
	SSL_CTX_set_cert_verify_callback(ctx, verify_peer, const_cast<TlsPeers*>(&peers));
	return context;
}

} // namespace

void SslContextFree::operator()(ssl_ctx_st* context) const noexcept { SSL_CTX_free(context); }

Checked<SslContextPtr> make_client_context(const TlsIdentity& identity, const TlsPeers& peers) {
	auto context = make_context(TLS_client_method(), identity, peers);
	if (!context) return context;
	//ALPN の名前は 1〜255 バイト (RFC 7301)
	if (peers.alpn.empty() || peers.alpn.size() > std::numeric_limits<unsigned char>::max()) return failure("alpn", "名前の長さが合わない");
	std::basic_string<unsigned char> list(1, static_cast<unsigned char>(peers.alpn.size()));
	list.append(peers.alpn.begin(), peers.alpn.end());
	//この関数だけ成功が 0
	if (SSL_CTX_set_alpn_protos(context->get(), list.data(), shared::narrow<unsigned int>(list.size())) != 0) return failure("alpn", "設定できない");
	return context;
}

Checked<SslContextPtr> make_server_context(const TlsIdentity& identity, const TlsPeers& peers) {
	auto context = make_context(TLS_server_method(), identity, peers);
	if (context) SSL_CTX_set_alpn_select_cb(context->get(), choose_alpn, const_cast<TlsPeers*>(&peers));
	return context;
}

Checked<std::string> certificate_key(const std::string& certificate_pem) {
	const auto certificate = read_certificate(certificate_pem);
	auto key = certificate ? key_of(certificate.get()) : std::string();
	if (key.empty()) return failure("certificate", "証明書を読めない");
	return key;
}

std::string peer_key(const ssl_st* ssl) {
	const Owned<X509> certificate(SSL_get1_peer_certificate(ssl));
	return certificate ? key_of(certificate.get()) : std::string();
}

} // namespace concordia::ana::wire
