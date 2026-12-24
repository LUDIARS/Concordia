// Domain: service-status
// Excubitor の観測 (/api/v1/federation/mesh) と拠点の登録 (/api/v1/peers) を読み、死活の表にする
// (TS 版 src/service-status/client.ts の StatusClient と serviceStatusClient)。
// 読んだ表は 15 秒覚え、その間は Excubitor を読み直さない。リダイレクトは失敗にする。
#pragma once
#include "service_status/snapshot.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::service_status {

inline constexpr std::int64_t kStatusCacheMs = 15000;

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: read と now は鍵の中で呼ぶので、そこから呼び返さない
class StatusClient {
public:
	//read は mesh に registered_peers を足した JSON を返す (失敗は例外)
	StatusClient(std::function<lapilli::Json()> read, std::function<std::int64_t()> now);
	//読めない・形が違えば例外
	StatusSnapshot get();

private:
	std::function<lapilli::Json()> read_;
	std::function<std::int64_t()> now_;
	std::mutex mutex_;
	std::optional<std::pair<std::int64_t, StatusSnapshot>> cached_;
};

using StatusFetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

//Excubitor の 2 つの口を読んで 1 つの JSON にする。2xx 以外・形の違いは std::runtime_error("service_status_unavailable")
lapilli::Json read_excubitor_mesh(const std::string& base_url, const StatusFetch& fetch);

} // namespace concordia::service_status
