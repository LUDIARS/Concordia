// Domain: observability
// Excubitor が返すサービスのポートの解決 (TS 版 src/excubitor/service-port.ts の写し) と、
// Excubitor が読めないときの直近のポートへの退避 (TS 版 src/pr/revisor-endpoint.ts をサービスを選ばない形にしたもの)。
//   - ポートは catalog が正本でハードコードしない。実際に待ち受けている値を優先して、観測値 → catalog の順に拾う
//   - Excubitor の照会に失敗したとき (またはポートが無いとき) だけ、直近に解決したポート (TTL 内) → catalog の宣言ポートを
//     候補にし、呼ぶ側の確かめ (health がそのサービス自身を名乗るか) に通った候補だけを使う。どれも駄目なら送らずに止める
// Revisor・Actio の口 (P7b・P7d) はこれを使って自分の確かめ方を渡す。
#pragma once
#include "excubitor/client.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::excubitor {

//観測値 (top-level の port) → catalog の宣言 (catalog_snapshot.port) の順。どちらも使えなければ nullopt
std::optional<int> resolve_service_port(const std::optional<Service>& service);

//TS 版 REMEMBERED_PORT_TTL_MS (30 分)
inline constexpr std::int64_t kRememberedPortTtlMs = 30 * 60000;

struct RememberedPort {
	int port = 0;
	std::int64_t at = 0;
};

//照会に失敗したときに試すポート (直近のポート → catalog の宣言ポート)。期限切れ・範囲外・重複は除く
std::vector<int> fallback_candidates(const std::optional<RememberedPort>& remembered, std::optional<int> declared,
	std::int64_t now, std::int64_t ttl_ms = kRememberedPortTtlMs);

class EndpointUnresolved : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct EndpointOptions {
	std::string service_code;
	//Excubitor の 1 件 (届かなければ throw、未登録は nullopt)
	std::function<std::optional<Service>(const std::string& code)> find;
	//catalog の宣言ポート (空なら使わない。throw は nullopt 扱い)
	std::function<std::optional<int>()> declared_port;
	//候補のポートがそのサービス自身として答えるか (TS 版の /health の確かめ)
	std::function<bool(int port)> answers;
	std::function<std::int64_t()> now;
	std::int64_t ttl_ms = kRememberedPortTtlMs;
};

//Thread-safety: thread-safe (mutex_ が守るのは remembered_ だけ。EndpointOptions の関数は同時に呼ばれる)。再入: 鍵の中で now を呼ぶので、now から resolve_port を呼ばない
class EndpointResolver {
public:
	explicit EndpointResolver(EndpointOptions options);
	//解決したポート。どの候補も答えなければ EndpointUnresolved (例外の本文に Excubitor の失敗の詳細は載せない)
	int resolve_port();

private:
	EndpointOptions options_;
	std::mutex mutex_;
	std::optional<RememberedPort> remembered_;
};

} // namespace concordia::excubitor
