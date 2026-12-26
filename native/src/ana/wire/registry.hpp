// Domain: ana-engine
// サービス共通操作契約の番号と ALPN。正本は AIFormat の protocol/README.md「番号の割り当て」・service-operations.md・service-transport.md。
// port とフレームの上限は AIFormat が値を決めていないので、設定で渡す (surface/config.hpp の wire)。
#pragma once
#include "ana/contract/messages.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::ana::wire {

inline constexpr std::string_view kAlpn = "ludiars-service/1";
inline constexpr std::uint16_t kWireContractVersion = 1;
//設定で渡せる、フレームの length の上限の範囲
inline constexpr std::uint32_t kMinMaxFrameBytes = 1024;
inline constexpr std::uint32_t kMaxMaxFrameBytes = 16 * 1024 * 1024;

struct Registry {
	std::string alpn;
	std::uint32_t max_frame_bytes = 0;	//フレームの length の上限
	std::uint16_t contract_version = 0;
	std::map<Operation, std::uint16_t> operations;
	std::map<ErrorCode, std::uint16_t> errors;	//transport の 2 つを含む

	[[nodiscard]] std::optional<std::uint16_t> number_of(Operation value) const;
	[[nodiscard]] std::optional<std::uint16_t> number_of(ErrorCode value) const;
	[[nodiscard]] std::optional<Operation> operation_of(std::uint16_t number) const;
	[[nodiscard]] std::optional<ErrorCode> error_of(std::uint16_t number) const;
};

//割り当て済みの番号を全部入れたもの
Registry assigned_registry(std::uint32_t max_frame_bytes);

//"0x0101" の形
std::string number_text(std::uint16_t number);

} // namespace concordia::ana::wire
