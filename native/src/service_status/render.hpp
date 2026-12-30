// Domain: service-status
// サービスの稼働の表を Discord の投稿の文面にする (TS 版 src/service-status/render.ts の statusPages)。
// 名前の中の Markdown・メンション・制御文字・向きを変える文字は空白にし、180 文字 (UTF-16) に詰める。
// 1 ページは 1800 文字 (UTF-16) まで。収まらなければ「（続き）」のページに分ける (CC-SS-03 CC-SS-04)。
#pragma once
#include "service_status/projection.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::service_status {

inline constexpr std::size_t kStatusPageMaxLength = 1800;

std::string safe_status_name(const std::string& name);

//projection が nullopt は観測が読めないとき (以前の稼働状態は未確認と書く)
std::vector<std::string> status_pages(const std::optional<StatusProjection>& projection);

} // namespace concordia::service_status
