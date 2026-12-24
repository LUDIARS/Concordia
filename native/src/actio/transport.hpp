// Domain: taskflow
// Actio への認証つきの、時間を限った HTTP (TS 版 src/taskflow/actio-transport.ts の写し)。
//   - 場所: Excubitor の catalog の "actio" (catalog_snapshot.port の宣言が正本、無ければ観測値)。Excubitor に届かなければ
//     直近 5 分以内に解決したポートを使う。catalog が running でない・ポートが無いときは Actio 自身の /api/health/live
//     (service == "actio") が答えるポートを使う (Excubitor の状態の遅れで止めない)
//   - 認証: bearer は binding.tokenEnv の名前の env の値 (要求のたびに読む)。loopback (ローカルの持ち主) はトークン無し
//   - 毎回、本当の持ち主を確かめる: GET /api/auth/me の id と、ローカルかどうか。チームつきのローカルは GET /api/teams で
//     そのチームの leader かも確かめる
//   - 読み取り (GET) の 1 回目は持ち時間の半分で切り、繋がらない・時間切れ・502 / 503 / 504 なら 150ms 待って 1 回だけやり直す
//   - ローカルの持ち主の書き込みにだけ指示者のヘッダを付ける (acting_for.hpp)
// 応答の本文・トークンはログに出さない (ログは段・方法・理由の code・HTTP の状態だけ)。リダイレクトは失敗にする。
#pragma once
#include "actio/binding.hpp"
#include "actio/failure.hpp"
#include "excubitor/client.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::actio {

using Fetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

inline constexpr std::int64_t kTransportTimeoutMs = 10'000;
//Excubitor の照会に失敗したときに、前に解決したポートを使ってよい間
inline constexpr std::int64_t kLastPortTtlMs = 5 * 60'000;
//catalog の状態が食い違うときの /api/health/live の上限
inline constexpr std::int64_t kLivenessTimeoutMs = 3'000;

struct TransportOptions {
	//Excubitor の "actio" (届かなければ throw、未登録は nullopt)。引数は待つ上限 (ms)
	std::function<std::optional<excubitor::Service>(std::int64_t timeout_ms)> find;
	//env の名前 → 値 (要求のたびに読む)
	std::function<std::optional<std::string>(const std::string& name)> token;
	Fetch fetch;	//空なら lapilli::http::fetch
	std::int64_t timeout_ms = kTransportTimeoutMs;
	std::function<std::int64_t()> now;	//直近のポートの期限 (ms)。空なら壁時計
	//catalog の状態の食い違い (状態とポートだけ)。TS 版と同じ文
	std::function<void(const std::string&)> log;
	//診断 (段・理由の code・HTTP の状態だけ)
	std::function<void(const std::string&)> warn;
	std::function<void(std::int64_t ms)> sleep;	//空なら本当に待つ
};

//Thread-safety: thread-safe (mutex_ が守るのは last_port_ だけ。TransportOptions の関数は同時に呼ばれる)。再入: 鍵の中で now を呼ぶので、now から request を呼ばない
class Transport {
public:
	explicit Transport(TransportOptions options);

	//method は "GET" / "POST" / "PATCH"。失敗は ActioError (TS 版と同じ文)
	lapilli::Json request(const Binding& access, const std::string& method, const std::string& path,
		const std::optional<lapilli::Json>& body = std::nullopt);

private:
	int resolve_port();
	std::optional<int> recent_port();
	bool is_live(int port);
	lapilli::Json send(const char* stage, const std::string& base, const std::optional<std::string>& token, const std::string& method,
		const std::string& path, const std::optional<lapilli::Json>& body, const lapilli::http::Headers& extra);
	ActioError scope_failure(const char* stage, const std::string& message);
	std::int64_t now() const;
	void warn(const std::string& message) const;

	TransportOptions options_;
	std::mutex mutex_;	//last_port_ だけを守る
	struct LastPort {
		int port = 0;
		std::int64_t at = 0;
	};
	std::optional<LastPort> last_port_;
};

} // namespace concordia::actio
