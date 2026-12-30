// Domain: persistence
// @spec Concordia の C++ 化 (新しい役割に合わせて) / 3. 突き合わせ
// 資格情報らしき文字列を伏せる (P7i)。説明は redact.hpp。
#include "shared/redact.hpp"

#include "desk/policy.hpp"

#include <array>
#include <vector>

namespace concordia::shared {

namespace {

//UTF-8 の 1 文字を読む (壊れたバイトは 1 バイトの U+FFFD として進める)
char32_t decode_at(std::string_view s, std::size_t i, std::size_t& length) {
	const auto c = static_cast<unsigned char>(s[i]);
	std::size_t need = 0;
	char32_t value = 0;
	if (c < 0x80) {
		length = 1;
		return c;
	}
	if ((c & 0xe0) == 0xc0) {
		need = 1;
		value = c & 0x1f;
	} else if ((c & 0xf0) == 0xe0) {
		need = 2;
		value = c & 0x0f;
	} else if ((c & 0xf8) == 0xf0) {
		need = 3;
		value = c & 0x07;
	} else {
		length = 1;
		return 0xfffd;
	}
	if (i + need >= s.size()) {
		length = 1;
		return 0xfffd;
	}
	for (std::size_t k = 1; k <= need; ++k) {
		const auto next = static_cast<unsigned char>(s[i + k]);
		if ((next & 0xc0) != 0x80) {
			length = 1;
			return 0xfffd;
		}
		value = (value << 6) | (next & 0x3f);
	}
	length = need + 1;
	return value;
}

//JS の \s 1 文字ならその長さ、違えば 0
std::size_t space_length(std::string_view s, std::size_t i) {
	if (i >= s.size()) return 0;
	std::size_t length = 1;
	const auto c = decode_at(s, i, length);
	return desk::is_js_space(c) ? length : 0;
}

std::size_t skip_spaces(std::string_view s, std::size_t i) {
	while (const auto length = space_length(s, i)) i += length;
	return i;
}

//\S+ の終わり (i が空白か末尾なら i のまま)
std::size_t non_space_end(std::string_view s, std::size_t i) {
	while (i < s.size() && space_length(s, i) == 0) {
		std::size_t length = 1;
		decode_at(s, i, length);
		i += length;
	}
	return i;
}

bool is_word(char c) {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}
bool is_class(char c) { return is_word(c) || c == '-'; }

//\b (前後の片方だけが語の文字)
bool boundary(std::string_view s, std::size_t i) {
	const bool before = i > 0 && is_word(s[i - 1]);
	const bool after = i < s.size() && is_word(s[i]);
	return before != after;
}

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

//鍵の語の形。'|' は [_-]? (区切りがあってもなくてもよい)
constexpr std::array<std::string_view, 7> kKeywords = {"api|key", "access|token", "secret|access|key", "client|secret", "token", "secret", "password"};
//--name value の形で伏せる語 (secret_access_key を含まない)
constexpr std::array<std::string_view, 6> kFlagKeywords = {"api|key", "access|token", "client|secret", "token", "secret", "password"};
constexpr std::size_t kLongestKeyword = 17;	//secret_access_key

//pos から pattern に当たる終わりの位置を集める (大文字小文字を区別しない)
void match_pattern(std::string_view s, std::size_t pos, std::string_view pattern, std::vector<std::size_t>& ends) {
	if (pattern.empty()) {
		ends.push_back(pos);
		return;
	}
	if (pattern[0] == '|') {
		if (pos < s.size() && (s[pos] == '_' || s[pos] == '-')) match_pattern(s, pos + 1, pattern.substr(1), ends);
		match_pattern(s, pos, pattern.substr(1), ends);
		return;
	}
	if (pos < s.size() && lower(s[pos]) == pattern[0]) match_pattern(s, pos + 1, pattern.substr(1), ends);
}

template <std::size_t N>
bool exact_keyword(std::string_view s, std::size_t begin, std::size_t end, const std::array<std::string_view, N>& keywords) {
	const auto limited = s.substr(0, end);
	for (const auto pattern : keywords) {
		std::vector<std::size_t> ends;
		match_pattern(limited, begin, pattern, ends);
		for (const auto e : ends) {
			if (e == end) return true;
		}
	}
	return false;
}

//[begin, end) が鍵の語で終わるか (語は begin より後ろから始まる)
bool ends_with_keyword(std::string_view s, std::size_t begin, std::size_t end) {
	for (std::size_t length = 1; length <= kLongestKeyword && length <= end - begin; ++length) {
		if (exact_keyword(s, end - length, end, kKeywords)) return true;
	}
	return false;
}

//"..." | '...' | \S+ の終わり (v は空白でない位置)。当たらなければ npos
std::size_t value_end(std::string_view s, std::size_t v) {
	if (v >= s.size()) return std::string_view::npos;
	if (s[v] == '"' || s[v] == '\'') {
		const auto close = s.find(s[v], v + 1);
		if (close != std::string_view::npos) return close + 1;
	}
	const auto end = non_space_end(s, v);
	return end > v ? end : std::string_view::npos;
}

//("<語>"\s*:\s*)"(?:[^"\\]|\\[\s\S])*"
std::string pass_json(std::string_view s) {
	std::string out;
	std::size_t last = 0;
	std::size_t i = 0;
	while (i < s.size()) {
		if (s[i] == '"') {
			std::size_t j = i + 1;
			while (j < s.size() && is_class(s[j])) ++j;
			if (j < s.size() && s[j] == '"' && ends_with_keyword(s, i + 1, j)) {
				std::size_t k = skip_spaces(s, j + 1);
				if (k < s.size() && s[k] == ':') {
					k = skip_spaces(s, k + 1);
					if (k < s.size() && s[k] == '"') {
						std::size_t v = k + 1;
						bool closed = false;
						while (v < s.size()) {
							if (s[v] == '"') {
								closed = true;
								break;
							}
							if (s[v] == '\\') {
								if (v + 1 >= s.size()) break;
								v += 2;
								continue;
							}
							++v;
						}
						if (closed) {
							out.append(s.substr(last, k - last));
							out += "\"[REDACTED]\"";
							last = i = v + 1;
							continue;
						}
					}
				}
			}
		}
		++i;
	}
	out.append(s.substr(last));
	return out;
}

//\bBearer\s+\S+ (大文字小文字を区別しない)
std::string pass_bearer(std::string_view s) {
	static constexpr std::string_view kWord = "bearer";
	std::string out;
	std::size_t last = 0;
	std::size_t i = 0;
	while (i < s.size()) {
		if (lower(s[i]) == 'b' && boundary(s, i) && i + kWord.size() <= s.size()) {
			bool same = true;
			for (std::size_t k = 0; k < kWord.size(); ++k) same = same && lower(s[i + k]) == kWord[k];
			if (same) {
				const std::size_t after = i + kWord.size();
				const std::size_t v = skip_spaces(s, after);
				const std::size_t end = v > after ? non_space_end(s, v) : v;
				if (v > after && end > v) {
					out.append(s.substr(last, i - last));
					out += "Bearer [REDACTED]";
					last = i = end;
					continue;
				}
			}
		}
		++i;
	}
	out.append(s.substr(last));
	return out;
}

//sk- 等の頭の長さ (当たらなければ 0)。大文字小文字を区別する
std::size_t key_prefix(std::string_view s, std::size_t i) {
	const auto rest = s.substr(i);
	if (rest.starts_with("sk-")) return 3;
	if (rest.size() >= 4 && rest[0] == 'g' && rest[1] == 'h' && std::string_view("pousr").find(rest[2]) != std::string_view::npos &&
		(rest[3] == '_' || rest[3] == '-')) {
		return 4;
	}
	if (rest.starts_with("github_pat_")) return 11;
	if (rest.size() >= 5 && rest.starts_with("xox") && std::string_view("baprs").find(rest[3]) != std::string_view::npos && rest[4] == '-') return 5;
	return 0;
}

//\b(?:sk-|gh[pousr][_-]|github_pat_|xox[baprs]-)[A-Za-z0-9_-]{8,}\b
std::string pass_keys(std::string_view s) {
	std::string out;
	std::size_t last = 0;
	std::size_t i = 0;
	while (i < s.size()) {
		const std::size_t prefix = boundary(s, i) ? key_prefix(s, i) : 0;
		if (prefix > 0) {
			const std::size_t k = i + prefix;
			std::size_t run = k;
			while (run < s.size() && is_class(s[run])) ++run;
			std::size_t found = std::string_view::npos;
			for (std::size_t e = run; e >= k + 8 && e > k; --e) {
				if (boundary(s, e)) {
					found = e;
					break;
				}
			}
			if (found != std::string_view::npos) {
				out.append(s.substr(last, i - last));
				out += "[REDACTED]";
				last = i = found;
				continue;
			}
		}
		++i;
	}
	out.append(s.substr(last));
	return out;
}

//\b([A-Za-z0-9_-]*<語>)\s*[:=]\s*(?:"[^"]*"|'[^']*'|\S+)
std::string pass_assignments(std::string_view s) {
	std::string out;
	std::size_t last = 0;
	std::size_t i = 0;
	std::size_t run_end = 0;	//今の [A-Za-z0-9_-] の並びの終わり (同じ並びの中では数え直さない)
	while (i < s.size()) {
		if (is_class(s[i]) && boundary(s, i)) {
			if (i >= run_end) {
				run_end = i;
				while (run_end < s.size() && is_class(s[run_end])) ++run_end;
			}
			if (ends_with_keyword(s, i, run_end)) {
				std::size_t k = skip_spaces(s, run_end);
				if (k < s.size() && (s[k] == ':' || s[k] == '=')) {
					const std::size_t v = skip_spaces(s, k + 1);
					const auto end = value_end(s, v);
					if (end != std::string_view::npos) {
						out.append(s.substr(last, i - last));
						out.append(s.substr(i, run_end - i));
						out += "=[REDACTED]";
						last = i = end;
						continue;
					}
				}
			}
		}
		++i;
	}
	out.append(s.substr(last));
	return out;
}

//(--<語>\s+)(?:"[^"]*"|'[^']*'|\S+)
std::string pass_flags(std::string_view s) {
	std::string out;
	std::size_t last = 0;
	std::size_t i = 0;
	while (i < s.size()) {
		if (s[i] == '-' && i + 1 < s.size() && s[i + 1] == '-') {
			bool matched = false;
			for (const auto pattern : kFlagKeywords) {
				std::vector<std::size_t> ends;
				match_pattern(s, i + 2, pattern, ends);
				for (const auto e : ends) {
					const std::size_t v = skip_spaces(s, e);
					if (v == e) continue;
					const auto end = value_end(s, v);
					if (end == std::string_view::npos) continue;
					out.append(s.substr(last, v - last));
					out += "[REDACTED]";
					last = i = end;
					matched = true;
					break;
				}
				if (matched) break;
			}
			if (matched) continue;
		}
		++i;
	}
	out.append(s.substr(last));
	return out;
}

} // namespace

std::string redact_json_secret_values(std::string_view text) { return pass_json(text); }

std::string redact_secrets(std::string_view text) {
	return pass_flags(pass_assignments(pass_keys(pass_bearer(pass_json(text)))));
}

} // namespace concordia::shared
