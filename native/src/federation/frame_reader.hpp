// Domain: federation
// 連合のフレームの欄を読む道具 (protocol.cpp と chat_frames.cpp が使う)。
// 誤りの文には欄の道と種類だけを書き、値は書かない (記録に本文を出さないため)。
// Thread-safety: 状態を持たない (Reader は渡された値を見るだけ)。
#pragma once
#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace concordia::federation::frame_reader {

using lapilli::Json;

inline constexpr double kMaxSafeInteger = 9007199254740991.0;

struct Error : std::runtime_error {
	using std::runtime_error::runtime_error;
};

[[noreturn]] inline void fail(const std::string& message) { throw Error(message); }

//JS の数値として整数か (1.0 も整数)
inline std::optional<std::int64_t> as_integer(const Json& value) {
	if (value.is_number_integer()) return value.get<std::int64_t>();
	if (value.is_number_unsigned()) {
		const auto u = value.get<std::uint64_t>();
		if (u > static_cast<std::uint64_t>(kMaxSafeInteger)) return std::nullopt;
		return static_cast<std::int64_t>(u);
	}
	if (value.is_number_float()) {
		const double d = value.get<double>();
		if (!std::isfinite(d) || std::floor(d) != d || std::fabs(d) > kMaxSafeInteger) return std::nullopt;
		return static_cast<std::int64_t>(d);
	}
	return std::nullopt;
}

//フィールドを読む。passthrough (余分なキーは読まない) と strict (余分なキーで失敗) を選べる
class Reader {
public:
	Reader(const Json& object, std::string path) : object_(object), path_(std::move(path)) {
		if (!object_.is_object()) fail(path_ + ": object expected");
	}

	void strict(const std::set<std::string>& allowed) const {
		for (const auto& item : object_.items()) {
			if (!allowed.count(item.key())) fail(path_ + ": unrecognized key " + item.key());
		}
	}

	const Json* find(const std::string& key) const {
		const auto it = object_.find(key);
		return it == object_.end() ? nullptr : &*it;
	}

	const Json& need(const std::string& key) const {
		const Json* value = find(key);
		if (!value) fail(at(key) + ": required");
		return *value;
	}

	std::string string(const std::string& key, std::size_t min, std::size_t max) const { return string_of(need(key), at(key), min, max); }

	std::optional<std::string> optional_string(const std::string& key, std::size_t max) const {
		const Json* value = find(key);
		if (!value) return std::nullopt;
		return string_of(*value, at(key), 0, max);
	}

	std::int64_t integer(const std::string& key, std::int64_t min, std::int64_t max) const {
		const auto value = as_integer(need(key));
		if (!value || *value < min || *value > max) fail(at(key) + ": integer out of range");
		return *value;
	}

	bool boolean(const std::string& key) const {
		const Json& value = need(key);
		if (!value.is_boolean()) fail(at(key) + ": boolean expected");
		return value.get<bool>();
	}

	template <typename E, typename P>
	E enumeration(const std::string& key, P parse) const {
		const auto text = string(key, 0, 200);
		const auto value = parse(text);
		if (!value) fail(at(key) + ": invalid enum value");
		return *value;
	}

	std::vector<std::string> strings(const std::string& key, std::size_t min_items, std::size_t max_items, std::size_t min, std::size_t max) const {
		const Json& value = need(key);
		if (!value.is_array() || value.size() < min_items || value.size() > max_items) fail(at(key) + ": array size out of range");
		std::vector<std::string> out;
		for (std::size_t i = 0; i < value.size(); ++i) out.push_back(string_of(value[i], at(key) + "[" + std::to_string(i) + "]", min, max));
		return out;
	}

	std::string at(const std::string& key) const { return path_.empty() ? key : path_ + "." + key; }

private:
	static std::string string_of(const Json& value, const std::string& where, std::size_t min, std::size_t max) {
		if (!value.is_string()) fail(where + ": string expected");
		auto text = value.get<std::string>();
		const auto length = lapilli::text::js_length(text);
		if (length < min || length > max) fail(where + ": length out of range");
		return text;
	}

	const Json& object_;
	std::string path_;
};

} // namespace concordia::federation::frame_reader
