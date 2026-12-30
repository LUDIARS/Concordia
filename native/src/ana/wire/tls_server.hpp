// Domain: ana-engine
// サービスから要求を受ける口 (Cc では提供者の ReportEvent)。操作ごとのハンドラを持つ。
// 1 つの要求を次の順に見て、最初に当たった理由だけを返す。資格が通るまで params を CBOR として読まない。
//   配置 → 操作 → 契約版 → serviceAuth の有無 → 混雑 → 資格の検証 (毎回) → CBOR → ハンドラ
// 1 つの要求には response か error を一つだけ返す。番号が割り当てられていないエラーは返せないので、接続を切る。
// Thread-safety: thread-safe。検証器・ハンドラは働き手の複数の糸から、log はそれと io の糸から呼ばれる。
#pragma once
#include "ana/services/provider.hpp"
#include "ana/wire/registry.hpp"
#include "ana/wire/tls_setup.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace concordia::ana::wire {

//検証した呼び出し元
struct VerifiedCaller {
	std::string service;	//サービスの code
	std::optional<std::string> subject;	//本人の安定 ID。人のいない要求では空
};
struct Credentials {
	Operation operation = Operation::report_event;
	std::string connected_service;	//TLS の鍵から分かった接続の相手
	std::string service_auth;
	std::string subject_auth;	//空なら人のいない要求
};
//検証できない・確かめられないなら空。値を記録しない
using Verifier = std::function<std::optional<VerifiedCaller>(const Credentials& credentials)>;
//params は map。拒むときは CallFailure の code・retryable・message・trace を使う (kind は見ない)
using Handler = std::function<CallResult<Json>(const VerifiedCaller& caller, const Json& params)>;

struct TlsServerOptions {
	std::string address;	//待ち受ける IP
	std::uint16_t port = 0;	//0 なら空いている port
	TlsIdentity identity;
	std::map<std::string, std::string> peers;	//公開鍵の指紋 (certificate_key) → サービスの code
	Registry registry;
	std::size_t max_connections = 32;
	std::size_t max_in_flight = 16;	//1 接続あたり
	std::size_t workers = 4;
	std::chrono::milliseconds handshake_timeout{5000};
	std::chrono::milliseconds ping_interval{30000};
	std::chrono::milliseconds pong_timeout{10000};
	//検証とハンドラを待つ上限。超えたら UNAVAILABLE (retryable) を返し、後から出た結果は返さない (処理は止めない)
	std::chrono::milliseconds answer_timeout{30000};
	std::function<void(const std::string&)> log;	//資格・params は渡さない
};

class TlsServer {
	struct Impl;

public:
	//Impl は外から作れないので、start だけが使う
	explicit TlsServer(std::unique_ptr<Impl> impl);
	static Checked<std::unique_ptr<TlsServer>> start(TlsServerOptions options, Verifier verify, std::map<Operation, Handler> handlers);
	~TlsServer();
	TlsServer(const TlsServer&) = delete;
	TlsServer& operator=(const TlsServer&) = delete;

	[[nodiscard]] std::uint16_t port() const;
	//接続を閉じ、動いているハンドラが終わるのを待つ。重ねて呼んでよい。ハンドラの中からは呼ばない
	void stop();

private:
	std::unique_ptr<Impl> impl_;
};

//ReportEvent の params を読んで渡すハンドラ。contract_version は Registry の値
Handler report_event_handler(std::uint16_t contract_version, std::function<CallResult<ReportEventReply>(const VerifiedCaller&, const ReportEventRequest&)> handle);

} // namespace concordia::ana::wire
