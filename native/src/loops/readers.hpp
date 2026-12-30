// Domain: workflow-loops
// まわる物の今を、元の台帳から読む (spec/feature/workflow-loops.md 第 4 章)。
//   Cc の DB の物   Tx で読む。表が無ければ nullopt (その機能を使っていない)。読めなければ例外
//   Revisor・運営エンジン   持ち主から受け取った一覧を写すだけ。通信はしない
// どれも読むだけで、元の台帳は書き換えない。LLM の出力や本文は写さない。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "gen5/sqlite_sources.hpp"
#include "loops/transition.hpp"
#include "org/store.hpp"
#include "pr/revisor.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::loops {

using Items = std::vector<Item>;

//拠点 ID から作る鍵。記録に拠点の ID も名前も残さないための要約値
std::string site_key(const std::string& site_id);

std::optional<Items> read_auto_loop(org::Tx& tx, const std::function<std::string(const std::string& site_id)>& site_name, std::int64_t now_ms);
std::optional<Items> read_sprints(org::Tx& tx);
//boundary は業務日の区切り (「04:00」)
std::optional<Items> read_daily_goals(org::Tx& tx, const std::string& boundary, std::int64_t checkpoint_minutes, std::int64_t now_ms);
std::optional<Items> read_cron_jobs(org::Tx& tx, std::int64_t limit_minutes, std::int64_t now_ms);
std::optional<Items> read_triage(org::Tx& tx, std::int64_t now_ms);

//シグナルの届いたプロジェクトだけ
Items read_gen5(const gen5::SqliteGen5Store& store, std::int64_t now_ms);
//周の始まりの記録から、前の周を出す。code は登録コード
std::vector<PastLap> gen5_laps(org::Tx& tx, const std::vector<std::string>& project_codes);

Items review_items(const std::vector<pr::LocalPr>& prs);
//GET /v1/ana/runs と同じ形
Items ana_items(const org::Json& runs);

} // namespace concordia::loops
