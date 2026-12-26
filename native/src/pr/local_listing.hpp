// Domain: governance
// Revisor の local PR の一覧の Markdown (TS 版 src/pr/local-pr-listing.ts の写し。/rv-prs と GET /v1/prs/revisor/digest が使う)。
//   - 見出しと「PR = Revisor local PR」の注記を毎回付ける
//   - open は checkStatus の急ぎの順 (要対応 → 失敗 → 実行中 → 待ち → Test OK → ほか)、同じ中は更新の新しい順。既定 15 件、
//     超えた分は件数だけ出す。直近の merged を 5 件まで添える
//   - Revisor 由来の値は Markdown の飾り・メンションにしない (制御文字は空白、@ の後に幅の無い空白、& < > は実体参照、
//     飾りの文字は \ で打ち消す)。owner/repo の形でない repository (ローカルのパスなど) は出さない
//   - 未設定・取得の失敗も例外にせず、理由を Markdown で返す (error は revisor_not_configured / revisor_request_failed)
#pragma once
#include "pr/revisor.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::pr {

inline constexpr std::string_view kRevisorPrGuidance =
	"LUDIARS で「PR」は原則この **Revisor local PR** (ローカルレビュー系) を指します。 GitHub PR のキューは別系統 (`/prs`)。";

struct LocalPrListOptions {
	std::optional<std::string> repository;	//owner/repo・URL・SSH のどれでも。空白だけは絞らない
	std::optional<double> limit;	//0 以上の整数だけを使う (ほかは既定の 15)
};

std::string render_local_pr_list_markdown(const std::vector<LocalPr>& prs, const LocalPrListOptions& options = {});

struct LocalPrDigest {
	std::string markdown;
	std::int64_t open_count = 0;
	std::optional<std::string> error;
};

//list が空 (Revisor が無い構成) なら revisor_not_configured。list が投げれば revisor_request_failed
LocalPrDigest build_local_pr_digest(const std::function<std::vector<LocalPr>()>& list, const LocalPrListOptions& options = {});

//GET /v1/prs/revisor/digest の repository の検査 (255 字まで、owner/repo、owner・name が . / .. でない)
bool is_valid_repository_filter(const std::string& repository);

} // namespace concordia::pr
