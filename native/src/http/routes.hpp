// HTTP の口 (P1 まで)。
//   GET  /v1/health        起動確認
//   GET  /v1/hub/services  Hub の表 (見る人に合わせて owner 付きの要件を絞る)
//   POST /v1/hub/notify    サービスからの合図 { "service": "<code>" }。読み直すきっかけにだけ使う
// 人の認証 (Cernere) は P5。それまで見る人は ViewerResolver が決める (既定は誰でもない人)。
#pragma once
#include "config/mode.hpp"
#include "hub/hub_board.hpp"
#include "hub/hub_config.hpp"
#include "hub/notify_throttle.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace concordia::http {

using ViewerResolver = std::function<hub::Viewer(const lapilli::http::ServerRequest&)>;

struct RouteDeps {
	config::ModeDecision mode;
	hub::HubBoard* board = nullptr;
	hub::NotifyThrottle* throttle = nullptr;
	//合図を受けたサービスを読み直す
	std::function<void(const std::string& code)> refresh;
	std::function<std::int64_t()> clock;
	ViewerResolver viewer;
	//サービスの code → 合図に要る鍵 (hub config の tokenEnv から)。鍵のないサービスは合図を受けない
	std::map<std::string, std::string> notify_tokens;
	std::size_t hub_services = 0;
};

class Routes {
public:
	explicit Routes(RouteDeps deps);
	lapilli::http::ServerResponse handle(const lapilli::http::ServerRequest& request) const;

private:
	lapilli::http::ServerResponse notify(const lapilli::http::ServerRequest& request) const;
	RouteDeps deps_;
};

//誰でもない人 (P5 で Cernere の認証に置き換える)
hub::Viewer anonymous_viewer(const lapilli::http::ServerRequest& request);

} // namespace concordia::http
