// 投稿の中の公開リンクを読む (TS 版 src/team-discussion-conversation/{discussion-link-reader,public-address,pinned-link-request}.ts。計画の決定 71、P9-11)。
//   - 公開の番地だけ。名前を引いた番地を全部確かめ、確かめた番地へつなぐ (引き直さない)。転送のたびに同じことをする
//   - 認証情報は付けない。資格の要る所・サインインの画面は「認証または共有権限が必要」とする
//   - 時間 (6 秒)・大きさ (4 MiB、HTML は 512 KiB)・文字数 (8000)・転送 (3 回) に上限がある
// Thread-safety: thread-safe (状態を持たない)
#pragma once
#include "discussion/document.hpp"
#include "discussion/evidence.hpp"

#include <lapilli/http/common.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::discussion {

//TS 版の publicAddress と同じ番地の表
bool is_public_address(const std::string& address);

struct LinkResponse {
	int status = 0;
	lapilli::http::Headers headers;	//名前は小文字
	std::string body;
	bool oversized = false;	//上限を超えたので読むのをやめた
};
//頭を見て、読んでよい本文の大きさを決める (0 なら読まない)。読まないと決めた理由があれば投げる
using BodyLimit = std::function<std::size_t(const LinkResponse& head)>;

struct LinkPorts {
	//名前から番地を全部引く。時間内に引けなければ nullopt
	std::function<std::optional<std::vector<std::string>>(const std::string& host, std::chrono::milliseconds left)> resolve;
	//address へつないで読む。失敗は投げる
	std::function<LinkResponse(const lapilli::url::Url& url, const std::string& address, std::chrono::milliseconds left, const BodyLimit& limit)> request;
	std::chrono::milliseconds timeout{6000};
	std::size_t max_bytes = 4u << 20;
	const std::atomic<bool>* cancel = nullptr;
};
//本物の DNS と HTTP
LinkPorts network_link_ports(const std::atomic<bool>* cancel);

LinkRead read_link(const std::string& target, const LinkPorts& ports);

} // namespace concordia::discussion
