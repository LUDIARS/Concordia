// Domain: nexus-intake
#include "nexus/report_body.hpp"

#include "shared/iso_time.hpp"

#include <algorithm>

namespace concordia::nexus::body {

void fail(const std::string& message) { throw Invalid{message}; }

Json parse(std::string_view text, std::size_t max_bytes) {
	if (text.size() > max_bytes) fail("body: too large");
	auto parsed = lapilli::json::try_parse(text);
	if (!parsed) fail("body: invalid JSON");
	return std::move(*parsed);
}

void strict(const Json& object, const std::string& path, std::initializer_list<std::string_view> keys) {
	if (!object.is_object()) fail(path + ": expected object");
	for (const auto& [key, value] : object.items()) {
		if (std::find(keys.begin(), keys.end(), key) == keys.end()) fail(path + "." + key + ": unknown key");
	}
}

void schema_version(const Json& object, const std::string& path) {
	const auto it = object.find("schemaVersion");
	if (it == object.end()) fail(path + ".schemaVersion: required");
	if (!it->is_number_integer() || it->get<std::int64_t>() != 1) fail(path + ".schemaVersion: must be 1");
}

std::string text(const Json& object, const std::string& path, const char* key, std::size_t min, std::size_t max) {
	const auto it = object.find(key);
	if (it == object.end()) fail(path + "." + key + ": required");
	if (!it->is_string()) fail(path + "." + key + ": expected string");
	auto value = it->get<std::string>();
	if (value.size() < min || value.size() > max) fail(path + "." + key + ": length must be " + std::to_string(min) + ".." + std::to_string(max));
	for (const unsigned char c : value) {
		if (c < 0x20 && c != '\n' && c != '\t') fail(path + "." + key + ": control characters are not allowed");
	}
	return value;
}

std::optional<std::string> optional_text(const Json& object, const std::string& path, const char* key, std::size_t min, std::size_t max) {
	if (!object.contains(key)) return std::nullopt;
	return text(object, path, key, min, max);
}

std::string token(const Json& object, const std::string& path, const char* key, std::size_t max) {
	auto value = text(object, path, key, 1, max);
	const bool plain = std::all_of(value.begin(), value.end(), [](char c) {
		return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || std::string_view("._:/@[]-").find(c) != std::string_view::npos;
	});
	if (!plain) fail(path + "." + key + ": only letters, digits and ._:/@[]- are allowed");
	return value;
}

std::optional<std::string> optional_token(const Json& object, const std::string& path, const char* key, std::size_t max) {
	if (!object.contains(key)) return std::nullopt;
	return token(object, path, key, max);
}

std::string one_of(const Json& object, const std::string& path, const char* key, std::initializer_list<std::string_view> values) {
	auto value = text(object, path, key, 1, 40);
	if (std::find(values.begin(), values.end(), value) == values.end()) fail(path + "." + key + ": unexpected value");
	return value;
}

std::string iso_time(const Json& object, const std::string& path, const char* key, std::int64_t* ms) {
	auto value = text(object, path, key, 1, 40);
	const auto parsed = shared::parse_iso_ms(value);
	if (!parsed) fail(path + "." + key + ": expected ISO 8601 time with offset");
	if (ms) *ms = *parsed;
	return value;
}

bool boolean(const Json& object, const std::string& path, const char* key) {
	const auto it = object.find(key);
	if (it == object.end()) fail(path + "." + key + ": required");
	if (!it->is_boolean()) fail(path + "." + key + ": expected boolean");
	return it->get<bool>();
}

std::int64_t count(const Json& object, const std::string& path, const char* key, std::int64_t max) {
	const auto it = object.find(key);
	if (it == object.end()) fail(path + "." + key + ": required");
	//int64 に入らない正の数は unsigned で読まれ、get<int64> で負になるので先に比べる
	const bool too_large = it->is_number_unsigned() && it->get<std::uint64_t>() > static_cast<std::uint64_t>(max);
	if (!it->is_number_integer() || too_large || it->get<std::int64_t>() < 0 || it->get<std::int64_t>() > max) {
		fail(path + "." + key + ": expected integer 0.." + std::to_string(max));
	}
	return it->get<std::int64_t>();
}

std::optional<std::int64_t> optional_count(const Json& object, const std::string& path, const char* key, std::int64_t max) {
	if (!object.contains(key)) return std::nullopt;
	return count(object, path, key, max);
}

const Json& array(const Json& object, const std::string& path, const char* key, std::size_t max) {
	const auto it = object.find(key);
	if (it == object.end()) fail(path + "." + key + ": required");
	if (!it->is_array()) fail(path + "." + key + ": expected array");
	if (it->size() > max) fail(path + "." + key + ": at most " + std::to_string(max) + " items");
	return *it;
}

} // namespace concordia::nexus::body
