// Domain: ana-engine
// 1 つの相手への、張ったままの接続 (発信側)。要求を出したときに張り、切れたら次の要求で張り直す (世代が変わる)。
//   - 応答は、その接続で待っている requestId とだけ対応付ける。待ち上限の後に来た応答は捨て、その ID は使い回さない
//   - 相手は登録した公開鍵に一致するものだけ (tls_setup.hpp)
//   - 要求を出し直さない。再送の判断は呼び出し側 (操作の状態契約) が持つ
// Thread-safety: thread-safe。call は待つので、同時に複数の糸から呼んでよい。
#pragma once
#include "ana/wire/frame.hpp"
#include "ana/wire/registry.hpp"
#include "ana/wire/tls_setup.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <set>
#include <string>

namespace concordia::ana::wire {

struct TlsClientOptions {
	std::string host;
	std::uint16_t port = 0;
	TlsIdentity identity;
	std::set<std::string> peer_keys;	//相手の公開鍵の指紋 (certificate_key)。交代の間だけ 2 つ
	Registry registry;	//alpn と max_frame_bytes を使う
	std::size_t max_in_flight = 64;
	std::chrono::milliseconds connect_timeout{5000};
	std::chrono::milliseconds ping_interval{30000};
	std::chrono::milliseconds pong_timeout{10000};
};

class TlsClient {
	struct Impl;

public:
	//Impl は外から作れないので、create だけが使う
	explicit TlsClient(std::unique_ptr<Impl> impl);
	struct Answer {
		Frame frame;	//response か error
		std::uint64_t generation = 0;
	};
	static Checked<std::unique_ptr<TlsClient>> create(TlsClientOptions options);
	~TlsClient();
	TlsClient(const TlsClient&) = delete;
	TlsClient& operator=(const TlsClient&) = delete;

	//request は encode_request の結果。wait は接続の時間を含む。
	//失敗は「応答を受け取れなかった」理由 (表示用)。相手に届いたかどうかは分からない
	std::expected<Answer, std::string> call(std::string request, std::chrono::milliseconds wait);
	//配置に合わない応答を受け取った接続を切る。世代が進んでいれば何もしない
	void drop(std::uint64_t generation);
	//待っている呼び出しを全部失敗にして止める。重ねて呼んでよい
	void stop();

private:
	std::unique_ptr<Impl> impl_;
};

} // namespace concordia::ana::wire
