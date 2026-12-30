// Domain: knowledge-flow
#include "knowledge/article.hpp"

#include "desk/policy.hpp"
#include "org/store.hpp"
#include "shared/unicode.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>
#include <string_view>

namespace concordia::knowledge {

using lapilli::text::ascii_lower;
using lapilli::text::js_trim;

namespace {

bool is_space(char32_t c) { return desk::is_js_space(c); }

const Json* member(const Json& value, const char* key) {
	if (!value.is_object()) return nullptr;
	const auto found = value.find(key);
	return found == value.end() || found->is_null() ? nullptr : &*found;
}

//https?:// の長さ (大小を問わない)。違えば 0
std::size_t scheme_at(const std::u32string& text, std::size_t at) {
	static constexpr std::u32string_view kHttp = U"http";
	if (at + kHttp.size() > text.size()) return 0;
	for (std::size_t i = 0; i < kHttp.size(); ++i) {
		const auto c = text[at + i];
		if ((c >= U'A' && c <= U'Z' ? c + 32 : c) != kHttp[i]) return 0;
	}
	auto end = at + kHttp.size();
	if (end < text.size() && (text[end] == U's' || text[end] == U'S')) ++end;
	return text.compare(end, 3, U"://") == 0 ? end + 3 - at : 0;
}

std::string replace_all(std::string text, std::string_view from, std::string_view to) {
	for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
	return text;
}

bool digits(std::string_view text, std::size_t min, std::size_t max) {
	return text.size() >= min && text.size() <= max && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool slack_id(std::string_view text, std::string_view heads) {
	return text.size() >= 2 && heads.find(text[0]) != std::string_view::npos &&
		std::all_of(text.begin() + 1, text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'); });
}

struct Command {
	bool add = false;
	std::string rest;	//登録・解除の後ろ
};
std::optional<Command> watch_command(const std::string& content) {
	constexpr std::string_view kName = "ナレッジ監視";
	if (!content.starts_with(kName)) return std::nullopt;
	const auto rest = content.substr(kName.size());
	const auto word = lapilli::text::js_trim_start(rest);
	if (word.size() == rest.size()) return std::nullopt;
	for (const std::string_view action : {"登録", "解除"}) {
		if (!word.starts_with(action)) continue;
		const auto tail = word.substr(action.size());
		if (tail.empty() || lapilli::text::js_trim_start(tail).size() < tail.size()) return Command{action == "登録", tail};
	}
	return std::nullopt;
}

struct Range {
	char32_t first;
	char32_t last;
};
//Unicode の Script=Han と Script=Katakana
constexpr std::array<Range, 21> kHan = {{{0x2E80, 0x2E99}, {0x2E9B, 0x2EF3}, {0x2F00, 0x2FD5}, {0x3005, 0x3005}, {0x3007, 0x3007}, {0x3021, 0x3029}, {0x3038, 0x303B}, {0x3400, 0x4DBF},
	{0x4E00, 0x9FFF}, {0xF900, 0xFA6D}, {0xFA70, 0xFAD9}, {0x16FE2, 0x16FE3}, {0x16FF0, 0x16FF6}, {0x20000, 0x2A6DF}, {0x2A700, 0x2B81D}, {0x2B820, 0x2CEAD}, {0x2CEB0, 0x2EBE0},
	{0x2EBF0, 0x2EE5D}, {0x2F800, 0x2FA1D}, {0x30000, 0x3134A}, {0x31350, 0x33479}}};
constexpr std::array<Range, 14> kKatakana = {{{0x30A1, 0x30FA}, {0x30FD, 0x30FF}, {0x31F0, 0x31FF}, {0x32D0, 0x32FE}, {0x3300, 0x3357}, {0xFF66, 0xFF6F}, {0xFF71, 0xFF9D},
	{0x1AFF0, 0x1AFF3}, {0x1AFF5, 0x1AFFB}, {0x1AFFD, 0x1AFFE}, {0x1B000, 0x1B000}, {0x1B120, 0x1B122}, {0x1B155, 0x1B155}, {0x1B164, 0x1B167}}};
template <std::size_t N>
bool in(const std::array<Range, N>& table, char32_t c) {
	return std::any_of(table.begin(), table.end(), [c](const Range& r) { return c >= r.first && c <= r.last; });
}

} // namespace

Page to_page(std::string url, std::string title, std::string text, std::string fetched_at) {
	auto hash = lapilli::crypto::sha256_hex(text);
	return {std::move(url), std::move(title), std::move(text), std::move(hash), std::move(fetched_at)};
}
Page titled_page(const std::string& url, const std::string& title, std::string text, std::string fetched_at) {
	auto name = lapilli::text::js_trim(title);
	if (name.empty()) name = lapilli::text::split(text, '\n').front();
	return to_page(url, lapilli::text::js_slice(name, 0, 200), std::move(text), std::move(fetched_at));
}
Json page_json(const Page& page) { return Json{{"url", page.url}, {"title", page.title}, {"text", page.text}, {"fetchedAt", page.fetched_at}, {"hash", page.hash}}; }
Page read_page_json(const Json& value) {
	const auto at = [&](const char* key) { return org::text_of(value, key).value_or(""); };
	return {at("url"), at("title"), at("text"), at("hash"), at("fetchedAt")};
}

std::vector<std::string> article_links(const std::string& source) {
	std::vector<std::string> out;
	const auto add = [&](std::u32string_view found) {
		auto url = lapilli::url::parse(replace_all(shared::from_code_points(found), "&amp;", "&"));
		if (!url || !url->username.empty() || !url->password.empty()) return;
		url->hash.clear();
		if (auto href = url->href(); std::find(out.begin(), out.end(), href) == out.end()) out.push_back(std::move(href));
	};
	const auto text = shared::to_code_points(source);
	const std::u32string_view view(text);
	for (std::size_t at = 0; at < text.size();) {
		//<https://…|見せる文>
		if (text[at] == U'<') {
			if (const auto head = scheme_at(text, at + 1)) {
				auto end = at + 1 + head;
				while (end < text.size() && text[end] != U'>' && text[end] != U'|' && !is_space(text[end])) ++end;
				const bool named = end < text.size() && text[end] == U'|';
				const auto close = named ? text.find(U'>', end) : end;
				if (end > at + 1 + head && close != std::u32string::npos && close < text.size() && text[close] == U'>') {
					add(view.substr(at + 1, end - at - 1));
					at = close + 1;
					continue;
				}
			}
		}
		if (const auto head = scheme_at(text, at)) {
			auto end = at + head;
			while (end < text.size() && text[end] != U'<' && text[end] != U'>' && !is_space(text[end])) ++end;
			if (end > at + head) {
				add(view.substr(at, end - at));
				at = end;
				continue;
			}
		}
		++at;
	}
	return out;
}

std::optional<Submission> article_submission(const Json& event, const std::optional<std::string>& bot_user) {
	const auto subtype = org::text_of(event, "subtype").value_or("");
	const bool edited = subtype == "message_changed";
	if (!subtype.empty() && !edited && subtype != "thread_broadcast") return std::nullopt;
	const auto* message = edited ? member(event, "message") : &event;
	if (!message) return std::nullopt;
	const auto at = [&](const char* key) { return org::text_of(*message, key).value_or(""); };
	if (at("ts").empty() || !at("bot_id").empty() || at("user").empty() || at("user") == bot_user) return std::nullopt;
	Submission out{at("ts"), org::text_of(*message, "thread_ts").value_or(at("ts")), article_links(at("text"))};
	if (const auto* previous = edited ? member(event, "previous_message") : nullptr) {
		const auto before = article_links(org::text_of(*previous, "text").value_or(""));
		std::erase_if(out.urls, [&](const std::string& url) { return std::find(before.begin(), before.end(), url) != before.end(); });
	}
	return out;
}

std::optional<WatchTarget> parse_watch_target(const std::string& input) {
	auto text = js_trim(input);
	const auto cut = [&](std::string_view head) {
		if (!text.starts_with(head)) return false;
		text.erase(0, head.size());
		return true;
	};
	const bool discord = cut("https://discord.com/channels/") || cut("https://www.discord.com/channels/");
	if (!discord) cut("https://app.slack.com/client/");
	if (text.ends_with('/')) text.pop_back();
	const auto slash = text.find('/');
	if (slash == std::string::npos) return std::nullopt;
	WatchTarget out{discord ? "discord" : "slack", text.substr(0, slash), text.substr(slash + 1)};
	const bool valid = discord ? digits(out.team, 17, 20) && digits(out.channel, 17, 20) : slack_id(out.team, "T") && slack_id(out.channel, "CG");
	return valid ? std::optional(out) : std::nullopt;
}

std::optional<WatchCommand> parse_watch_command(const std::string& content) {
	const auto found = watch_command(content);
	if (!found) return std::nullopt;
	const auto link = js_trim(found->rest);
	for (const auto c : shared::to_code_points(link)) {
		if (is_space(c)) return std::nullopt;	//リンクは 1 つだけ
	}
	return WatchCommand{found->add, link.empty() ? std::nullopt : std::optional(link)};
}

bool is_watch_command(const std::string& content) { return watch_command(content).has_value(); }

std::optional<std::string> notion_page_of(const std::string& value) {
	const auto url = lapilli::url::parse(value);
	if (!url || url->protocol != "https:" || !url->username.empty() || !url->password.empty() || !url->port.empty()) return std::nullopt;
	const auto host = ascii_lower(url->hostname);
	if (host != "notion.so" && host != "www.notion.so" && !host.ends_with(".notion.site")) return std::nullopt;
	//道と問い合わせの中の、最初の 8-4-4-4-12 桁の 16 進
	const auto text = ascii_lower(url->pathname + url->search);
	const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
	for (std::size_t start = 0; start < text.size(); ++start) {
		std::string id;
		auto at = start;
		for (const std::size_t part : {8, 4, 4, 4, 12}) {
			if (!id.empty() && at < text.size() && text[at] == '-') ++at;
			std::size_t taken = 0;
			while (taken < part && at < text.size() && hex(text[at])) id += text[at++], ++taken;
			if (taken < part) break;
		}
		if (id.size() == 32) return id;
	}
	return std::nullopt;
}

bool is_x_url(const std::string& value) {
	const auto url = lapilli::url::parse(value);
	if (!url) return false;
	const auto host = ascii_lower(url->hostname);
	for (const std::string_view name : {"x.com", "twitter.com"}) {
		if (host == name || host.ends_with("." + std::string(name))) return true;
	}
	return false;
}

std::vector<std::string> comparison_terms(const std::string& source) {
	const auto text = shared::to_code_points(shared::unicode_lower(source));
	const auto run = [&](std::size_t at, std::size_t max, const auto& matches) {
		auto end = at;
		while (end < text.size() && end - at < max && matches(text[end])) ++end;
		return end - at;
	};
	std::vector<std::string> out;
	for (std::size_t at = 0; at < text.size();) {
		auto length = run(at, text.size(), [](char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9'); });
		if (length < 2) length = run(at, 5, [](char32_t c) { return in(kHan, c); });
		if (length < 2) length = run(at, text.size(), [](char32_t c) { return in(kKatakana, c); });
		if (length < 2) {
			++at;
			continue;
		}
		if (auto term = shared::from_code_points(std::u32string_view(text).substr(at, length)); std::find(out.begin(), out.end(), term) == out.end()) out.push_back(std::move(term));
		at += length;
	}
	return out;
}

} // namespace concordia::knowledge
