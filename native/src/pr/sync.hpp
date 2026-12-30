// Domain: governance
// gh による PR の取り込み (TS 版 src/pr/full-sync.ts) と状態の同期 (TS 版 src/pr/reconcile.ts) の写し。
//   - 全体の取り込み: gh search prs --owner <owner> --state open で org の open PR を見つけ、pr_records に無いものだけを入れる
//     (state / CI / レビューの確定は同期に任せる)
//   - 状態の同期: open / draft の行を持つ owner/repo ごとに gh pr list --state all を読み、既にある行の状態・CI・レビュー・
//     差分の大きさ・マージ / クローズの時刻を GitHub の値にする。一覧に出た未登録の PR は最小の情報で入れてから同じく更新する
//   - gh が無い・認証切れ・失敗は TS 版と同じく warn だけで続ける (全体の取り込みは {0, 0}、同期はその origin を飛ばす)
// C++ 版に無いもの: セッションの作業場所からの origin の割り出し (C++ 版の Cc はセッションを持たない)、Cc ワークフローの
// Revisor への審査の依頼 (P7e)、CI の結果のセッションへの追いかけのタスク。
// develop へのマージ (base が develop の merged) は同期のたびに on_develop_merge へ渡す (確認待ちに積む口、P7f。受け手は冪等)。
// 設定 (計画の決定 40):
//   CONCORDIA_PR_FULL_SYNC_ENABLED  1 のときだけ動かす (0 / 未設定は止める。ほかの値は起動しない)。TS 版の既定 (有効) と違う
//   CONCORDIA_PR_SYNC_OWNER         org (既定 LUDIARS、前後の空白を落とす。空なら何もしない)
//   CONCORDIA_PR_FULL_SYNC_MIN      間隔 (分、既定 15、2 未満は 2)
//   CONCORDIA_PR_FULL_SYNC_LIMIT    1 回の上限 (既定 300、1〜1000)
//   CONCORDIA_PR_RECONCILE_ENABLED  1 のときだけ動かす (同上)
//   CONCORDIA_PR_RECONCILE_MIN      間隔 (分、既定 10、2 未満は 2)
// 数の env は TS 版と同じく Number(値) || 既定 で読む。ただし数として読めない値 (abc など) は起動しない (C++ 版の追加)。
#pragma once
#include "pr/gh.hpp"
#include "pr/records.hpp"

#include <lapilli/json.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::pr {

class PrSyncConfigError : public std::invalid_argument {
public:
	using std::invalid_argument::invalid_argument;
};

using EnvReader = std::function<std::optional<std::string>(const char* name)>;
using Warn = std::function<void(const std::string&)>;

struct FullSyncConfig {
	bool enabled = false;
	std::string owner = "LUDIARS";
	double minutes = 15;
	double limit = 300;
};

struct ReconcileConfig {
	bool enabled = false;
	double minutes = 10;
};

//形が違えば PrSyncConfigError
FullSyncConfig read_full_sync_config(const EnvReader& env);
ReconcileConfig read_reconcile_config(const EnvReader& env);

//TS 版の初回の遅れ (起動を遅らせない)
inline constexpr std::chrono::milliseconds kFullSyncInitialDelay{20000};
inline constexpr std::chrono::milliseconds kReconcileInitialDelay{15000};

//gh search prs の 1 件 (TS 版 SearchedPr)。number は JSON の数のまま (整数でなければ取り込みでは使わない)
struct SearchedPr {
	std::string repo_origin;
	double number = 0;
	std::string title;
	std::optional<std::string> url;
	bool is_draft = false;
};
//TS 版 parseSearchPrs (JSON でない・配列でなければ空。owner/repo でない・番号が数でない行は捨てる)
std::vector<SearchedPr> parse_search_prs(std::string_view stdout_text);
lapilli::Json searched_json(const SearchedPr& pr);

//gh search prs の argv (gh 自身は含めない)
std::vector<std::string> full_sync_args(const FullSyncConfig& config);

struct FullSyncResult {
	std::int64_t found = 0;
	std::int64_t inserted = 0;
};
//1 回の取り込み。enabled でない・owner が空なら何もしない。1 件でも入れたら changed を呼ぶ (TS 版の pr.changed)
FullSyncResult run_full_sync(PrRecordsRepository& repo, const GhRun& run, const FullSyncConfig& config, const Warn& warn,
	const std::function<void()>& changed = {});

//origin の gh pr list の一覧 (JSON の配列)。失敗は例外 (その origin を飛ばす)
using FetchPrsForOrigin = std::function<lapilli::Json(const std::string& origin)>;
//gh pr list --repo <origin> --state all --limit 100 --json ... (配列でなければ空の配列。JSON でなければ例外)
FetchPrsForOrigin gh_fetch_prs(GhRun run);
std::vector<std::string> reconcile_args(const std::string& origin);

struct ReconcileResult {
	std::int64_t scanned = 0;
	std::int64_t updated = 0;
};
//develop にマージされた PR (TS 版 onDevelopMerge の引数)
struct DevelopMerge {
	std::string repo_origin;
	std::int64_t number = 0;
	std::string title;	//gh の title、無ければ記録の title
	std::optional<std::string> url;	//gh の url、無ければ記録の url、それも無ければ github.com の URL
};

//1 回の同期。1 件でも変えたら changed を呼ぶ。base が develop の merged を見るたびに on_develop_merge を呼ぶ
//(「初めて見た」に絞らない。失敗は warn だけで続ける)
ReconcileResult run_reconcile(PrRecordsRepository& repo, const FetchPrsForOrigin& fetch, const ReconcileConfig& config, const Warn& warn,
	const std::function<void()>& changed = {}, const std::function<void(const DevelopMerge&)>& on_develop_merge = {});

} // namespace concordia::pr
