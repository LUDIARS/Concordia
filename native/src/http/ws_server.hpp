// HTTP と WS /ws を同じポートで受ける server (CONCORDIA_SESSIONS=1 のときだけ使う)。
//
// Lictor は生存通知の WS を HTTP と同じ host:port の GET /ws?session=<id> へ張る
// (Lictor/spec/interface/concordia-client.md)。lapilli の http server には upgrade の口が
// 無く、別ポートでは Lictor が繋げない。前段 proxy で振り分けると接続元アドレスが
// loopback に潰れて loopback 限りの口 (指令登録など) の判定が壊れる。そのため
// federation/listener と同じ Boost.Beast の部品で、HTTP の受け方 (上限・timeout・
// keep-alive・HEAD・エラー形) は lapilli の server に合わせ、/ws の upgrade だけを
// ここで引き取る。WS を使わない通常起動は今まで通り lapilli の server。
//
// /ws の約束 (TS 版 src/api/ws.ts の写し。Cc→Lictor 配送は持たない):
//   - ?session=<id> が登録済みセッションなら ws_clients を増やし、lost なら active へ戻し、
//     {v:1,type:"hello",service:"concordia",ts,session_id} を送って接続を保持する
//     (registered は付けない)
//   - セッション行が無い claim は 1008 "unknown session id"、metadata.concordia_spawn_id を
//     持つセッションで enrollment が合わなければ 1008 "invalid session enrollment"
//     (Lictor は 1008 で再接続を止める)。秘密を持たない手動セッションには要求しない
//   - session 無しは observer として hello (session_id:null) だけ送って保持する
//   - ping/pong (Beast の keep-alive ping) と受信で last_seen_at を進める。切断で
//     ws_clients を減らし last_seen_at を進める
//   - 受信フレームは捨てる (chat / inject の配送は今回対象外)
#pragma once
#include "http/slow_lane.hpp"
#include "sessions/repository.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace concordia::http {

struct WsServerDeps {
	//WS の claim 照合と ws_clients の増減先 (必須)
	sessions::SessionRepository* sessions = nullptr;
	//upgrade を許すか (公開ホストの SSO 判定)。空なら常に許す。
	//I/O の糸で呼ぶので、公開側の判定で待つ構成ではその間だけ他の接続が遅れる
	std::function<bool(const lapilli::http::ServerRequest& request)> authorize_upgrade;
	std::function<void(const std::string& message)> log;
	//epoch 秒。空なら今の時刻
	std::function<std::int64_t()> now_sec;
};

class WsHttpServer {
public:
	WsHttpServer(lapilli::http::ServerOptions options, Handler handler, WsServerDeps deps);
	~WsHttpServer();
	WsHttpServer(const WsHttpServer&) = delete;
	WsHttpServer& operator=(const WsHttpServer&) = delete;

	//bind して待ち受け、確定したポートを返す。失敗は lapilli::http::ServerError
	std::uint16_t listen();
	//SIGINT / SIGTERM で止める (run() / start() の前に呼ぶ)
	void stop_on_signals();
	//呼んだ糸で答え続ける (listen() の後)。stop() で戻る
	void run();
	//裏の糸で答える (listen() の後)
	void start();
	void stop();
	void wait();
	[[nodiscard]] std::uint16_t port() const noexcept;
	//保持中の WS 接続の数
	[[nodiscard]] std::size_t ws_connections() const noexcept;

	struct Impl;

private:
	std::shared_ptr<Impl> impl_;
};

} // namespace concordia::http
