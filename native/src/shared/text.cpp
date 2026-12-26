// Domain: persistence
#include "shared/text.hpp"

#include <lapilli/crypto.hpp>

#include <cstdint>
#include <vector>

namespace concordia::shared {

namespace {

//UTF-8 の 1 コードポイント分を読む (入力は正しい UTF-8)
std::size_t next_codepoint(std::string_view text, std::size_t at, char32_t& out) {
	const auto lead = static_cast<unsigned char>(text[at]);
	std::size_t length = 1;
	char32_t value = lead;
	if (lead >= 0xF0) {
		length = 4;
		value = lead & 0x07;
	} else if (lead >= 0xE0) {
		length = 3;
		value = lead & 0x0F;
	} else if (lead >= 0xC0) {
		length = 2;
		value = lead & 0x1F;
	}
	if (at + length > text.size()) length = text.size() - at;
	for (std::size_t i = 1; i < length; ++i) value = (value << 6) | (static_cast<unsigned char>(text[at + i]) & 0x3F);
	out = value;
	return length;
}

//JS の \s (WhiteSpace と LineTerminator)
bool is_js_space(char32_t c) {
	switch (c) {
	case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x20:
	case 0xA0: case 0x1680: case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000: case 0xFEFF:
		return true;
	default:
		return c >= 0x2000 && c <= 0x200A;
	}
}

} // namespace

std::string clip_text(std::string_view text, std::size_t max) {
	//コードポイントごとの切れ目 (空白は 1 つにまとめ、前後は落とす)
	std::vector<std::string_view> chars;
	bool pending_space = false;
	std::size_t at = 0;
	while (at < text.size()) {
		char32_t c = 0;
		const std::size_t length = next_codepoint(text, at, c);
		if (is_js_space(c)) {
			pending_space = !chars.empty();
		} else {
			if (pending_space) chars.push_back(" ");
			pending_space = false;
			chars.push_back(text.substr(at, length));
		}
		at += length;
	}
	std::string out;
	if (chars.size() > max) {
		for (std::size_t i = 0; i + 1 < max; ++i) out += chars[i];
		out += "\xE2\x80\xA6";
		return out;
	}
	for (const auto& c : chars) out += c;
	return out;
}

std::string random_uuid() {
	std::string bytes = lapilli::crypto::random_bytes(16);
	bytes[6] = static_cast<char>((static_cast<unsigned char>(bytes[6]) & 0x0F) | 0x40);
	bytes[8] = static_cast<char>((static_cast<unsigned char>(bytes[8]) & 0x3F) | 0x80);
	static constexpr char hex[] = "0123456789abcdef";
	std::string out;
	out.reserve(36);
	for (std::size_t i = 0; i < 16; ++i) {
		if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
		const auto b = static_cast<unsigned char>(bytes[i]);
		out += hex[b >> 4];
		out += hex[b & 0x0F];
	}
	return out;
}

} // namespace concordia::shared
