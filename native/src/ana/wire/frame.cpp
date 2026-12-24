// Domain: ana-engine
#include "ana/wire/frame.hpp"

#include "ana/wire/registry.hpp"
#include "shared/narrow.hpp"

#include <limits>
#include <utility>

namespace concordia::ana::wire {

namespace {

constexpr std::size_t kMaxU16 = std::numeric_limits<std::uint16_t>::max();

void put_u16(std::string& out, std::uint16_t value) {
	out.push_back(static_cast<char>(value >> 8));
	out.push_back(static_cast<char>(value & 0xFFu));
}
void put_u32(std::string& out, std::uint32_t value) {
	put_u16(out, static_cast<std::uint16_t>(value >> 16));
	put_u16(out, static_cast<std::uint16_t>(value & 0xFFFFu));
}
bool put_sized(std::string& out, std::string_view bytes) {
	if (bytes.size() > kMaxU16) return false;
	put_u16(out, shared::narrow<std::uint16_t>(bytes.size()));
	out += bytes;
	return true;
}

//残量を確かめながら読む。足りなければ空
class BytesView {
public:
	explicit BytesView(std::string_view bytes) : bytes_(bytes) {}
	std::optional<std::string_view> take(std::size_t count) {
		if (count > bytes_.size()) return std::nullopt;
		const auto out = bytes_.substr(0, count);
		bytes_.remove_prefix(count);
		return out;
	}
	std::optional<std::uint32_t> number(std::size_t count) {
		const auto raw = take(count);
		if (!raw) return std::nullopt;
		std::uint32_t value = 0;
		for (const char c : *raw) value = (value << 8) | static_cast<unsigned char>(c);
		return value;
	}
	std::optional<std::uint16_t> u16() {
		const auto value = number(2);
		if (!value) return std::nullopt;
		return static_cast<std::uint16_t>(*value);
	}
	std::optional<std::string_view> sized() {
		const auto size = u16();
		if (!size) return std::nullopt;
		return take(*size);
	}
	[[nodiscard]] std::string_view rest() const { return bytes_; }

private:
	std::string_view bytes_;
};

std::unexpected<ContractError> failure(const char* path, const char* message) { return std::unexpected(ContractError{path, message}); }

} // namespace

std::string_view name_of(FrameKind value) {
	switch (value) {
	case FrameKind::request: return "request";
	case FrameKind::response: return "response";
	case FrameKind::error: return "error";
	case FrameKind::ping: return "ping";
	case FrameKind::pong: return "pong";
	}
	return "?";
}

std::string_view name_of(FrameFault value) {
	switch (value) {
	case FrameFault::length_too_short: return "length が 5 未満";
	case FrameFault::length_too_long: return "length が上限を超える";
	case FrameFault::unknown_kind: return "未知の kind";
	case FrameFault::body_not_empty: return "ping / pong に body がある";
	}
	return "?";
}

Checked<std::string> encode_frame(const Frame& frame, std::uint32_t max_length) {
	if (max_length < kFixedBytes || frame.body.size() > max_length - kFixedBytes) return failure("length", "フレームの上限を超える");
	std::string out;
	out.reserve(kLengthBytes + kFixedBytes + frame.body.size());
	put_u32(out, shared::narrow<std::uint32_t>(frame.body.size()) + kFixedBytes);
	out.push_back(static_cast<char>(frame.kind));
	put_u32(out, frame.request_id);
	out += frame.body;
	return out;
}

Checked<std::string> encode_request(const RequestBody& request) {
	std::string out;
	put_u16(out, request.operation);
	put_u16(out, request.contract_version);
	if (!put_sized(out, request.service_auth)) return failure("serviceAuth", "長すぎる");
	if (!put_sized(out, request.subject_auth)) return failure("subjectAuth", "長すぎる");
	out += request.params;
	return out;
}

Checked<std::string> encode_error(const ErrorBody& error) {
	if (!is_utf8(error.message)) return failure("message", "UTF-8 でない");
	std::string out;
	put_u16(out, error.code);
	out.push_back(error.retryable ? '\x01' : '\x00');
	if (!put_sized(out, error.message)) return failure("message", "長すぎる");
	out += error.diagnostics;
	return out;
}

Checked<RequestBody> decode_request(std::string_view body) {
	BytesView in(body);
	const auto operation = in.u16();
	const auto version = in.u16();
	if (!operation || !version) return failure("request", "固定長の部分が足りない");
	const auto service = in.sized();
	if (!service) return failure("serviceAuth", "長さが残りを超える");
	const auto subject = in.sized();
	if (!subject) return failure("subjectAuth", "長さが残りを超える");
	return RequestBody{*operation, *version, std::string(*service), std::string(*subject), std::string(in.rest())};
}

Checked<ErrorBody> decode_error(std::string_view body) {
	BytesView in(body);
	const auto code = in.u16();
	const auto flags = in.take(1);
	if (!code || !flags) return failure("error", "固定長の部分が足りない");
	if (*code == 0) return failure("code", "0x0000 は使わない");
	const auto message = in.sized();
	if (!message) return failure("message", "長さが残りを超える");
	if (!is_utf8(*message)) return failure("message", "UTF-8 でない");
	//最下位の bit だけを読む
	const bool retryable = (static_cast<unsigned char>(flags->front()) & 1u) != 0;
	return ErrorBody{*code, retryable, std::string(*message), std::string(in.rest())};
}

void FrameReader::push(std::string_view bytes) {
	buffer_.erase(0, std::exchange(at_, 0));
	buffer_ += bytes;
}

std::expected<std::optional<Frame>, FrameFault> FrameReader::next() {
	BytesView in(std::string_view(buffer_).substr(at_));
	const auto length = in.number(kLengthBytes);
	if (!length) return std::nullopt;
	if (*length < kFixedBytes) return std::unexpected(FrameFault::length_too_short);
	if (*length > max_length_) return std::unexpected(FrameFault::length_too_long);
	const auto raw_kind = in.number(1);
	if (!raw_kind) return std::nullopt;
	if (*raw_kind < 1 || *raw_kind > 5) return std::unexpected(FrameFault::unknown_kind);
	const auto kind = static_cast<FrameKind>(*raw_kind);
	if ((kind == FrameKind::ping || kind == FrameKind::pong) && *length != kFixedBytes) return std::unexpected(FrameFault::body_not_empty);
	const auto id = in.number(4);
	if (!id) return std::nullopt;
	const auto body = in.take(*length - kFixedBytes);
	if (!body) return std::nullopt;
	at_ += kLengthBytes + *length;
	return Frame{kind, *id, std::string(*body)};
}

std::string dump(const Frame& frame, const Registry& registry) {
	const auto bytes = [](std::string_view text) { return std::to_string(text.size()) + " bytes"; };
	std::string out = std::string(name_of(frame.kind)) + " #" + std::to_string(frame.request_id);
	if (frame.kind == FrameKind::request) {
		const auto request = decode_request(frame.body);
		if (!request) return out + " (配置違反 " + request.error().text() + ")";
		const auto operation = registry.operation_of(request->operation);
		out += " operation=" + number_text(request->operation) + " " + std::string(operation ? ana::name_of(*operation) : "(未割り当て)");
		out += " contractVersion=" + std::to_string(request->contract_version) + " serviceAuth=(" + bytes(request->service_auth) + ")";
		out += " subjectAuth=" + (request->subject_auth.empty() ? std::string("無し") : "(" + bytes(request->subject_auth) + ")");
		return out + " params=(" + bytes(request->params) + ")";
	}
	if (frame.kind == FrameKind::error) {
		const auto error = decode_error(frame.body);
		if (!error) return out + " (配置違反 " + error.error().text() + ")";
		const auto code = registry.error_of(error->code);
		out += " code=" + number_text(error->code) + " " + std::string(code ? ana::name_of(*code) : "(未割り当て)");
		//message は相手の文。資格が紛れていても出さないように長さだけにする
		return out + (error->retryable ? " retryable" : "") + " message=(" + bytes(error->message) + ") diagnostics=(" + bytes(error->diagnostics) + ")";
	}
	if (frame.kind == FrameKind::response) out += " body=(" + bytes(frame.body) + ")";
	return out;
}

} // namespace concordia::ana::wire
