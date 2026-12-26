// Domain: persistence
#include "shared/repo_origin.hpp"

#include <lapilli/text.hpp>

#include <regex>

namespace concordia::shared {

std::string normalize_repo_origin(std::string_view raw) {
	//JS の \w は ASCII の英数字と _ (u フラグ無し)
	static const std::regex ssh(R"(^[A-Za-z0-9_.-]+@[A-Za-z0-9_.-]+:([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+?)(?:\.git)?$)");
	static const std::regex https(R"(^https?://[A-Za-z0-9_.-]+/([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+?)(?:\.git)?/?$)");
	const std::string s = lapilli::text::js_trim(raw);
	if (s.empty()) return s;
	std::smatch m;
	if (std::regex_match(s, m, ssh)) return m[1].str();
	if (std::regex_match(s, m, https)) return m[1].str();
	return s;
}

} // namespace concordia::shared
