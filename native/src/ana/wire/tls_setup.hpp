// Domain: ana-engine
// 両端の TLS の設定。TLS 1.3 だけ・相互認証・専用 ALPN・early data と再開なし。
// 相手は、登録した公開鍵 (証明書の SPKI の SHA-256) に一致し、有効期間内の証明書を示したものだけを通す。検証を切る口は無い。
#pragma once
#include "ana/contract/primitives.hpp"

#include <memory>
#include <set>
#include <string>

struct ssl_ctx_st;
struct ssl_st;

namespace concordia::ana::wire {

//自分の証明書と秘密鍵 (PEM)。値はログにも失敗の理由にも出さない
struct TlsIdentity {
	std::string certificate_pem;
	std::string private_key_pem;
};

//受け入れる相手
struct TlsPeers {
	std::string alpn;
	std::set<std::string> keys;	//SPKI の SHA-256 (小文字 hex)
};

struct SslContextFree {
	void operator()(ssl_ctx_st* context) const noexcept;
};
using SslContextPtr = std::unique_ptr<ssl_ctx_st, SslContextFree>;

//peers は借用。作った接続がすべて閉じるまで呼び出し側が持つ
Checked<SslContextPtr> make_client_context(const TlsIdentity& identity, const TlsPeers& peers);
Checked<SslContextPtr> make_server_context(const TlsIdentity& identity, const TlsPeers& peers);

//証明書の公開鍵の指紋。登録に使う
Checked<std::string> certificate_key(const std::string& certificate_pem);
//handshake を終えた相手の公開鍵の指紋。無ければ空
std::string peer_key(const ssl_st* ssl);

} // namespace concordia::ana::wire
