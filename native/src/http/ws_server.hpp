// Domain: http-interface
// Lictor の生存確認は既存の HTTP listener だけで扱う。
#pragma once
#include <atomic>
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
	//upgrade を許すか (公開ホストの SSO 判定)。未設定時は拒否。
	//I/O の糸で呼ぶので、公開側の判定で待つ構成ではその間だけ他の接続が遅れる
	std::function<bool(const lapilli::http::ServerRequest& request)> authorize_upgrade;
	std::function<void(const std::string& message)> log;
	//epoch 秒。空なら今の時刻
	std::function<std::int64_t()> now_sec;
};


lapilli::http::Handler with_session_ws(lapilli::http::Handler next, WsServerDeps deps,
	std::shared_ptr<std::atomic_size_t> count = std::make_shared<std::atomic_size_t>(0));
} // namespace concordia::http
