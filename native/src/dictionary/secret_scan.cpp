// Domain: org-dictionary
#include "dictionary/secret_scan.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::dictionary {

namespace {

bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool upper_or_digit(char c) { return digit(c) || (c >= 'A' && c <= 'Z'); }
bool token_char(char c) { return digit(c) || letter(c) || c == '_' || c == '-'; }
bool secret_char(char c) { return token_char(c) || c == '.' || c == '/' || c == '+' || c == '='; }

std::size_t run(std::string_view s, std::size_t at, bool (*in)(char)) {
	std::size_t length = 0;
	while (at + length < s.size() && in(s[at + length])) ++length;
	return length;
}

struct Prefix {
	std::string_view text;
	std::size_t length;	//続く字の最小の数
	bool (*in)(char);
	const char* reason;
};

constexpr Prefix kPrefixes[] = {
	{"sk-", 20, token_char, "API key (sk-)"},
	{"ghp_", 20, token_char, "GitHub token"},
	{"gho_", 20, token_char, "GitHub token"},
	{"ghu_", 20, token_char, "GitHub token"},
	{"ghs_", 20, token_char, "GitHub token"},
	{"ghr_", 20, token_char, "GitHub token"},
	{"github_pat_", 20, token_char, "GitHub token"},
	{"glpat-", 16, token_char, "GitLab token"},
	{"xoxa-", 10, token_char, "Slack token"},
	{"xoxb-", 10, token_char, "Slack token"},
	{"xoxp-", 10, token_char, "Slack token"},
	{"xoxr-", 10, token_char, "Slack token"},
	{"xoxs-", 10, token_char, "Slack token"},
	{"xapp-", 10, token_char, "Slack token"},
	{"AKIA", 16, upper_or_digit, "AWS access key id"},
	{"ASIA", 16, upper_or_digit, "AWS access key id"},
	{"AIza", 30, token_char, "Google API key"},
	{"hooks.slack.com/services/", 20, secret_char, "Slack webhook URL"},
	{"discord.com/api/webhooks/", 30, secret_char, "Discord webhook URL"},
	{"discordapp.com/api/webhooks/", 30, secret_char, "Discord webhook URL"},
};

//見本の値 (xxxx・****・example など) は断らない
bool looks_real(std::string_view value) {
	const auto has = [&](bool (*in)(char)) { return std::any_of(value.begin(), value.end(), in); };
	if (!has(digit) || !has(letter)) return false;
	std::string seen;
	for (const char c : value) {
		if (seen.find(c) == std::string::npos) seen += c;
	}
	return seen.size() >= 8;
}

std::optional<std::string> prefixed(std::string_view s, std::size_t at) {
	if (at > 0 && token_char(s[at - 1])) return std::nullopt;
	for (const auto& prefix : kPrefixes) {
		if (!s.substr(at).starts_with(prefix.text)) continue;
		const auto begin = at + prefix.text.size();
		const auto length = run(s, begin, prefix.in);
		if (length >= prefix.length && looks_real(s.substr(begin, length))) return prefix.reason;
	}
	return std::nullopt;
}

//eyJ… . eyJ… . 署名
bool jwt(std::string_view s, std::size_t at) {
	if (!s.substr(at).starts_with("eyJ")) return false;
	const auto head = run(s, at, token_char);
	if (head < 12 || !s.substr(at + head).starts_with(".eyJ")) return false;
	const auto body = run(s, at + head + 1, token_char);
	const auto rest = at + head + 1 + body;
	return rest < s.size() && s[rest] == '.' && run(s, rest + 1, token_char) >= 16;
}

bool secret_name(std::string_view name) {
	std::string flat;
	for (const char c : lapilli::text::ascii_lower(name)) {
		if (c != '_' && c != '-') flat += c;
	}
	for (std::string_view tail : {"apikey", "accesskey", "secretkey", "privatekey", "token", "secret", "password", "passwd", "authorization"}) {
		if (flat.ends_with(tail)) return true;
	}
	return false;
}

//名前 [:=] 値。値は引用符の有無を問わない。Authorization は「Bearer 」を飛ばす
bool assigned(std::string_view s, std::size_t at) {
	if (at > 0 && token_char(s[at - 1])) return false;
	const auto name = run(s, at, token_char);
	if (name == 0 || !secret_name(s.substr(at, name))) return false;
	auto next = at + name;
	const auto skip = [&](std::string_view set) {
		while (next < s.size() && set.find(s[next]) != std::string_view::npos) ++next;
	};
	skip("\\\"'` ");
	if (next >= s.size() || (s[next] != ':' && s[next] != '=')) return false;
	++next;
	skip("\\\"'` ");
	if (lapilli::text::ascii_lower(s.substr(next, 7)) == "bearer ") next += 7;
	const auto length = run(s, next, secret_char);
	const auto value = s.substr(next, length);
	//道・URL・関数の名前は値ではない
	if (length < 20 || value.find("//") != std::string_view::npos || value.starts_with("/") || value.starts_with("./")) return false;
	const auto digits = std::count_if(value.begin(), value.end(), digit);
	return digits >= 3 && looks_real(value);
}

} // namespace

std::optional<SecretFinding> find_secret(std::string_view s) {
	std::int64_t line = 1;
	for (std::size_t at = 0; at < s.size(); ++at) {
		if (s[at] == '\n') {
			++line;
			continue;
		}
		if (!token_char(s[at])) continue;
		if (s.substr(at).starts_with("-----BEGIN ")) {
			const auto end = s.find("-----", at + 11);
			if (end != std::string_view::npos && s.substr(at, end - at).ends_with("PRIVATE KEY")) return SecretFinding{"private key", line};
		}
		if (auto reason = prefixed(s, at)) return SecretFinding{std::move(*reason), line};
		if (jwt(s, at)) return SecretFinding{"JSON Web Token", line};
		if (assigned(s, at)) return SecretFinding{"secret-looking value", line};
	}
	return std::nullopt;
}

std::optional<SecretFinding> find_secret(const lapilli::json::Json& value) {
	if (value.is_string()) return find_secret(std::string_view(value.get_ref<const std::string&>()));
	if (value.is_array()) {
		for (const auto& item : value) {
			if (auto found = find_secret(item)) return found;
		}
	}
	if (!value.is_object()) return std::nullopt;
	for (const auto& [key, item] : value.items()) {
		if (auto found = find_secret(item)) return found;
		if (item.is_string() && find_secret(std::string_view(key + "=" + item.get<std::string>()))) return SecretFinding{"secret-looking value", 1};
	}
	return std::nullopt;
}

} // namespace concordia::dictionary
