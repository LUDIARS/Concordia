// Domain: federation-join
// @spec 拠点からの接続の申請 / 2. 口
// まだ登録の無い拠点の申請を受ける、専用の口。待つのは 127.0.0.1 だけで、TLS は前に置く入り口が終わらせる。
//   POST /federation/join          申請する
//   POST /federation/join/status   自分の申請の様子を聞く。withdraw を付ければ、その申請をやめる
//   POST /federation/join/claim    認められた申請の資格を、1 度だけ受け取る
// 画面・管理・拠点の一覧・タスク・Nexus の報告の道は、ここからは出さない。ほかは 404。
// 確かめる順: Host と Origin → 外の相手の番地 → 道と方法と大きさ → 鍵 → 申請の状態。鍵が合わない物と無い物は、同じ答え (404)。
// 大きさ・時間切れ・回数の上限は、前に何を置いても、ここが自分で持つ。回数は、外の相手 (federation/entrance.hpp) ごとに数える。
// 記録には、申請の番号と拠点の名前だけを書く。鍵・本文・資格・相手の番地は書かない。
// Thread-safety: thread-safe。渡した物は stop まで生かす
#pragma once
#include "federation/entrance.hpp"
#include "federation_join/book.hpp"
#include "worker_gate/wire.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace concordia::federation_join {

inline constexpr const char* kContract = "cc-federation-join/1";
inline constexpr std::size_t kMaxJoinBody = std::size_t{4} * 1024;

class Gate {
public:
	struct Options {
		worker_gate::GateUrl url;	//公開の URL。この Host の要求だけを受ける
		std::uint16_t port = 0;
		std::string screen_url;	//人が認める画面。申請した側が、持ち主に見せる
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string& site_id)> disconnect;	//資格を入れ替えた拠点の、前の接続を切る
		std::function<void(const std::string&)> log;
	};
	Gate(Options options, Book& book) : options_(std::move(options)), book_(book) {}
	~Gate();
	Gate(const Gate&) = delete;
	Gate& operator=(const Gate&) = delete;

	std::uint16_t start();	//開いた port。開けなければ throw する
	void stop();
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request);

private:
	//受けてよければ 0、だめなら待つ時間
	std::int64_t wait_to_apply(const std::string& caller);
	lapilli::http::ServerResponse unknown(const std::string& caller);
	lapilli::http::ServerResponse apply(const lapilli::Json& body, const std::string& caller);
	lapilli::http::ServerResponse status(const lapilli::Json& body, const std::string& caller);
	lapilli::http::ServerResponse claim(const lapilli::Json& body, const std::string& caller);
	void say(const std::string& line) const;

	Options options_;
	Book& book_;
	std::mutex mutex_;	//下の 5 つ
	federation::CallerLimits applies_{6, 0.1, 1};	//全員で
	federation::CallerLimits applies_by_caller_{3, 0.05};
	federation::CallerLimits strangers_{30, 1};	//鍵の合わない要求。正しい鍵の要求は、ここでは数えない
	federation::CallerLimits asks_{5, 0.5, 200};	//申請 1 つごと
	std::map<std::string, std::vector<std::string>, std::less<>> open_by_caller_;	//答えを待っている申請の番号。メモリだけ
	std::unique_ptr<lapilli::http::Server> server_;	//最後に作り、最初に止める
};

} // namespace concordia::federation_join
