// Domain: service-hub
// 各サービスの GET /v1/hub/status を読む (hub-status §5)。
//  - pull が正本: 既定 60 秒ごと、待つ上限 5 秒
//  - POST /v1/hub/notify は合図だけ: request_refresh で、そのサービスを早めに読み直す
//  - 読み取りの口 (StatusFetcher) は差し替えられる。テストでは作り物を渡す
#pragma once
#include "hub/hub_board.hpp"
#include "hub/hub_config.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

namespace concordia::hub {

struct FetchOutcome {
	//200 の本体。nullopt は届かない
	std::optional<std::string> body;
	std::string error;
};

class StatusFetcher {
public:
	virtual ~StatusFetcher() = default;
	virtual FetchOutcome fetch(const std::string& url, const std::optional<std::string>& token, std::int64_t timeout_ms) = 0;
};

//lapilli::http::fetch で読む。リダイレクトは失敗として扱い、本体は 64 KiB まで
class HttpStatusFetcher final : public StatusFetcher {
public:
	FetchOutcome fetch(const std::string& url, const std::optional<std::string>& token, std::int64_t timeout_ms) override;
};

//取得の結果を、型の検査を通した ReadOutcome にする (純関数)
ReadOutcome to_read_outcome(const FetchOutcome& fetched);

using Clock = std::function<std::int64_t()>;

//Thread-safety: thread-safe (request_refresh はどの糸からでも呼べる)。例外は start と stop で、持ち主の 1 本の糸から呼ぶ。再入: 鍵の中で clock を呼ぶので、clock から呼び返さない。読み取りの中から stop を呼ばない (自分の糸を待つ)
class HubReader {
public:
	HubReader(HubConfig config, StatusFetcher& fetcher, HubBoard& board, Clock clock);
	~HubReader();
	HubReader(const HubReader&) = delete;
	HubReader& operator=(const HubReader&) = delete;

	//1 サービスを今読む
	void poll_service(const std::string& code);
	//全部を今読む
	void poll_all();

	//合図を受けたサービスを、次の機会に読み直す (中身は使わない)
	void request_refresh(const std::string& code);

	//後ろのスレッドで読み続ける / 止める
	void start();
	void stop();

private:
	void loop();

	HubConfig config_;
	StatusFetcher& fetcher_;
	HubBoard& board_;
	Clock clock_;
	std::mutex mutex_;
	std::condition_variable wake_;
	std::set<std::string> pending_;
	bool stopping_ = false;
	std::thread thread_;
};

} // namespace concordia::hub
