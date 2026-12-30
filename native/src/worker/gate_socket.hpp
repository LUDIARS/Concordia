// Domain: execution-worker
// 管制の公開の口への WebSocket 1 本。外へ開くだけで、待ち受けない。
// 途中の入り口に黙って切られないよう、25 秒ごとに確かめ、50 秒何も届かなければ切れたとみなす。
// Thread-safety: thread-safe。on_message と on_closed は自分の糸から呼ぶ。そこから捨てない
#pragma once
#include "worker_gate/wire.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace concordia::worker {

class GateSocket {
public:
	struct Events {
		std::function<void(std::string&&)> on_message;
		std::function<void()> on_closed;	//開いた後に切れたとき、1 度だけ
	};
	//開くまで待つ。開けなければ空。token は開く要求の見出しで送る
	static std::unique_ptr<GateSocket> open(const worker_gate::GateUrl& control, const std::string& worker, const std::string& token, std::chrono::milliseconds within, Events events);
	~GateSocket();
	GateSocket(const GateSocket&) = delete;
	GateSocket& operator=(const GateSocket&) = delete;

	//もう切れていれば false (送っていない)
	bool send(std::string text);
	[[nodiscard]] bool is_open() const;

	struct Impl;
	explicit GateSocket(std::unique_ptr<Impl> impl);

private:
	std::unique_ptr<Impl> impl_;
};

} // namespace concordia::worker
