// Domain: custom-frontend
// @spec カスタマイズドフロントエンド / 3. つなぎ方・5. API と通信・6. 認証と権限
// 個人の画面を受ける専用の口。開くのは同じ機械の中の番地だけで、TLS は前に置く入り口が終わらせる。
//   POST /front/v1/{connect|sync|act|close}・GET /front/v1/{meta|live}   site (ブラウザから) と relay (サーバ側から)
//   POST /mcp                                                            Artifact (claude.ai のコネクタから)。道具は上の 4 つと同じ
//   GET /.well-known/oauth-{authorization-server|protected-resource[/mcp]}・POST /oauth/{token|revoke}   資格の受け渡し
// 画面・管理・ワーカー・連合の道は、ここからは出さない。ほかは 404。Cookie は読まない。
// 確かめる順: Host → 発信元 → 資格 → Service (登録・承認・接続・回数・許可)。
// Thread-safety: thread-safe。渡した物は stop まで生かす
#pragma once
#include "custom_frontend/service.hpp"
#include "http/slow_lane.hpp"
#include "interfaces/mcp_rpc.hpp"
#include "shared/periodic.hpp"
#include "worker_gate/wire.hpp"

#include <lapilli/http/server.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace concordia::custom_frontend {

class Gate {
public:
	struct Options {
		worker_gate::GateUrl url;
		std::uint16_t port = 0;
		std::string authorize_url;	//許す画面 (Cc の公開ホストの /fronts/authorize)
		std::chrono::milliseconds push_every{5'000};
		std::function<std::int64_t()> now_ms;
		std::function<void(const std::string&)> log;
	};
	Gate(Options options, Book& book, Service& service);
	~Gate();
	Gate(const Gate&) = delete;
	Gate& operator=(const Gate&) = delete;

	std::uint16_t start();	//開いた port。開けなければ throw する
	void stop();
	//切断・取り消し・停止の後に呼ぶ。もう使えない接続の知らせを切る
	void recheck();
	//知らせを受けている接続の ID
	std::set<std::string> live();

private:
	struct Line {
		lapilli::http::WebSocket socket;
		std::string origin;
		std::int64_t opened_at = 0;
		std::atomic<bool> busy = false;	//作業の列に 1 つだけ積む。下の 2 つは、これを立てた者だけが触る
		std::int64_t touched_at = 0;
		std::optional<Watch> watch;
		//元の口を読んでいる間は持たない。切断の確かめと管理者の画面を待たせないため
		std::mutex mutex;	//下の 3 つ
		std::string app;
		std::string pass;
		std::string connection;	//始まっていなければ空
	};

	void handle(lapilli::http::ServerRequest&& request, const lapilli::http::Responder& responder);
	lapilli::http::ServerResponse answer(const lapilli::http::ServerRequest& request, const std::string& origin);
	lapilli::http::ServerResponse front(const lapilli::http::ServerRequest& request, const std::string& origin, const std::string& verb);
	lapilli::http::ServerResponse mcp(const lapilli::http::ServerRequest& request);
	lapilli::http::ServerResponse token(const lapilli::http::ServerRequest& request);
	lapilli::http::ServerResponse revoke(const lapilli::http::ServerRequest& request);
	std::optional<Pass> pass_of(const lapilli::http::ServerRequest& request);
	Answer perform(const std::string& verb, const Caller& caller, const Json& body);

	void open_line(const std::string& origin, const lapilli::http::Responder& responder);
	void begin(const std::shared_ptr<Line>& line, const std::string& message);
	void push(Line& line);
	bool usable(Line& line);
	void tick();

	Options options_;
	Book& book_;
	Service& service_;
	std::mutex mutex_;
	std::map<std::uint64_t, std::shared_ptr<Line>> lines_;
	std::uint64_t next_line_ = 1;
	shared::Periodic ticker_;
	std::unique_ptr<http::SlowLane> lane_;
	std::unique_ptr<lapilli::http::Server> server_;	//最後に作り、最初に止める
};

} // namespace concordia::custom_frontend
