// Domain: line-webhook-relay
// お知らせの push (TS 版 src/line-webhook/push-talks.ts・notice-push.ts の写し。
// spec/feature/line-webhook-relay.md §お知らせの push、LINE-WH-INV-28〜30)。
// Discord のお知らせへのサービスの応答 (linePush) を、そのサービスを「ふだんの相手」にしているトークへ送る。
//  - 宛先は Discord の target と同じ名前で有効な LINE サービスのチャネルのトークだけ (重複なし)。
//    未登録・止まっている・push が無効 (既定は無効、キー `line_webhook.service.<service>.push_enabled`) なら送らない
//  - トークごとに 1 回だけ送り、再送しない (429・結果不明も)。409 は送れている扱い (送り手 make_push_sender と同じ)
//  - X-Line-Retry-Key は (channel, service, `discord-notice:<messageId>`, 宛先の番号) から決まる UUID
// 設定・紐付け・チャネルアクセストークンは呼び出しごとに読む (保存すると再起動なしで効く)。
// 結果は件数と失敗の status だけを返し、ログは呼び出し側 (chat_relay/surface) が持つ。本文・宛先・トークンは返さない。
#pragma once
#include "line_webhook/line_api.hpp"
#include "line_webhook/push.hpp"
#include "line_webhook/targets.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::line_webhook {

//サービスの登録とサービス別の送信許可 (runtime が読んで渡す)
struct NoticePushTarget {
	Target target;
	bool push_enabled = false;
};

struct NoticePushTalks {
	//"" なら送り先あり。そうでなければ送らない理由 (unknown_service / service_disabled / push_disabled)
	std::string skipped;
	std::string channel;
	std::vector<std::string> talk_ids;
	bool operator==(const NoticePushTalks&) const = default;
};

//有効で push 許可のあるサービスの既定トークだけを返す (line-wh-C-19)
NoticePushTalks resolve_notice_push_talks(const std::vector<NoticePushTarget>& targets, const std::vector<PushTalkRow>& links,
	std::string_view service);

//お知らせの push の retry key (`discord-notice:<messageId>` と宛先の番号)
std::string notice_push_retry_key(std::string_view channel, std::string_view service, std::string_view message_id, std::size_t index);

struct NoticePushReport {
	//"" なら送った。そうでなければ送らなかった理由 (上の 3 つか channel_access_token_missing)
	std::string skipped;
	int talks = 0;
	int sent = 0;
	//失敗した送信の status (送れなかったものは nullopt)
	std::vector<std::optional<int>> failed_statuses;
	bool operator==(const NoticePushReport&) const = default;
};

struct NoticePushRequest {
	//LINE のサービス名 (Discord の target 名と同じ)
	std::string service;
	//Discord の投稿の messageId (X-Line-Retry-Key の元)
	std::string message_id;
	std::vector<std::string> texts;
};

using NoticePusher = std::function<NoticePushReport(const NoticePushRequest&)>;

struct NoticePushDeps {
	std::function<std::vector<NoticePushTarget>()> targets;
	std::function<std::vector<PushTalkRow>()> talk_links;
	//チャネルのチャネルアクセストークン。未設定・復号できない値は nullopt
	std::function<std::optional<std::string>(const std::string& channel)> access_token;
	//LINE push API (既定は無い。runtime が make_push_sender を渡す)
	PushSender send;
};

NoticePusher make_notice_pusher(NoticePushDeps deps);

} // namespace concordia::line_webhook
