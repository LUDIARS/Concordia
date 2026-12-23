#include "unity_hub/origin_policy.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::unity_hub {

namespace {

//Tor と不明。どちらも国として扱わない
bool is_country(const std::string& code) { return code != "T1" && code != "XX"; }

std::optional<std::string> trimmed(const std::optional<std::string>& value) {
	if (!value) return std::nullopt;
	auto out = lapilli::text::js_trim(*value);
	return out.empty() ? std::nullopt : std::optional(std::move(out));
}

std::string bare(const std::string& address) {
	auto out = lapilli::text::js_trim(address);
	if (!out.empty() && out.front() == '[') out.erase(0, 1);
	if (!out.empty() && out.back() == ']') out.pop_back();
	return out;
}

//IPv4 を写した IPv6 (::ffff:) は IPv4 の部分
std::string unmapped(const std::string& address) { return lapilli::text::ascii_lower(address).starts_with("::ffff:") ? address.substr(7) : address; }

bool is_ipv4_form(const std::vector<std::string>& parts) {
	return parts.size() == 4 && std::all_of(parts.begin(), parts.end(), [](const std::string& part) {
		return !part.empty() && part.size() <= 3 && std::all_of(part.begin(), part.end(), [](char c) { return c >= '0' && c <= '9'; });
	});
}

} // namespace

std::string_view name_of(GeoPolicy policy) { return policy == GeoPolicy::monitor ? "monitor" : "block"; }

GeoPolicy parse_geo_policy(std::string_view text) {
	return lapilli::text::ascii_lower(lapilli::text::js_trim(text)) == "monitor" ? GeoPolicy::monitor : GeoPolicy::block;
}

std::string_view name_of(GeoVerdict::Reason reason) {
	switch (reason) {
	case GeoVerdict::Reason::loopback: return "loopback";
	case GeoVerdict::Reason::allowed_country: return "allowed_country";
	case GeoVerdict::Reason::overseas_monitored: return "overseas_monitored";
	case GeoVerdict::Reason::overseas_blocked: return "overseas_blocked";
	case GeoVerdict::Reason::not_via_cloudflare: break;
	}
	return "not_via_cloudflare";
}

bool is_loopback(const std::optional<std::string>& address) {
	if (!address) return false;
	const auto value = lapilli::text::ascii_lower(bare(*address));
	if (value == "::1") return true;
	const auto parts = lapilli::text::split(unmapped(value), '.');
	return is_ipv4_form(parts) && parts[0] == "127";
}

std::optional<std::string> mask_ip(const std::optional<std::string>& address) {
	if (!address || address->empty()) return std::nullopt;
	const auto value = bare(*address);
	const auto octets = lapilli::text::split(unmapped(value), '.');
	if (is_ipv4_form(octets)) return octets[0] + "." + octets[1] + "." + octets[2] + ".*";
	if (value.find(':') == std::string::npos) return "*";
	std::string out;
	int kept = 0;
	for (const auto& group : lapilli::text::split(value, ':')) {
		if (group.empty() || kept == 3) continue;
		if (kept++ > 0) out += ':';
		out += group;
	}
	return out + ":*";
}

std::vector<std::string> parse_allowed_countries(std::string_view text) {
	std::vector<std::string> out;
	std::string word;
	const auto take = [&] {
		const auto code = lapilli::text::ascii_upper(word);
		const bool letters = code.size() == 2 && std::all_of(code.begin(), code.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
		if (letters && is_country(code) && std::find(out.begin(), out.end(), code) == out.end()) out.push_back(code);
		word.clear();
	};
	for (const char c : text) {
		if (c == ',' || c == ' ' || (c >= '\t' && c <= '\r')) take();
		else word += c;
	}
	take();
	if (out.empty()) out.push_back("JP");
	return out;
}

GeoVerdict evaluate_geo(const Origin& origin, const std::vector<std::string>& allowed_countries, GeoPolicy policy) {
	using Reason = GeoVerdict::Reason;
	auto country = trimmed(origin.cf_country);
	if (country) country = lapilli::text::ascii_upper(*country);
	const auto ip = trimmed(origin.cf_connecting_ip);
	if (!country && !ip) {
		const bool local = is_loopback(origin.remote_address);
		return {local, local ? Reason::loopback : Reason::not_via_cloudflare, false, std::nullopt, mask_ip(origin.remote_address)};
	}
	const auto masked = mask_ip(ip ? ip : origin.remote_address);
	const bool domestic = country && is_country(*country) &&
		std::any_of(allowed_countries.begin(), allowed_countries.end(), [&](const std::string& code) { return lapilli::text::ascii_upper(code) == *country; });
	if (domestic) return {true, Reason::allowed_country, false, country, masked};
	if (policy == GeoPolicy::block) return {false, Reason::overseas_blocked, true, country, masked};
	return {true, Reason::overseas_monitored, true, country, masked};
}

} // namespace concordia::unity_hub
