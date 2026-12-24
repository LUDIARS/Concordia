// Domain: nexus-intake
#include "nexus/secret_shapes.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <string>

namespace concordia::nexus {

namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_key_char(char c) { return is_digit(c) || is_letter(c) || std::string_view("_-./+=~").find(c) != std::string_view::npos; }

struct Run {
	std::size_t length = 0;
	bool digit = false;
	bool letter = false;
};
//at から続く鍵の文字の並び
Run key_run(std::string_view s, std::size_t at) {
	Run run;
	while (at + run.length < s.size() && is_key_char(s[at + run.length])) {
		run.digit = run.digit || is_digit(s[at + run.length]);
		run.letter = run.letter || is_letter(s[at + run.length]);
		++run.length;
	}
	return run;
}

struct Prefix {
	std::string_view text;
	std::size_t min;	//頭の後ろに要る長さ
};
//数字を含む並びだけを見る (言葉をつないだ名前を鍵と間違えない)
constexpr std::array<Prefix, 22> kPrefixes = {{{"sk-", 16}, {"sk_live_", 12}, {"rk_live_", 12}, {"ghp_", 16}, {"gho_", 16}, {"ghu_", 16}, {"ghs_", 16}, {"ghr_", 16}, {"github_pat_", 16},
	{"glpat-", 12}, {"xoxb-", 10}, {"xoxp-", 10}, {"xoxa-", 10}, {"xoxr-", 10}, {"xoxs-", 10}, {"xapp-", 10}, {"xai-", 16}, {"AKIA", 16}, {"ASIA", 16}, {"AIza", 30}, {"ntn_", 20}, {"npm_", 20}}};

bool starts_word(std::string_view s, std::size_t at) { return at == 0 || !(is_digit(s[at - 1]) || is_letter(s[at - 1]) || s[at - 1] == '_' || s[at - 1] == '-'); }

bool has_prefixed_key(std::string_view s) {
	for (const auto& prefix : kPrefixes) {
		for (auto at = s.find(prefix.text); at != std::string_view::npos; at = s.find(prefix.text, at + 1)) {
			if (!starts_word(s, at)) continue;
			const auto run = key_run(s, at + prefix.text.size());
			if (run.length >= prefix.min && run.digit) return true;
		}
	}
	return false;
}

//eyJ… . … . … (3 つの部分がどれも長い)
bool has_jwt(std::string_view s) {
	for (auto at = s.find("eyJ"); at != std::string_view::npos; at = s.find("eyJ", at + 1)) {
		if (!starts_word(s, at)) continue;
		const auto run = s.substr(at, key_run(s, at).length);
		const auto parts = lapilli::text::split(run, '.');
		if (parts.size() >= 3 && std::all_of(parts.begin(), parts.begin() + 3, [](const std::string& part) { return part.size() >= 10; })) return true;
	}
	return false;
}

//https://名前:合い言葉@… と、投稿できる webhook の URL
bool has_url_secret(std::string_view s) {
	for (auto at = s.find("://"); at != std::string_view::npos; at = s.find("://", at + 3)) {
		const auto rest = s.substr(at + 3);
		const auto host = rest.substr(0, rest.find_first_of("/ \t\n\"'`<>)?#"));
		const auto mark = host.rfind('@');
		const auto colon = host.find(':');
		//<password> のような書き方の例は上で切れるので当たらない
		if (mark != std::string_view::npos && colon != std::string_view::npos && colon + 1 < mark) return true;
	}
	for (const std::string_view hook : {"hooks.slack.com/services/T", "discord.com/api/webhooks/", "discordapp.com/api/webhooks/"}) {
		for (auto at = s.find(hook); at != std::string_view::npos; at = s.find(hook, at + 1)) {
			if (const auto run = key_run(s, at + hook.size()); run.length >= 30 && run.digit) return true;
		}
	}
	return false;
}

std::size_t skip(std::string_view s, std::size_t at, std::string_view chars) {
	while (at < s.size() && chars.find(s[at]) != std::string_view::npos) ++at;
	return at;
}

//「token: 値」「password="値"」「Bearer 値」のうち、値が 20 文字以上で英字と数字の混じった物
bool has_assigned_key(std::string_view original) {
	const auto s = lapilli::text::ascii_lower(original);
	const auto long_value = [&](std::size_t at) {
		const auto run = key_run(s, at);
		return run.length >= 20 && run.digit && run.letter;
	};
	for (const std::string_view word : {"api_key", "api-key", "apikey", "token", "secret", "password", "passwd", "access_key", "private_key"}) {
		for (auto at = s.find(word); at != std::string::npos; at = s.find(word, at + 1)) {
			auto next = skip(s, at + word.size(), "\"'` \t");
			if (next >= s.size() || (s[next] != ':' && s[next] != '=')) continue;
			next = skip(s, next + 1, "\"'` \t");
			if (long_value(next)) return true;
		}
	}
	for (auto at = s.find("bearer "); at != std::string::npos; at = s.find("bearer ", at + 1)) {
		if (long_value(skip(s, at + 7, " "))) return true;
	}
	return false;
}

} // namespace

std::optional<std::string_view> find_secret_shape(std::string_view text) {
	if (const auto pem = text.find("-----BEGIN "); pem != std::string_view::npos && text.find("PRIVATE KEY-----", pem) != std::string_view::npos) return "private key";
	if (has_prefixed_key(text)) return "API key";
	if (has_jwt(text)) return "JWT";
	if (has_url_secret(text)) return "URL with a credential";
	if (has_assigned_key(text)) return "assigned credential";
	return std::nullopt;
}

} // namespace concordia::nexus
