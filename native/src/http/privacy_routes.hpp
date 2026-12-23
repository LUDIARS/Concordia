// /v1/privacy — 人ごとに個人データを書き出す・消す口 (計画の決定 47、P7k)。TS 版 src/api/privacy.ts の写し。
//   GET    /v1/privacy/people/:platform/:userId   その人の行を書き出す
//   DELETE /v1/privacy/people/:platform/:userId   その人の行を消す (本文 {"confirm": "<userId>"} で取り違えを防ぐ)
// 書き出しも削除も管理トークン (x-concordia-admin-token) が一致したときだけ (TS 版と同じ。決定 23 の確認)。
// platform・ID の検査と 400 の本文は TS 版と同じ。C++ 版が触るのは社員名簿・消去の実行記録・GLab の窓口の保管庫だけで、TS 版が書くほかの保管庫は
// incomplete に挙げる (C++ 版との違い)。not_covered は C++ 版の分 (WAL・複製・拠点・Discord / Slack 本体) を TS 版と同じ文で返す。
// ログには platform と件数だけを出す (ID・本文は出さない)。
// Thread-safety: thread-safe (DB の接続は deps.db_mutex で守る)
#pragma once
#include "http/access.hpp"
#include "retention/policy.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::http {

//本体の DB とは別の保管庫 (Discord の ID で引く)。ファイルが無ければ null を返し、開けない・失敗したら例外 (incomplete に挙げる)
struct PersonSideStore {
	std::vector<std::string> names;
	std::function<lapilli::Json(const std::string& user_id)> export_rows;	//{名前: 行の配列}
	std::function<lapilli::Json(const std::string& user_id)> erase;	//{名前: 件数}
};

struct PrivacyRouteDeps {
	bool enabled = false;
	//接続 1 本を mutex で守る
	lapilli::sqlite::Database* db = nullptr;
	std::mutex* db_mutex = nullptr;
	retention::RetentionPolicy policy;
	std::function<std::int64_t()> now_ms;
	std::function<void(const std::string&)> log;
	//名簿の行が消えたとき (役職の判定が変わる。/v1/staff の削除と同じ合図)
	std::function<void(const std::string& platform)> staff_changed;
	std::vector<PersonSideStore> discord_stores;
};

//path が /v1/privacy/... なら答える。それ以外は nullopt
std::optional<lapilli::http::ServerResponse> handle_privacy(const PrivacyRouteDeps& deps, const lapilli::http::ServerRequest& request,
	const RequestContext& context);

} // namespace concordia::http
