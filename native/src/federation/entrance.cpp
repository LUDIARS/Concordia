// Domain: federation
#include "federation/entrance.hpp"

#include "federation/transport_policy.hpp"

#include <lapilli/text.hpp>

#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/network_v6.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::federation {

std::optional<std::string> entrance_caller(std::string_view peer, const lapilli::http::Headers& headers) {
	if (!is_loopback_address(peer)) return std::nullopt;
	std::optional<std::string> given;
	for (const auto& [name, value] : headers) {
		if (lapilli::text::ascii_lower(name) != "cf-connecting-ip") continue;
		if (given) return std::nullopt;
		given = value;
	}
	boost::system::error_code bad;
	const auto address = boost::asio::ip::make_address(normalize_address(given.value_or("")), bad);
	if (bad || address.is_unspecified()) return std::nullopt;
	return address.is_v4() ? address.to_string() : boost::asio::ip::make_network_v6(address.to_v6(), 64).canonical().to_string();
}

std::int64_t CallerLimits::take(const std::string& who, std::int64_t now_ms) {
	if (buckets_.size() >= keep_ && !buckets_.contains(who)) make_room(now_ms);
	const auto [at, fresh] = buckets_.try_emplace(who, Bucket{most_, now_ms});
	auto& bucket = at->second;
	if (!fresh) bucket.left = std::min(most_, bucket.left + static_cast<double>(std::max<std::int64_t>(0, now_ms - bucket.filled_at)) * per_second_ / 1000);
	bucket.filled_at = now_ms;
	if (bucket.left < 1) return static_cast<std::int64_t>(std::ceil((1 - bucket.left) * 1000 / per_second_));
	bucket.left -= 1;
	return 0;
}

//回数が戻り切った控えは要らない。それでも空かなければ、いちばん長く来ていない相手を忘れる
void CallerLimits::make_room(std::int64_t now_ms) {
	std::erase_if(buckets_, [&](const auto& entry) { return entry.second.left + static_cast<double>(now_ms - entry.second.filled_at) * per_second_ / 1000 >= most_; });
	if (buckets_.size() < keep_) return;
	buckets_.erase(std::ranges::min_element(buckets_, {}, [](const auto& entry) { return entry.second.filled_at; }));
}

} // namespace concordia::federation
