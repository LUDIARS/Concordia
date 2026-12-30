// Domain: worker-gate
// 管制の側: 公開の 443 から来るワーカーを受ける、専用の口 (spec/feature/worker-gate.md)。
// 開くのは同じ機械の中の番地だけで、TLS は前に置く入り口 (トンネル・CloudFront など) が終わらせる。入り口の種類は知らない。
//   POST /worker/call       署名した要求 1 つと、署名した答え 1 つ。溜めて待たない
//   GET  /worker/ws         WSS。中身は /worker/call と同じ包みを 1 つずつ
// 画面・管理・台帳の一覧は、ここからは出さない。ほかの道は 404。
// 確かめる順: Host と Origin → 形と大きさ → 名前と鍵が正本の一覧にあるか → 署名 → 起動の印と時刻 → 回数 → 使い回し → 任せた拠点と台帳の決まり (chain::RunRelayService)。
// 署名を確かめるまでは、理由を分けない同じ断り (401) を返す。記録には、本文・署名・資格を書かない。
// Thread-safety: thread-safe。deps の物は stop まで生かす
#pragma once
#include "chain/run_relay_service.hpp"
#include "worker_gate/assignments.hpp"
#include "worker_gate/authority.hpp"
#include "worker_gate/wire.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace concordia::worker_gate {

class Gate {
public:
	struct Options {
		GateUrl url;	//公開の URL。この Host の要求だけを受ける
		PrivateKey key;	//答えに署名する鍵
		Authority authority;
		std::uint16_t port = 0;
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	Gate(Options options, Assignments& assignments, chain::RunRelayService& relay);
	~Gate();
	Gate(const Gate&) = delete;
	Gate& operator=(const Gate&) = delete;

	//開いた port。開けなければ throw する
	std::uint16_t start();
	void stop();
	//正本の一覧が変わった後に呼ぶ。もう認められない接続を切る
	void recheck();
	//画面に見せる一覧。Assignments::view に、つなぎ先の案内・最後に見た鍵の指紋・つながっているか・最後に届いた時刻を足す
	lapilli::Json workers();

private:
	struct Reply {
		int status = 200;
		std::string body;
		std::int64_t retry_after_ms = 0;
		std::string node;	//署名を確かめた相手。確かめられなければ空
		std::string key;	//その鍵の指紋
		bool accepted = false;	//要求を受け付けた (台帳の答えの中身は問わない)
	};
	//機械ごとの、回数と使い回しの控え
	struct Traffic {
		double tokens = 0;
		std::int64_t filled_at = 0;
		std::int64_t seen_at = 0;
		std::string key;	//最後に見た鍵の指紋
		std::deque<std::pair<std::int64_t, std::string>> recent;
		std::unordered_set<std::string> ids;
	};
	struct Line {
		std::uint64_t number = 0;
		std::string key;	//開いた時の鍵の指紋
		lapilli::http::WebSocket socket;
	};

	void handle(lapilli::http::ServerRequest&& request, const lapilli::http::Responder& responder);
	void open_socket(const lapilli::http::ServerRequest& request, const lapilli::http::Responder& responder);
	//connecting なら、WSS を開く要求だけを受ける。そうでなければ、それ以外だけ
	Reply answer(std::string_view text, bool connecting);
	Reply serve(const std::string& node, const lapilli::Json& ask);
	//相手が分からない時の答え。署名しない
	static Reply unsigned_reply(int status, const char* error, std::int64_t retry_after_ms = 0);
	[[nodiscard]] Reply sealed(int status, const std::string& node, lapilli::Json body) const;
	//回数の上限と使い回し。空なら受けてよい
	std::string admit(const std::string& node, const std::string& key, const std::string& id, std::int64_t at, std::int64_t& retry_after_ms);
	void say(const std::string& line) const;

	Options options_;
	Assignments& assignments_;
	chain::RunRelayService& relay_;
	std::string epoch_;	//この起動の印
	std::mutex mutex_;
	std::map<std::string, Traffic, std::less<>> traffic_;
	std::map<std::string, Line, std::less<>> lines_;
	std::uint64_t next_line_ = 1;
	std::unique_ptr<lapilli::http::Server> server_;	//最後に作り、最初に止める
};

} // namespace concordia::worker_gate
