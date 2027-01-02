// Domain: configuration
#include "config/env.hpp"

#include <cstdlib>
#include <cstring>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#else
extern char** environ;
#endif

namespace concordia::config {

std::string trim(std::string_view text) {
	const auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; };
	std::size_t begin = 0;
	std::size_t end = text.size();
	while (begin < end && is_space(text[begin])) ++begin;
	while (end > begin && is_space(text[end - 1])) --end;
	return std::string(text.substr(begin, end - begin));
}

bool read_switch(const Env& env, std::string_view name) {
	const auto value = env.get(name);
	if (!value || *value == "0") return false;
	if (*value == "1") return true;
	throw std::invalid_argument(std::string(name) + " must be 1 or 0");
}

bool read_switch_default_on(const Env& env, std::string_view name) {
	const auto value = env.get(name);
	if (!value || *value == "1") return true;
	if (*value == "0") return false;
	throw std::invalid_argument(std::string(name) + " must be 1 or 0");
}

namespace {

std::optional<std::string> non_blank(std::string_view raw) {
	std::string value = trim(raw);
	if (value.empty()) return std::nullopt;
	return value;
}

} // namespace

std::optional<std::string> ProcessEnv::get(std::string_view name) const {
	const std::string key(name);
#ifdef _WIN32
	char* buffer = nullptr;
	std::size_t size = 0;
	if (_dupenv_s(&buffer, &size, key.c_str()) != 0 || buffer == nullptr) return std::nullopt;
	std::string raw(buffer);
	std::free(buffer);
	return non_blank(raw);
#else
	const char* raw = std::getenv(key.c_str());
	if (raw == nullptr) return std::nullopt;
	return non_blank(raw);
#endif
}

std::vector<std::string> ProcessEnv::names() const {
	std::vector<std::string> out;
#ifdef _WIN32
	LPCH block = GetEnvironmentStringsA();
	if (block == nullptr) return out;
	for (LPCH p = block; *p != '\0'; p += std::strlen(p) + 1) {
		std::string_view entry(p);
		const auto eq = entry.find('=', 1);
		if (eq == std::string_view::npos) continue;
		if (non_blank(entry.substr(eq + 1))) out.emplace_back(entry.substr(0, eq));
	}
	FreeEnvironmentStringsA(block);
#else
	for (char** p = environ; p != nullptr && *p != nullptr; ++p) {
		std::string_view entry(*p);
		const auto eq = entry.find('=');
		if (eq == std::string_view::npos || eq == 0) continue;
		if (non_blank(entry.substr(eq + 1))) out.emplace_back(entry.substr(0, eq));
	}
#endif
	return out;
}

std::optional<std::string> MapEnv::get(std::string_view name) const {
	const auto it = values_.find(name);
	if (it == values_.end()) return std::nullopt;
	return non_blank(it->second);
}

std::vector<std::string> MapEnv::names() const {
	std::vector<std::string> out;
	for (const auto& [name, value] : values_) {
		if (non_blank(value)) out.push_back(name);
	}
	return out;
}

std::optional<std::string> take_secret_env(std::string_view name) {
	const ProcessEnv env;
	auto value = env.get(name);
	const std::string key(name);
#ifdef _WIN32
	_putenv_s(key.c_str(), "");
#else
	unsetenv(key.c_str());
#endif
	return value;
}

} // namespace concordia::config
