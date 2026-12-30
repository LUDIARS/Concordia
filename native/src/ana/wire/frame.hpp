// Domain: ana-engine
// サービス間 transport のフレーム (AIFormat protocol/service-transport.md)。I/O を持たない符号化と復号だけ。
//   length:u32 | kind:u8 | requestId:u32 | body      (big-endian。length は kind 以降の bytes 数)
// ここが読むのは固定長の数値と長さ付きの bytes だけ。params・応答・diagnostics の CBOR は解釈せず bytes のまま返す
// (認証の前に相手の入力を汎用の解析器にかけないため)。
#pragma once
#include "ana/contract/primitives.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::ana::wire {

struct Registry;

enum class FrameKind : std::uint8_t { request = 1, response = 2, error = 3, ping = 4, pong = 5 };
std::string_view name_of(FrameKind value);

inline constexpr std::uint32_t kLengthBytes = 4;
//length が数える固定部 (kind + requestId)
inline constexpr std::uint32_t kFixedBytes = 5;

struct Frame {
	FrameKind kind = FrameKind::ping;
	std::uint32_t request_id = 0;
	std::string body;
	bool operator==(const Frame&) const = default;
};
struct RequestBody {
	std::uint16_t operation = 0;
	std::uint16_t contract_version = 0;
	std::string service_auth;
	std::string subject_auth;	//空なら利用者のいない要求
	std::string params;	//CBOR のまま
	bool operator==(const RequestBody&) const = default;
};
struct ErrorBody {
	std::uint16_t code = 0;
	bool retryable = false;
	std::string message;
	std::string diagnostics;	//CBOR のまま
	bool operator==(const ErrorBody&) const = default;
};

//max_length は length の値の上限。長さが収まらなければ失敗 (理由に中身は入れない)
Checked<std::string> encode_frame(const Frame& frame, std::uint32_t max_length);
Checked<std::string> encode_request(const RequestBody& request);
Checked<std::string> encode_error(const ErrorBody& error);
Checked<RequestBody> decode_request(std::string_view body);
Checked<ErrorBody> decode_error(std::string_view body);

//接続を切るしかない違反
enum class FrameFault : std::uint8_t { length_too_short, length_too_long, unknown_kind, body_not_empty };
std::string_view name_of(FrameFault value);

//届いた bytes からフレームを切り出す。違反は body を待たずに、分かった時点で返す
class FrameReader {
public:
	explicit FrameReader(std::uint32_t max_length) : max_length_(max_length) {}
	void push(std::string_view bytes);
	//まだ揃わなければ空の optional。違反の後は使わない
	std::expected<std::optional<Frame>, FrameFault> next();

private:
	std::uint32_t max_length_;
	std::string buffer_;
	std::size_t at_ = 0;
};

//人が読む 1 行。番号は名前に直し、資格・params・応答は bytes 数だけを出す
std::string dump(const Frame& frame, const Registry& registry);

} // namespace concordia::ana::wire
