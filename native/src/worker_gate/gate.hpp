// Domain: worker-gate
// 管制の側: 公開の 443 から来るワーカーを受ける、専用の口 (spec/feature/worker-gate.md)。
// 開くのは同じ機械の中の番地だけで、TLS は前に置く入り口 (CloudFront など) が終わらせる。入り口の種類は知らない。
//   GET  /worker/ws         WSS。開く時に 1 度トークンを確かめ、後は要求と答えを 1 つずつ
//   POST /worker/call       WSS が通らない間の、要求 1 つずつの道。毎回トークンを確かめる。溜めて待たない
// 画面・管理・台帳の一覧は、ここからは出さない。ほかの道は 404。
// 確かめる順: Host と Origin → トークン → 名前 → 回数 → 形 → 任せた拠点と台帳の決まり (chain::RunRelayService)。
// トークンが使えない理由は分けない (401)。記録には、本文・トークン・資格を書かない。
// Thread-safety: thread-safe。渡した物は stop まで生かす
#pragma once
#include "chain/run_relay_service.hpp"
#include "worker_gate/tokens.hpp"
#include "worker_gate/wire.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace concordia::worker_gate {

class Gate {
public:
	struct Options {
		GateUrl url;	//公開の URL。この Host の要求だけを受ける
		std::uint16_t port = 0;
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	Gate(Options options, Tokens& tokens, chain::RunRelayService& relay) : options_(std::move(options)), tokens_(tokens), relay_(relay) {}
	~Gate();
	Gate(const Gate&) = delete;
	Gate& operator=(const Gate&) = delete;

	//開いた port。開けなければ throw する
	std::uint16_t start();
	void stop();
	//トークンを出した・取り消した後に呼ぶ。もう使えないトークンで開いた接続を切る
	void recheck();
	//画面に見せる一覧。Tokens::view に、つながっているか・最後に届いた時刻を足す
	lapilli::Json workers();

private:
	//機械ごとの回数の控え
	struct Traffic {
		double left = 0;
		std::int64_t filled_at = 0;
		std::int64_t seen_at = 0;
	};
	struct Line {
		std::uint64_t number = 0;
		std::string token_id;
		lapilli::http::WebSocket socket;
	};

	void handle(lapilli::http::ServerRequest&& request, const lapilli::http::Responder& responder);
	void open_socket(const Tokens::Holder& holder, const lapilli::http::Responder& responder);
	std::string answer(const std::string& worker, std::string_view text);
	[[nodiscard]] lapilli::Json serve(const std::string& worker, const lapilli::Json& ask);
	//回数の上限。受けてよければ 0、だめなら待つ時間
	std::int64_t throttled(const std::string& worker);
	void say(const std::string& line) const;

	Options options_;
	Tokens& tokens_;
	chain::RunRelayService& relay_;
	std::mutex mutex_;
	std::map<std::string, Traffic, std::less<>> traffic_;
	std::map<std::string, Line, std::less<>> lines_;
	std::uint64_t next_line_ = 1;
	std::unique_ptr<lapilli::http::Server> server_;	//最後に作り、最初に止める
};

} // namespace concordia::worker_gate
