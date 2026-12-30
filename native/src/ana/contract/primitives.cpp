// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 4. 契約の版
#include "ana/contract/primitives.hpp"

#include "shared/iso_time.hpp"

#include <algorithm>
#include <charconv>

namespace concordia::ana {

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }
bool lower(char c) { return c >= 'a' && c <= 'z'; }
bool upper(char c) { return c >= 'A' && c <= 'Z'; }
bool lower_hex(std::string_view text) {
	return std::ranges::all_of(text, [](char c) { return digit(c) || (c >= 'a' && c <= 'f'); });
}

} // namespace

bool is_id(std::string_view text) {
	if (text.empty() || text.size() > 96) return false;
	if (!digit(text[0]) && !lower(text[0]) && !upper(text[0])) return false;
	return std::ranges::all_of(text, [](char c) { return digit(c) || lower(c) || upper(c) || c == '.' || c == '_' || c == '-'; });
}

bool is_name(std::string_view text) {
	if (text.empty() || text.size() > 48 || !lower(text[0])) return false;
	return std::ranges::all_of(text, [](char c) { return digit(c) || lower(c) || c == '-'; });
}

bool is_subject(std::string_view text) {
	std::size_t parts = 0;
	std::size_t at = 0;
	while (true) {
		const std::size_t dot = text.find('.', at);
		if (!is_name(text.substr(at, dot == std::string_view::npos ? dot : dot - at))) return false;
		++parts;
		if (dot == std::string_view::npos) break;
		at = dot + 1;
	}
	return parts >= 2 && parts <= 4;
}

bool is_hash(std::string_view text) { return text.size() == 64 && lower_hex(text); }
bool is_commit(std::string_view text) { return (text.size() == 40 || text.size() == 64) && lower_hex(text); }

bool is_utf8(std::string_view text) {
	std::size_t i = 0;
	while (i < text.size()) {
		const auto lead = static_cast<unsigned char>(text[i]);
		std::size_t extra = 0;
		std::uint32_t point = 0;
		if (lead < 0x80) {
			++i;
			continue;
		}
		if (lead >= 0xC2 && lead <= 0xDF) {
			extra = 1;
			point = lead & 0x1Fu;
		} else if (lead >= 0xE0 && lead <= 0xEF) {
			extra = 2;
			point = lead & 0x0Fu;
		} else if (lead >= 0xF0 && lead <= 0xF4) {
			extra = 3;
			point = lead & 0x07u;
		} else {
			return false;
		}
		if (i + extra >= text.size()) return false;
		for (std::size_t k = 1; k <= extra; ++k) {
			const auto next = static_cast<unsigned char>(text[i + k]);
			if ((next & 0xC0u) != 0x80u) return false;
			point = (point << 6) | (next & 0x3Fu);
		}
		//過長表現・サロゲート・範囲外
		if ((extra == 2 && point < 0x800) || (extra == 3 && point < 0x10000) || (point >= 0xD800 && point <= 0xDFFF) || point > 0x10FFFF) return false;
		i += extra + 1;
	}
	return true;
}

bool is_text(std::string_view text) {
	if (text.empty() || text.size() > kMaxTextBytes || !is_utf8(text)) return false;
	return std::ranges::none_of(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}

std::optional<std::int64_t> parse_time(std::string_view text) {
	if (text.size() != 24 || text[10] != 'T' || text[19] != '.' || text[23] != 'Z') return std::nullopt;
	const auto ms = shared::parse_iso_ms(text);
	//書き戻して同じ文字列になるものだけ (2 月 30 日や 24 時の読み替えを受けない)
	if (!ms || shared::format_iso_ms(*ms) != text) return std::nullopt;
	return ms;
}

std::string format_time(std::int64_t epoch_ms) { return shared::format_iso_ms(epoch_ms); }

std::string Version::text() const {
	return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

std::optional<Version> parse_version(std::string_view text) {
	std::uint16_t parts[3] = {};
	const char* at = text.data();
	const char* end = text.data() + text.size();
	for (int i = 0; i < 3; ++i) {
		if (at == end || !digit(*at) || (*at == '0' && at + 1 != end && digit(at[1]))) return std::nullopt;
		const auto [next, code] = std::from_chars(at, end, parts[i]);
		if (code != std::errc()) return std::nullopt;
		at = next;
		if (i < 2) {
			if (at == end || *at != '.') return std::nullopt;
			++at;
		}
	}
	if (at != end || parts[0] == 0) return std::nullopt;
	return Version{parts[0], parts[1], parts[2]};
}

std::string index_path(std::string_view path, std::size_t index) {
	return std::string(path) + "[" + std::to_string(index) + "]";
}

ObjectReader::ObjectReader(const Json& value, std::string path, std::initializer_list<std::string_view> allowed) : path_(std::move(path)) {
	if (!value.is_object()) {
		error_ = ContractError{path_, "map が要る"};
		return;
	}
	value_ = &value;
	for (const auto& item : value.items()) {
		if (std::ranges::find(allowed, std::string_view(item.key())) == allowed.end()) {
			error_ = ContractError{path_ + "." + item.key(), "知らないキー"};
			return;
		}
	}
}

void ObjectReader::fail(std::string_view key, std::string message) {
	if (!error_) error_ = ContractError{at(key), std::move(message)};
}
void ObjectReader::fail_here(std::string message) {
	if (!error_) error_ = ContractError{path_, std::move(message)};
}
void ObjectReader::adopt(const ContractError& error) {
	if (!error_) error_ = error;
}

bool ObjectReader::has(std::string_view key) const { return value_ != nullptr && value_->contains(key); }

const Json* ObjectReader::optional_member(std::string_view key) {
	if (value_ == nullptr) return nullptr;
	const auto found = value_->find(key);
	if (found == value_->end()) return nullptr;
	if (found->is_null()) {
		fail(key, "null は使わない (無いときはキーを省く)");
		return nullptr;
	}
	return &*found;
}

const Json* ObjectReader::member(std::string_view key) {
	const Json* found = optional_member(key);
	if (found == nullptr) fail(key, "必須");
	return found;
}

std::string ObjectReader::string_of(std::string_view key, bool (*valid)(std::string_view), const char* expected) {
	const Json* found = member(key);
	if (found == nullptr) return {};
	if (!found->is_string() || !valid(found->get_ref<const std::string&>())) {
		fail(key, std::string(expected) + " の形でない");
		return {};
	}
	return found->get<std::string>();
}

std::string ObjectReader::id(std::string_view key) { return string_of(key, is_id, "Id"); }
std::string ObjectReader::name(std::string_view key) { return string_of(key, is_name, "Name"); }
std::string ObjectReader::subject(std::string_view key) { return string_of(key, is_subject, "Subject"); }
std::string ObjectReader::hash(std::string_view key) { return string_of(key, is_hash, "Hash"); }
std::string ObjectReader::commit(std::string_view key) { return string_of(key, is_commit, "Commit"); }
std::string ObjectReader::text(std::string_view key) { return string_of(key, is_text, "Text"); }
std::string ObjectReader::time(std::string_view key) {
	return string_of(key, [](std::string_view t) { return parse_time(t).has_value(); }, "Time");
}

Version ObjectReader::version(std::string_view key) {
	const std::string raw = string_of(key, [](std::string_view t) { return parse_version(t).has_value(); }, "Version");
	return parse_version(raw).value_or(Version{});
}

bool ObjectReader::boolean(std::string_view key) {
	const Json* found = member(key);
	if (found == nullptr) return false;
	if (!found->is_boolean()) {
		fail(key, "true / false が要る");
		return false;
	}
	return found->get<bool>();
}

std::int64_t ObjectReader::integer(std::string_view key, std::int64_t min, std::int64_t max) {
	const Json* found = member(key);
	if (found == nullptr) return min;
	if (!found->is_number_integer() || (found->is_number_unsigned() && found->get<std::uint64_t>() > static_cast<std::uint64_t>(kMaxSafeInteger))) {
		fail(key, "整数が要る");
		return min;
	}
	const auto value = found->get<std::int64_t>();
	if (value < min || value > max) {
		fail(key, std::to_string(min) + "〜" + std::to_string(max) + " の整数が要る");
		return min;
	}
	return value;
}

std::optional<std::string> ObjectReader::optional_id(std::string_view key) {
	return optional_member(key) ? std::optional(id(key)) : std::nullopt;
}
std::optional<std::string> ObjectReader::optional_name(std::string_view key) {
	return optional_member(key) ? std::optional(name(key)) : std::nullopt;
}
std::optional<std::string> ObjectReader::optional_text(std::string_view key) {
	return optional_member(key) ? std::optional(text(key)) : std::nullopt;
}
std::optional<std::string> ObjectReader::optional_time(std::string_view key) {
	return optional_member(key) ? std::optional(time(key)) : std::nullopt;
}
std::optional<std::int64_t> ObjectReader::optional_integer(std::string_view key, std::int64_t min, std::int64_t max) {
	return optional_member(key) ? std::optional(integer(key, min, max)) : std::nullopt;
}

std::string ObjectReader::one_of(std::string_view key, std::initializer_list<std::string_view> values) {
	const Json* found = member(key);
	if (found == nullptr) return {};
	if (found->is_string()) {
		const auto& text = found->get_ref<const std::string&>();
		if (std::ranges::find(values, std::string_view(text)) != values.end()) return text;
	}
	std::string expected;
	for (const auto value : values) expected += (expected.empty() ? "" : " / ") + std::string(value);
	fail(key, expected + " のどれか");
	return {};
}

const Json* ObjectReader::array(std::string_view key, std::size_t min, std::size_t max) {
	const Json* found = member(key);
	if (found == nullptr) return nullptr;
	if (!found->is_array() || found->size() < min || found->size() > max) {
		fail(key, std::to_string(min) + "〜" + std::to_string(max) + " 件の配列が要る");
		return nullptr;
	}
	return found;
}

} // namespace concordia::ana
