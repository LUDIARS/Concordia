// Hub の待ち受け (TS 版 adapters/portus-server.ts、計画の決定 67)。loopback だけで待ち、外へは Cloudflare Tunnel が出す。
//   - GET /health
//   - WebSocket /v1/glab-unity/ws (1 フレーム 64 KiB まで。30 秒ごとに ping、1 分音沙汰が無ければ切る)
//   - POST /v1/glab-unity/melpomene/reports (gzip も可、広げて 5 MiB まで)
// 送受信は自分の糸 1 本、要求の仕事は別の糸の組で行う。認証が済むまでは 1 フレームずつ、済めば 1 接続 8 件まで並べて動かす。
// Thread-safety: start と stop は 1 本の糸から呼ぶ。Deps は仕事の糸から同時に呼ばれる
#pragma once
#include "unity_hub/session.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::unity_hub {

inline constexpr std::string_view kSocketPath = "/v1/glab-unity/ws";
inline constexpr std::string_view kReportPath = "/v1/glab-unity/melpomene/reports";

struct ServerOptions {
	std::string host = "127.0.0.1";
	std::uint16_t port = 0;	//0 なら空いているポート (テスト用)
	std::chrono::milliseconds auth_timeout = kAuthTimeout;
	std::chrono::milliseconds idle_timeout{60000};
};

struct ServerDeps {
	std::function<Json()> health;
	std::function<std::shared_ptr<Session>(Session::Socket socket, Origin origin, std::optional<std::string> authorization)> open;
	std::function<HttpAnswer(const Origin& origin, const std::optional<std::string>& authorization, const std::string& body)> report;
	std::function<void(const std::string&)> warn;
};

class HubServer {
public:
	HubServer(ServerOptions options, ServerDeps deps);
	~HubServer();
	HubServer(const HubServer&) = delete;
	HubServer& operator=(const HubServer&) = delete;

	std::uint16_t start();	//開いたポート。開けなければ std::runtime_error
	void stop();	//つながりに 1001 を送り、動いている仕事を待つ

	struct Impl;	//中身は server.cpp だけが知る

private:
	std::unique_ptr<Impl> impl_;
};

//gzip を広げる。壊れていれば nullopt、limit を超えたら HubError (invalid_request)
std::optional<std::string> gunzip(std::string_view packed, std::size_t limit);

} // namespace concordia::unity_hub
