// Domain: gen5-flow
// Revisor の終局通知 (CC-RV-TERMINAL-01) と、そこから読む審査の判定 (CC-GEN5-DRIVE-06)。
// TS 版 src/shared/revisor-terminal-notice.ts と src/gen5-flow/domain/review.ts の写し。
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace concordia::gen5 {

//BypassMerged は C++ 版だけ (TS 版の書式には無い、審査を通さないマージの知らせ)
enum class RevisorTerminalKind { Merged, BypassMerged, Failed, ActionRequired };

//出所が revisor で、先頭行が Revisor の終局の書式のときだけ種類を返す (引用や本文中の語では反応しない)
std::optional<RevisorTerminalKind> revisor_terminal_kind(std::optional<std::string_view> source, std::string_view text);

struct ReviewVerdict {
	RevisorTerminalKind kind = RevisorTerminalKind::Merged;
	std::string repository;
	long long number = 0;
	std::string headline;
};

std::optional<ReviewVerdict> read_review_verdict(std::optional<std::string_view> source, std::string_view text);
std::string review_verdict_summary(const ReviewVerdict& verdict);

} // namespace concordia::gen5
