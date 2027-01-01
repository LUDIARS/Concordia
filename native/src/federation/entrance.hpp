// Domain: federation
// @spec 拠点からの接続の申請 / 2. 口
// 公開の入り口の、外の相手の見分け方と、相手ごとの回数。
// 要求は、同じ機械の中の中継 (Cloudflare のトンネルの cloudflared) が 127.0.0.1 へ渡す。どれも同じ番地から来たように見えるので、
// 相手の番地は、Cloudflare が書き直す見出し cf-connecting-ip から読む。公開用の 2 つの口だけが使い、内側の口では読まない。
// 見出しが無い・重なっている・番地の形でない要求は受けない。1 つの相手にまとめて数えると、その中の 1 人がほかを止められるため。
#pragma once
#include <lapilli/http/common.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::federation {

//外の相手。受けてはいけない要求なら nullopt。IPv6 の相手は /64 でまとめる
std::optional<std::string> entrance_caller(std::string_view peer, const lapilli::http::Headers& headers);

//相手ごとの、溜めておける回数と戻る速さ。Thread-safety: なし (持ち主が鍵を持つ)
class CallerLimits {
public:
	CallerLimits(double most, double per_second, std::size_t keep = 4096) : most_(most), per_second_(per_second), keep_(keep) {}
	//1 回数える。受けてよければ 0、だめなら待つ時間 (ms)
	std::int64_t take(const std::string& who, std::int64_t now_ms);

private:
	struct Bucket {
		double left = 0;
		std::int64_t filled_at = 0;
	};
	void make_room(std::int64_t now_ms);

	double most_;
	double per_second_;
	std::size_t keep_;
	std::map<std::string, Bucket, std::less<>> buckets_;
};

} // namespace concordia::federation
