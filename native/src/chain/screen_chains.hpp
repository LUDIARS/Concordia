// Domain: service-chain
// 画面と CLI が、時間のかかる口をチェーンとして始め、続きを受ける所 (AIFormat protocol/chain-carriage.md)。
//   POST <interfaces/slow_operations の口>          本文に ctx があればチェーンとして始め、1 秒までに封筒を返す。無ければ今までどおり
//   GET  /api/chains/{chain}/{call}?afterSeq=N       続きを読む
//   POST /api/chains/{chain}/{call}/cancel           取り消せる操作は無いので 409
//   GET  /ws/chains                                  WebSocket。chain.read の後の続きを push で送る。公開側からはつながせない (読み直しで受ける)
// 仕事の中身は今の口がそのまま行う。ここは、終わるまで画面を待たせない事と、同じ要求を二度動かさない事だけを受け持つ。
// 始めた人のほかには、チェーンがあるかどうかも見せない。公開側は SSO の人、鍵で来た道具はその鍵ごと。手元の loopback は互いに読める。
// 控えには答えの中身を書かない。再起動の後に分かるのは、終わったかどうかと、途中で切れたことだけ。
#pragma once
#include "http/access.hpp"
#include "http/slow_lane.hpp"
#include "interfaces/slow_operations.hpp"

#include <celeritas/chain_service.hpp>
#include <lapilli/http/server.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::chain {

void ensure_screen_chains_schema(lapilli::sqlite::Database& db);

struct ScreenChainsOptions {
	const http::Access* access = nullptr;
	//今の口。ctx を外した要求を渡す。access の確かめも、この中でもう一度行う
	std::function<lapilli::http::ServerResponse(const lapilli::http::ServerRequest&)> answer;
	//順番のある操作の列。nullptr を返すか空なら、ここの列で動かす
	std::function<http::SlowLane*(const lapilli::http::ServerRequest&)> lane;
	std::function<void(const std::string&)> log;	//中身は渡さない
};

//Thread-safety: thread-safe。access・answer・lane の先は stop まで生かす
class ScreenChains {
public:
	//db は、この部品だけが使う接続
	ScreenChains(ScreenChainsOptions options, lapilli::sqlite::Database db);
	~ScreenChains();
	ScreenChains(const ScreenChains&) = delete;
	ScreenChains& operator=(const ScreenChains&) = delete;

	[[nodiscard]] lapilli::http::Handler wrap(lapilli::http::Handler rest);
	//動いている仕事の終わりを待つ。server と、options の lane が返す列を止めた後に呼ぶ
	void stop();

private:
	struct Caller;
	void start(const interfaces::SlowOperation& operation, const lapilli::http::ServerRequest& request, const lapilli::Json& body, const lapilli::http::Responder& responder);
	void read_or_cancel(const lapilli::http::ServerRequest& request, const lapilli::http::Responder& responder);
	void connect(const lapilli::http::ServerRequest& request, const lapilli::http::Responder& responder);
	std::optional<Caller> caller_of(const lapilli::http::ServerRequest& request, const lapilli::http::Responder& responder) const;
	void begin(const portus::ChainKey& key);
	void run(const portus::ChainKey& key, const lapilli::http::ServerRequest& request);
	void log(const std::string& message) const;

	bool save(const portus::ChainRecord& record);
	void forget(const portus::ChainKey& key);
	void restore();

	ScreenChainsOptions options_;
	std::mutex db_mutex_;
	lapilli::sqlite::Database db_;
	http::SlowLane doors_{2, 32};	//SSO の確かめを待つ要求
	celeritas::ChainService chains_;
	http::SlowLane work_{6, 64};	//最初に止める (仕事の終わりを chains_ に書く)
};

} // namespace concordia::chain
