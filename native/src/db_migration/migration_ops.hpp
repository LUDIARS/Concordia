// Domain: persistence
// DB 移行の運用 (C-11、spec/feature/db-copy.md): 二重書き・毎晩の比較・読み替え・戻しの手順を、
// 手作業の判断ではなく状態遷移と実行計画として表す。実データの写し・突き合わせは既存の道具
// (tools/db-copy.mjs、src/db/copy/) が行い、ここは「いつ・何を・どの順で走らせるか」と
// 「進んでよいか・戻すべきか」の判断だけを持つ (I/O なし)。TS 新規実装を避け native 側に置く。
// Thread-safety: 状態を持たない純関数だけ。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::db_migration {

//移行の段階。読み替え (read_switched) の後も二重書きは続け、戻し (rollback) はいつでもできる。
enum class Phase {
	idle,			//まだ始めていない (SQLite だけ)
	dual_write,		//二重書き中。読みは SQLite、Postgres へも書く
	verifying,		//二重書き + 毎晩の比較で実績を貯めている
	read_switched,	//読み替え済み。読みは Postgres、二重書きは継続 (戻しのため)
	rolling_back,	//戻し中。reverse で新しい SQLite を作り、確かめてから置き換える
};

enum class Event {
	start_dual_write,
	begin_verifying,
	nightly_verify_passed,
	nightly_verify_failed,
	switch_reads,
	start_rollback,
	rollback_verified,	//reverse の突き合わせが通った
	rollback_failed,
};

struct Facts {
	bool target_configured = false;		//写し先 Postgres (作業用 DB) が用意できている
	bool service_stopped = false;		//サービス停止の宣言 (copy/reverse の前提)
	int consecutive_verify_passes = 0;	//毎晩の比較の連続成功回数
};

struct Decision {
	bool allowed = false;
	Phase next = Phase::idle;
	std::string reason;	//機械可読な code (allowed のときは "ok")
};

//読み替えに要る、毎晩の比較の連続成功回数。1 回の成功では切り替えない。
constexpr int kVerifyPassesToSwitch = 3;
//比較がこの回数続けて落ちたら、二重書きを止めて人へ回す (自動では進めない)。
constexpr int kVerifyFailuresToHalt = 2;

[[nodiscard]] Decision decide(Phase phase, Event event, const Facts& facts);
[[nodiscard]] std::string_view phase_name(Phase phase);

//毎晩の比較の時刻 (JST)。既定は 03:00 JST。
struct NightlySchedule {
	int hour_jst = 3;
	int minute_jst = 0;
};

//次に比較を走らせる時刻 (epoch ms)。now の直後 (同じ時刻ちょうどは次回)。
[[nodiscard]] std::int64_t next_nightly_ms(std::int64_t now_ms, NightlySchedule schedule = {});
//今走らせるべきか。last_run_ms が直近の予定時刻以降なら走らせない (同じ晩に 2 回走らせない)。
//止まっていた間に予定を過ぎたら、起動後に 1 回だけ走らせる (取りこぼしは 1 回にまとめる)。
[[nodiscard]] bool nightly_due(std::int64_t now_ms, std::optional<std::int64_t> last_run_ms, NightlySchedule schedule = {});
//同じ晩の実行を 1 つに束ねる鍵 (JST の日付)。再送・再起動で二重に走らせないため。
[[nodiscard]] std::string nightly_key(std::int64_t scheduled_ms);

//実行計画の 1 手。argv は既存の道具 (tools/db-copy.mjs) へ渡す引数。接続 URL は入れない
// (道具が env CONCORDIA_COPY_DATABASE_URL から読む)。
struct Step {
	std::string name;					//scan / copy_dry_run / copy / verify / reverse_dry_run / reverse
	std::vector<std::string> argv;
	bool writes = false;				//書く手か
	bool requires_service_stopped = false;
};

struct StoreTarget {
	std::string store;		//保管庫名 (concordia 等、db-copy の --store)
	std::string db_path;	//SQLite ファイル (reverse では新しいファイルの置き場)
};

struct PlanConfig {
	std::vector<StoreTarget> stores;
	std::string database;	//Postgres の作業用 DB 名 (--target-database / --source-database)
};

//段階ごとの実行計画。順序は保管庫ごと (scan → copy → verify)。書く手は service_stopped の
//宣言が無いと計画に入れない (dry-run だけになる)。
[[nodiscard]] std::vector<Step> plan_for(Phase phase, const PlanConfig& config, bool service_stopped);
//毎晩の比較の計画 (verify だけ。書かないのでサービスを止めなくてよい)。
[[nodiscard]] std::vector<Step> nightly_verify_plan(const PlanConfig& config);

} // namespace concordia::db_migration
