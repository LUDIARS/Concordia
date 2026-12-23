// 新しいサービス間通信の番号と接続の割り当て。AIFormat で未採番なので既定値を持たず、設定 (JSON) で渡されるまで通信を開かない。
//   { "alpn": "...", "port": 1〜65535, "maxFrameBytes": 1024〜16777216, "contractVersion": 1〜65535,
//     "operations": { "Execute": "0x....", ... }, "errors": { "UNAUTHENTICATED": "0x....", ... } }
// operations と errors は採番された分だけを書く。書かれていない操作は送れず、受けても TRANSPORT_OPERATION_UNKNOWN になる。
// TRANSPORT_MALFORMED (0x0001) と TRANSPORT_OPERATION_UNKNOWN (0x0002) は採番済みなので設定に書かない。
#pragma once
#include "ana/contract/messages.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace concordia::ana::wire {

struct Registry {
	std::string alpn;
	std::uint16_t port = 0;
	std::uint32_t max_frame_bytes = 0;	//フレームの length の上限
	std::uint16_t contract_version = 0;
	std::map<Operation, std::uint16_t> operations;
	std::map<ErrorCode, std::uint16_t> errors;	//採番済みの 2 つを含む

	[[nodiscard]] std::optional<std::uint16_t> number_of(Operation value) const;
	[[nodiscard]] std::optional<std::uint16_t> number_of(ErrorCode value) const;
	[[nodiscard]] std::optional<Operation> operation_of(std::uint16_t number) const;
	[[nodiscard]] std::optional<ErrorCode> error_of(std::uint16_t number) const;
};

Checked<Registry> parse_registry(const Json& value);

//"0x0101" の形
std::string number_text(std::uint16_t number);

} // namespace concordia::ana::wire
