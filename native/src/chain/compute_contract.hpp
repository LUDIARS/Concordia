// Domain: service-chain
// Excubitor の計算の仕事の操作 (契約の番号 0x0d) のうち、Concordia が頼む物の番号と期限。
// 値の正本は Excubitor の spec/interface/ の service-link.md、aws-compute.md、colab.md、operations.md。同じ PC からだけ受ける。
#pragma once
#include "chain/service_link.hpp"
#include "chain/single_call.hpp"
#include "excubitor/compute.hpp"

#include <cstdint>

namespace concordia::chain {

inline constexpr std::uint16_t kComputeVersion = 1;

//チェーンで答える物
struct ComputeOperation {
	std::uint16_t number;
	std::int64_t timeout_ms;	//相手の宣言。根の完了の期限
	int unit_limit;	//相手が作る単位の数に余りを足した数
	std::int64_t wait_ms;	//初めの答えを待たせる長さ。過ぎると途中の封筒が返り、残りは push で届く
	const char* accepted_by;	//この単位が済めば、受け付けられたと分かる。nullptr なら、チェーンを受けたとき
};
//頼む物は、受け付けられたことを早く知りたいので、短く待つ
inline constexpr ComputeOperation kAwsJobSubmit{0x0d08, 60000, 8, 100, "reserve"};
inline constexpr ComputeOperation kColabJobSubmit{0x0d0c, 43290000, 16, 100, "accept"};
inline constexpr ComputeOperation kColabJobRead{0x0d0d, 35000, 8, 1000, nullptr};
inline constexpr ComputeOperation kColabJobCancel{0x0d0e, 35000, 8, 1000, nullptr};
inline constexpr ComputeOperation kColabJobCollect{0x0d0f, 35000, 8, 1000, nullptr};
inline constexpr ComputeOperation kBuildDispatch{0x0d10, 86400000, 8, 100, nullptr};

//終わりまで追う仕事
struct ComputeRun {
	excubitor::ComputeKind kind;
	const char* name;	//控えに書く仕事の種類
	ComputeOperation operation;
};
inline constexpr ComputeRun kAwsRun{excubitor::ComputeKind::aws_job, "compute-aws", kAwsJobSubmit};
inline constexpr ComputeRun kColabRun{excubitor::ComputeKind::colab_job, "compute-colab", kColabJobSubmit};
inline constexpr ComputeRun kBuildRun{excubitor::ComputeKind::revisor_build, "compute-build", kBuildDispatch};

//一度だけ答える物
inline constexpr std::uint16_t kFileRead = 0x0d05;
inline constexpr std::uint16_t kAwsJobRead = 0x0d09;
inline constexpr std::uint16_t kAwsJobCancel = 0x0d0a;
inline constexpr std::uint16_t kAwsTargetList = 0x0d0b;

//error フレームの番号。0x0d07 の理由は、diagnostics の初めの code に入る
inline constexpr std::uint16_t kComputeUnauthenticatedCode = 0x0d02;
inline constexpr std::uint16_t kComputeInvalidCode = 0x0d03;
inline constexpr std::uint16_t kComputeForbiddenCode = 0x0d04;
inline constexpr std::uint16_t kComputeBusyCode = 0x0d05;

inline constexpr SinglePeer kComputePeer{.service = kExcubitorService, .contract_version = kComputeVersion, .unauthenticated = kComputeUnauthenticatedCode};

//拠点の成果 1 件の上限 (TS 版と同じ)
inline constexpr std::uint64_t kLargestArtifact = 16ULL * 1024 * 1024;

} // namespace concordia::chain
