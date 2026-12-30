// Domain: service-chain
// Revisor の local-pr.* のうち、Concordia が頼む物の番号と期限。値の正本は Revisor の spec/interface/local-pr.md。
#pragma once
#include "chain/follower.hpp"

#include <array>
#include <cstdint>

namespace concordia::chain {

inline constexpr std::uint16_t kRevisorVersion = 1;

struct RevisorOperation {
	std::uint16_t number;
	std::int64_t timeout_ms;	//相手の宣言。根の完了の期限
	int unit_limit;	//Concordia の根の下に、相手が作る単位の数に余りを足した数
};
inline constexpr RevisorOperation kLocalPrSubmit{0x0803, 36000000, 64};
inline constexpr RevisorOperation kLocalPrReview{0x0804, 35160000, 64};
inline constexpr RevisorOperation kLocalPrMerge{0x0805, 4500000, 16};
inline constexpr std::int64_t kRevisorWaitMs = 1000;

inline constexpr std::uint16_t kRevisorUnauthenticated = 0x0802;

//error フレームの番号。0x01 (版) から 0x06 (中の失敗) までは Revisor の共通の並び
inline constexpr std::uint16_t kRevisorVersionUnsupported = 0x0801;
inline constexpr std::uint16_t kRevisorBusy = 0x0805;
inline constexpr std::uint16_t kRevisorInternal = 0x0806;

//error フレームの番号 → HTTP の口と同じ失敗の名前 (pr/revisor_write が理由を読む)
struct RevisorRefusal {
	std::uint16_t number;
	const char* code;
};
inline constexpr std::array<RevisorRefusal, 10> kRevisorRefusals{{
	{kRevisorUnauthenticated, "REVISOR_FORBIDDEN"},	//取り直しても断られた
	{0x0803, "REVISOR_FORBIDDEN"},
	{0x0807, "REVISOR_LOCAL_PR_NOT_FOUND"},
	{0x0808, "REVISOR_REPOSITORY_NOT_FOUND"},
	{0x0809, "REVISOR_PR_NOT_OPEN"},
	{0x080a, "REVISOR_PR_ALREADY_MERGED"},
	{0x080b, "REVISOR_STALE_REVIEW"},	//REVISOR_HEAD_CHANGED。読み直してから押し直すのは同じ
	{0x080c, "REVISOR_MERGE_IN_PROGRESS"},
	{0x080d, "REVISOR_REVIEW_IN_PROGRESS"},
	{0x080e, "REVISOR_FAST_LANE_UNAVAILABLE"},
}};

//マージの単位の error.kind → 同じ名前
struct RevisorUnitFailure {
	const char* kind;
	const char* code;
};
inline constexpr std::array<RevisorUnitFailure, 10> kRevisorUnitFailures{{
	{"gate-not-passed", "REVISOR_GATE_NOT_PASSED"},
	{"head-changed", "REVISOR_STALE_REVIEW"},
	{"publication-busy", "REVISOR_MERGE_IN_PROGRESS"},
	{"merge-conflict", "REVISOR_MERGE_CONFLICT"},
	{"stale-review", "REVISOR_STALE_REVIEW"},
	{"scan-failed", "REVISOR_SCAN_FAILED"},
	{"security-blocked", "REVISOR_SECURITY_BLOCKED"},
	{"base-moved", "REVISOR_BASE_MOVED"},
	{"push-rejected", "REVISOR_PUSH_REJECTED"},
	{"git-unavailable", "REVISOR_PUSH_REJECTED"},
}};

} // namespace concordia::chain
