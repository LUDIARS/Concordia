// Domain: runtime-orchestration
// Discord の配達の点検の組み立てと寿命 (TS 版 stall-monitor.ts と bot.ts のつなぎ。計画の P9-16)。
// 1 分ごとに台帳とチャンネルごとの送信の成否を見て、滞りを 1 通にまとめて報告チャンネルへ知らせる。
// 読む口は旗によらず動く。知らせは CONCORDIA_RELAY_HEALTH=1 のときだけ。送り直し・修復はしない。
// Thread-safety: thread-safe (start・stop は 1 本の糸から)
#pragma once
#include "relay_health/ledgers.hpp"
#include "relay_health/send_log.hpp"
#include "shared/periodic.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace concordia::app {

struct RelayHealthDeps {
	std::shared_ptr<relay_health::SendLog> sends;
	std::unique_ptr<relay_health::Ledgers> ledgers;	//DB が無ければ無い
	std::function<bool(const std::string& text)> post;	//報告チャンネルへ。無ければ知らせない (旗が切)
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
};

class RelayHealth {
public:
	explicit RelayHealth(RelayHealthDeps deps);
	~RelayHealth() { stop(); }

	[[nodiscard]] lapilli::json::Json snapshot();
	//1 回の判定と知らせ
	struct Tick {
		std::size_t stalled = 0;
		std::size_t notified = 0;
	};
	Tick tick();

	void start() { periodic_.start(); }
	void stop() { periodic_.stop(); }

private:
	std::vector<relay_health::Surface> surfaces(std::int64_t now_sec);

	RelayHealthDeps deps_;
	relay_health::NoticeLedger notices_;
	shared::Periodic periodic_;
};

} // namespace concordia::app
