// Domain: federation
// 連合の口 (管制側の WebSocket、TS 版 src/federation/hq-listener.ts のうちタスクの配分に要る分)。
// - /v1 の HTTP とは別のポート。WebSocket の `/federation/ws` だけで、HTTP の要求には 404 を返す (/v1 へ通す道は作らない)
// - 接続元は loopback か tailnet だけ (CC-FED-T2)。allow_any_remote で外せる (TLS の前段が外から繋ぐ構成だけ)
// - 最初のフレームは hello。期限 (10 秒) 内にトークンを照合し、通れば welcome を返す。失敗が続く接続元は窓の間切る
// - 認証前のフレームは 8KB まで、認証後は 64KB まで。hello 待ちの接続は全体 64・接続元ごとに 4 まで
// - 同じ拠点の新しい接続は古い接続を置き換える (replaced)
// - 認証後はタスクのフレームを on_task_frame へ渡す。退いたフレーム (usage-report) は本文を読まず、接続ごとに 1 回だけ記録する
// - 会話のフレーム (chat-*、決定 83) は on_chat_frame へ渡す。渡し先が無ければ (旗が切)、記録もせずに捨てる
// - 拠点への配信 (event / outbox)・設定の配布・調査・発言の中継は Nexus 側の役割なので、ここには無い (計画の決定 19)
// - 公開の入り口 (PublicSide) は、開いた時だけ別のポートで受ける。公開の名前・外の相手の番地 (entrance.hpp)・見出しの資格
//   (authorization: Bearer と x-concordia-site-id) を全部見てから WebSocket にし、だめなら 403・401 を返す。hello も同じ資格であること
//   数は上の決まりと別に、外の相手ごとに数える。失敗を続ける相手だけを 429 で断り、正しい資格は、だれが失敗していても通る
// 糸: 口は自分の糸 1 本で動く。deps はその糸から呼ぶ (口の鍵は持たない)。send / disconnect はどの糸からでもよい
#pragma once
#include "federation/entrance.hpp"
#include "federation/protocol.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::federation {

//公開の入り口 (TLS は前に置く入り口が終わらせる)。127.0.0.1 だけで待つ
struct PublicSide {
	std::string host;	//この Host の要求だけを受ける
	std::uint16_t port = 0;	//0 なら空いているポート (テスト用)
	std::function<bool(const std::string& site_id, std::string_view token)> verify_token;
};

struct ListenerOptions {
	std::string host = "127.0.0.1";
	std::uint16_t port = 0;	//0 なら空いているポート (テスト用)
	bool allow_any_remote = false;
	std::string hq_version = "concordia-native";
	std::chrono::milliseconds hello_timeout{10000};
	//これだけ何も届かなければ切る。半分で ping を送る (TS 版の 25 秒ごとの ping に合わせて 50 秒)
	std::chrono::milliseconds idle_timeout{50000};
};

struct ListenerDeps {
	std::function<bool(const std::string& site_id, std::string_view token)> verify_token;
	std::function<void(const HelloFrame& hello)> on_connected;
	std::function<void(const std::string& site_id)> on_seen;
	std::function<void(const std::string& site_id, const Frame& frame)> on_task_frame;
	//会話のフレーム (Nexus → Cc の 4 種)。本文が入るので、失敗しても中身は記録しない
	std::function<void(const std::string& site_id, const Frame& frame)> on_chat_frame;
	std::function<void(const std::string& site_id)> on_detached;
	std::function<void(const std::string& message)> log;
};

class FederationListener {
public:
	FederationListener(ListenerOptions options, ListenerDeps deps);
	~FederationListener();
	FederationListener(const FederationListener&) = delete;
	FederationListener& operator=(const FederationListener&) = delete;

	//会話の渡し先を足す。start の前にだけ呼べる
	void set_chat_handler(std::function<void(const std::string& site_id, const Frame& frame)> handler);
	//公開の入り口も受ける。start の前にだけ呼べる
	void set_public_side(PublicSide side);
	//公開の入り口の実際のポート。受けていなければ 0
	std::uint16_t public_port() const;
	//待ち受けを始め、実際のポートを返す。開けなければ std::runtime_error
	std::uint16_t start();
	//拠点へフレームを送る (送る順は呼んだ順)。つながっていなければ false
	bool send(const std::string& site_id, const Frame& frame);
	//拠点の接続を管制から切る (失効のときなど)
	void disconnect(const std::string& site_id, ErrorCode code);
	std::size_t connected_count() const;
	//認証済みでつながっている拠点 ID
	std::vector<std::string> connected_sites() const;
	void stop();

	struct Impl;	//中身は listener.cpp だけが知る

private:
	std::shared_ptr<Impl> impl_;
};

} // namespace concordia::federation
