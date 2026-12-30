// Domain: http-interface
// 手元の口 (公開側でない要求) が答える名前。要求の Host がどれにも当たらなければ、どの口に着く前にも 403 host_not_allowed で断る。
//  - いつも答える名前: 数字の番地、IPv6 の番地、localhost、1 語の名前 (PC の名前)、.localhost・.local・.ts.net で終わる名前
//  - ほかの名前で開くときは CONCORDIA_LOCAL_HOST_NAMES (カンマ区切り) に書く。書き間違いがあれば起動しない
// 公開ホスト宛ての要求と、トンネル由来のヘッダーの付いた要求は、公開側の判定 (http/access) に任せて通す。
// Thread-safety: 作った後は変わらない。
#pragma once
#include "config/env.hpp"

#include <lapilli/http/server.hpp>

#include <functional>
#include <string>
#include <vector>

namespace concordia::http {

class LocalNames {
public:
	LocalNames() = default;
	explicit LocalNames(std::vector<std::string> extra) : extra_(std::move(extra)) {}
	//CONCORDIA_LOCAL_HOST_NAMES を読む。ホスト名でない物があれば std::invalid_argument
	static LocalNames read(const config::Env& env);
	//手元の口が答える名前で来た要求か。Host の無い要求は手元の道具とみなして通す
	[[nodiscard]] bool contains(const lapilli::http::ServerRequest& request) const;

private:
	std::vector<std::string> extra_;	//小文字
};

struct NameGateOptions {
	LocalNames names;
	std::vector<std::string> public_hosts;	//公開ホストの名前 (小文字)。人の確認は、この後の口がする
	std::function<void(const std::string&)> log;
};

//受け口のいちばん外に置く (専用の鍵で答える口や WebSocket よりも前)
lapilli::http::Handler name_gate(NameGateOptions options, lapilli::http::Handler next);

} // namespace concordia::http
