// Domain: chat-platforms
#include "slack/text.hpp"

#include <regex>

namespace concordia::slack {

namespace {

std::size_t utf8_length(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

std::string ascii_lower(std::string text) {
	for (auto& c : text) {
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	}
	return text;
}

//JS の String#trim に近い (ASCII の空白だけ。Slack の slash の text は ASCII の空白で区切られる)
std::string_view trim(std::string_view text) {
	const auto first = text.find_first_not_of(" \t\r\n\f\v");
	if (first == std::string_view::npos) return {};
	const auto last = text.find_last_not_of(" \t\r\n\f\v");
	return text.substr(first, last - first + 1);
}

} // namespace

std::string truncate_for_slack(std::string_view text, std::size_t max) {
	if (max == 0) return {};
	std::size_t count = 0;
	std::size_t cut = std::string_view::npos;
	for (std::size_t i = 0; i < text.size(); i += utf8_length(static_cast<unsigned char>(text[i]))) {
		if (count == max - 1) cut = i;
		++count;
	}
	if (count <= max) return std::string(text);
	return std::string(text.substr(0, cut)) + "…";
}

std::string sanitize_mentions(std::string_view text) {
	static const std::regex here("<!here>");
	static const std::regex channel("<!channel>");
	static const std::regex everyone("<!everyone>");
	static const std::regex subteam(R"(<!subteam\^[A-Z][A-Z0-9]*(?:\|[^>]*)?>)");
	static const std::regex user("<@([A-Z][A-Z0-9]+)>");
	std::string out = std::regex_replace(std::string(text), here, "@here");
	out = std::regex_replace(out, channel, "@channel");
	out = std::regex_replace(out, everyone, "@everyone");
	out = std::regex_replace(out, subteam, "@group");
	return std::regex_replace(out, user, "@$1");
}

std::string neutralize(std::string_view text) {
	const std::string sanitized = sanitize_mentions(text);
	std::string out;
	out.reserve(sanitized.size());
	for (const char c : sanitized) {
		if (c == '&') out += "&amp;";
		else if (c == '<') out += "&lt;";
		else if (c == '>') out += "&gt;";
		else out += c;
	}
	return out;
}

SlashText parse_slash_text(std::string_view text) {
	const auto t = trim(text);
	if (t.empty()) return {"help", ""};
	const auto sp = t.find(' ');
	if (sp == std::string_view::npos) return {ascii_lower(std::string(t)), ""};
	return {ascii_lower(std::string(t.substr(0, sp))), std::string(trim(t.substr(sp + 1)))};
}

std::string sub_from_co_command(std::string_view command) {
	const auto c = trim(command);
	if (c.rfind("/co-", 0) != 0) return {};
	return ascii_lower(std::string(c.substr(4)));
}

} // namespace concordia::slack
