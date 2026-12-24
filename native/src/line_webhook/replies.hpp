// Domain: line-webhook-relay
// サービスの応答本文の解釈・postback の包み・返信の合流
// (TS 版 src/line-webhook/replies.ts・postback.ts・merge-replies.ts の写し。
//  spec/feature/line-webhook-relay.md §サービスの応答と LINE への返信・§postback・§返信の合流)。
// サービスは {"replies":[{"replyToken","messages":[...]}], "linked"?: true, "unlinked"?: true} を返す。
// messages の中身 (LINE のメッセージオブジェクト) は解釈せず、postback の包み以外はそのまま reply API へ渡す。
// 1 つの LINE チャネルを複数サービスで共用するので、返信に含まれる postback の data を `cc:<サービス名>:<元の data>` に
// 包んで LINE へ送り、押されたら外してそのサービスへ回す (状態は持たない)。
#pragma once
#include <lapilli/json.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::line_webhook {

//1 つの replyToken に付けられるメッセージ数 (LINE reply API の上限)
inline constexpr std::size_t kMaxMessagesPerReply = 5;
//LINE の postback data の上限 (文字数)
inline constexpr std::size_t kMaxPostbackDataLength = 300;

struct Reply {
	std::string reply_token;
	//各要素は JSON オブジェクト
	std::vector<lapilli::Json> messages;
	bool operator==(const Reply&) const = default;
};

struct ServiceAnswer {
	std::vector<Reply> replies;
	//「つなぐ」が成功した (その本文のトークにつないだ)
	bool linked = false;
	//サービス側でトークとの紐付けを消した
	bool unlinked = false;
};

//形が違えば nullopt (呼び出し側は失敗として扱う)。返事が無いときは空 (line-wh-C-5)
std::optional<std::vector<Reply>> parse_service_replies(std::string_view body);
//replies に加えて linked / unlinked (真偽値か省略) を読む。形が違えば nullopt (line-wh-C-13)
std::optional<ServiceAnswer> parse_service_answer(std::string_view body);

struct WrappedReply {
	Reply reply;
	//包むと上限を超える data が 1 つでもあったので、元のまま返した (呼び出し側がログに残す)
	bool overflow = false;
};

//返信の messages 内の postback / datetimepicker の data をすべて包む。包むと上限を超える data が 1 つでもあれば、
//その返信は元のまま返す (捨てない) (line-wh-C-10)
WrappedReply wrap_reply_postbacks(const Reply& reply, std::string_view service);

struct UnwrappedPostback {
	std::string service;
	std::string data;
	bool operator==(const UnwrappedPostback&) const = default;
};

//`cc:<サービス名>:<元の data>` を外す。包みが無ければ nullopt (そのイベントは回さない) (line-wh-C-11)
std::optional<UnwrappedPostback> unwrap_postback_data(const lapilli::Json& data);

struct MergedReplies {
	std::vector<Reply> replies;
	//上限を超えて捨てたメッセージの数
	std::size_t dropped = 0;
};

//groups は設定順のサービスごとの返信。同じ replyToken は先に現れた位置にまとめる (line-wh-C-12)
MergedReplies merge_replies(const std::vector<std::vector<Reply>>& groups);

//Buffer#toString("utf8") してから JSON.parse した値。読めなければ nullopt
std::optional<lapilli::Json> parse_json_bytes(std::string_view body);

} // namespace concordia::line_webhook
