// Domain: runtime-orchestration
// 常駐の接続 (Discord の Gateway・Slack の Socket Mode) の開始・停止・繋ぎ直し (TS 版 src/bootstrap/core.ts の
// start / stop / restart{Discord,Slack}BotManaged の写し。計画の決定 53)。結果の status の言葉は TS 版と同じ。
// Thread-safety: 全ての操作を mutex で直列にする。open は繋ぎ始めた接続を返し、返した物を捨てると閉じる
// (捨てるのは操作を呼んだ糸なので、接続の糸の中から呼ばない)。
#pragma once
#include <lapilli/json.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::app {

struct BotActionResult {
	bool ok = true;
	std::string status;
	std::optional<std::string> error;
	[[nodiscard]] lapilli::Json json() const;
};

class BotSwitch {
public:
	using Connection = std::shared_ptr<void>;
	using Open = std::function<Connection()>;

	//open が無ければ「この構成では使わない」(start は disabled)
	explicit BotSwitch(Open open = {});

	BotActionResult start();
	BotActionResult stop();
	BotActionResult restart();
	//{ running, embedded_enabled, last_status, last_error }
	[[nodiscard]] lapilli::Json status() const;
	[[nodiscard]] bool available() const { return static_cast<bool>(open_); }

private:
	BotActionResult start_locked();
	BotActionResult stop_locked();
	BotActionResult remember(BotActionResult result);
	const Open open_;
	mutable std::mutex mutex_;
	Connection connection_;
	std::string last_status_ = "not_started";
	std::optional<std::string> last_error_;
};

} // namespace concordia::app
