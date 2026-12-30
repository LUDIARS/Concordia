// Domain: tooling
#pragma once

// 使い捨ての置き場の道を "<ROOT>" に書き換える。突き合わせの記録は '/' 区切りなので、
// Windows では置き場を含む文字列の区切りも '/' にそろえる。

#include <lapilli/json.hpp>

#include <algorithm>
#include <string>

namespace concordia::test {

inline std::string mask_root(std::string text, std::string root) {
#ifdef _WIN32
	std::string slashed = text;
	std::replace(slashed.begin(), slashed.end(), '\\', '/');
	std::replace(root.begin(), root.end(), '\\', '/');
	if (slashed.find(root) == std::string::npos) return text;
	text = std::move(slashed);
#endif
	constexpr char kMark[] = "<ROOT>";
	for (std::size_t at = text.find(root); at != std::string::npos; at = text.find(root, at + sizeof kMark - 1)) text.replace(at, root.size(), kMark);
	return text;
}

inline lapilli::json::Json mask_root(lapilli::json::Json value, const std::string& root) {
	if (value.is_string()) return mask_root(value.get<std::string>(), root);
	if (value.is_structured()) {
		for (auto& item : value) item = mask_root(item, root);
	}
	return value;
}

} // namespace concordia::test
