// Domain: service-chain
// Concordia がほかのサービスから受ける操作 (契約 0x0c) の番号と期限。形と値の正本は spec/interface/delegation-service.md。
#pragma once
#include <cstddef>
#include <cstdint>

namespace concordia::chain {

inline constexpr std::uint16_t kDelegationVersion = 1;

inline constexpr std::uint16_t kDelegationSubmit = 0x0c01;
inline constexpr std::uint16_t kDelegationWatch = 0x0c02;	//チェーン。ほかは一度だけ答える
inline constexpr std::uint16_t kDelegationRead = 0x0c03;
inline constexpr std::uint16_t kDelegationWithdraw = 0x0c04;

//error フレームの番号
enum class DelegationError : std::uint16_t {
	version_unsupported = 0x0c01,
	unauthenticated = 0x0c02,
	forbidden = 0x0c03,
	invalid_argument = 0x0c04,
	busy = 0x0c05,
	unavailable = 0x0c06,
	project_unregistered = 0x0c07,
	conflict = 0x0c08,
	not_found = 0x0c09,
};

//Cernere の登録で、呼ぶサービスに要る権限
inline constexpr const char* kDelegationWriteScope = "delegation:write";	//submit・withdraw
inline constexpr const char* kDelegationReadScope = "delegation:read";		//watch・read

inline constexpr std::int64_t kWatchTimeoutMs = 24LL * 3600 * 1000;	//FORMAT_API.md 3.3 節の上限
inline constexpr std::size_t kReadMaxIds = 50;

} // namespace concordia::chain
