// Domain: http-interface
// @spec Cernere への自動接続 / 入口
// 自動接続のときの、公開側の入口。名前の確かめ (http/local_names) のすぐ内側に置く。
//  - ログインの 2 つの口 (/auth/cernere/login・callback) に答える。
//  - つながるまでは、公開側のほかの要求をすべて断る (署名や専用の鍵で答える口も開けない)。
//    人がページを開いたときだけ、ログインへ送る。
//  - 公開側でない要求 (loopback / Tailscale) には関わらない。
// Thread-safety: thread-safe。Cernere を待つ仕事は自分の列で行う。
#pragma once
#include "http/slow_lane.hpp"
#include "web_sso/cernere_link.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace concordia::http {

class LoginDoor {
public:
	struct Options {
		std::function<std::int64_t()> now;	//秒
		std::function<void(const std::string&)> log;
	};
	//link は LoginDoor より長く生きること
	LoginDoor(web_sso::CernereLink& link, Options options);

	lapilli::http::Handler wrap(lapilli::http::Handler next);
	//答えている途中の仕事を終わらせる
	void stop() { lane_.stop(); }

	//ログインの 2 つの口への答え (wrap が自分の列から呼ぶ)
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request);

private:
	//同じ相手と全体の、1 分あたりの回数。超えていれば true
	bool too_many(const lapilli::http::ServerRequest& request);
	lapilli::http::ServerResponse begin(const lapilli::http::ServerRequest& request);
	lapilli::http::ServerResponse finish(const lapilli::http::ServerRequest& request);

	web_sso::CernereLink& link_;
	Options options_;
	SlowLane lane_;
	std::mutex mutex_;
	std::map<std::string, int> counts_;
	int total_ = 0;
	std::int64_t window_ = 0;
};

//公開側の要求を、まだログインしていないとして断る。人がページを開いたのなら、ログインへ送る
lapilli::http::ServerResponse send_to_login(const lapilli::http::ServerRequest& request, const std::string& public_host, const std::string& reason);

} // namespace concordia::http
