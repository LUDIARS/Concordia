// Domain: governance
// 朝のまとめ (TS 版 src/launch-proposals/morning-digest-{policy,runner}.ts。計画の決定 70、P9-8)。
// 決めた時刻 (既定 8 時) を過ぎたら、確認待ちの提案を 1 日 1 通だけ管制チャンネルへ出す。0 件・深夜は出さない。
#pragma once
#include "proposals/store.hpp"

#include <functional>

namespace concordia::proposals {

//設定の値から時刻 (0〜23、だめなら 8)
int digest_hour(const std::optional<std::string>& raw);

struct DigestMoment {
	std::string date;	//サーバーの現地時刻の YYYY-MM-DD
	int hour = 0;
};
DigestMoment local_moment(std::int64_t now_ms);

//出さないなら理由 (quiet_hours・already_sent_today・before_hour・no_proposals)、出すなら nullopt
std::optional<std::string> digest_skip(const DigestMoment& now, int hour, std::int64_t pending, const std::optional<std::string>& last_sent, bool quiet);

//1900 字 (UTF-16) に収めた 1 通。題名の秘密らしい文字列とメンションは伏せる
std::string render_digest(const DigestItems& pending, const std::string& date, const std::string& control_url);

struct DigestPorts {
	std::function<int()> hour;
	std::function<std::optional<std::string>()> last_sent;
	std::function<void(const std::string& date)> save_sent;
	std::function<bool(const std::string& text)> post;
	std::function<bool(std::int64_t now)> is_quiet;
	std::string control_url;
	std::function<void(const std::string&)> log;
};

//1 分ごとに呼ぶ。1 本の糸からだけ使う
class MorningDigest {
public:
	MorningDigest(org::Store& store, DigestPorts ports) : store_(store), ports_(std::move(ports)) {}
	//sent・post_failed か、出さなかった理由。DB の失敗は例外
	std::string tick(std::int64_t now_ms);

private:
	void save();
	org::Store& store_;
	DigestPorts ports_;
	std::optional<std::string> unsaved_;	//出したのに控えられていない日付。控えるまで次を出さない
};

} // namespace concordia::proposals
