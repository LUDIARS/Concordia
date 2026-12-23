// つなぐ場所の決まり (TS 版 domain/geo-policy.ts、計画の決定 67)。Cloudflare を通った要求は国で、通らない要求は loopback だけを通す。
// Thread-safety: 純関数だけ
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::unity_hub {

enum class GeoPolicy { block, monitor };
std::string_view name_of(GeoPolicy policy);
GeoPolicy parse_geo_policy(std::string_view text);	//読めなければ block

//要求の出所 (空白だけの値は無いのと同じ)
struct Origin {
	std::optional<std::string> cf_country;
	std::optional<std::string> cf_connecting_ip;
	std::optional<std::string> remote_address;
};

struct GeoVerdict {
	enum class Reason { loopback, allowed_country, overseas_monitored, overseas_blocked, not_via_cloudflare };
	bool allow = false;
	Reason reason = Reason::not_via_cloudflare;
	bool overseas = false;
	std::optional<std::string> country;
	std::optional<std::string> masked_ip;	//記録用。末尾を伏せてある
};
std::string_view name_of(GeoVerdict::Reason reason);

GeoVerdict evaluate_geo(const Origin& origin, const std::vector<std::string>& allowed_countries, GeoPolicy policy);
bool is_loopback(const std::optional<std::string>& address);
//IPv4 は末尾、IPv6 は先頭 3 つ以外を伏せる
std::optional<std::string> mask_ip(const std::optional<std::string>& address);
//空白とカンマ区切り。2 文字の国コードだけを残し、空なら JP
std::vector<std::string> parse_allowed_countries(std::string_view text);

} // namespace concordia::unity_hub
