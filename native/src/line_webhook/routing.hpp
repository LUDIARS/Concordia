// Domain: line-webhook-relay
// イベントの振り分け (TS 版 src/line-webhook/routing.ts と routing-text.ts の写し。spec/feature/line-webhook-relay.md §振り分け)。
// 1 つの LINE チャネルを複数サービスで共用し、「グループ + 言葉」で回し先を決める。
// 結果は「サービス × トーク」ごとの回し先で、Cc はそれぞれを 1 本文にして送る
// (サービスの応答の linked / unlinked がその本文のトークを指せるように)。
// ここは純粋な判定だけを持ち、紐付けの記録と HTTP は呼び出し側が持つ。
#pragma once
#include "line_webhook/targets.hpp"

#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::line_webhook {

struct Talk {
	//groupId / roomId / userId
	std::string id;
	//"group" / "room" / "user"
	std::string kind;
	bool operator==(const Talk&) const = default;
};

struct TalkLink {
	std::string service;
	bool is_default = false;
	bool operator==(const TalkLink&) const = default;
};

struct Delivery {
	Target service;
	Talk talk;
	//受けた順のまま (postback は包みを外した data にしたもの)
	std::vector<lapilli::Json> events;
	//「つなぐ」を含む (応答の linked を記録する対象)
	bool link_requested = false;
};

//JavaScript の \s (WhiteSpace + LineTerminator) に当たる UTF-16 の 1 単位
bool is_js_space(char16_t c) noexcept;

using TalkLinksOf = std::function<std::vector<TalkLink>(const std::string& talk_id)>;

//text メッセージから、ボットへのメンション部分 (isSelf) と先頭の空白を除いた本文
std::string routing_text(const lapilli::Json& message);

//本文が呼びかけの言葉で始まるサービスの位置。長い言葉を優先し、同じ長さなら設定順で先 (line-wh-C-7)
std::optional<std::size_t> match_service_keyword(std::string_view text, const std::vector<Target>& services);

//「つなぐ <コード>」(全角・半角の空白と数字だけ、数字 1 つ以上) (line-wh-C-8)
bool is_link_command(std::string_view text);

//source の groupId → roomId → userId。どれも無ければ nullopt
std::optional<Talk> talk_of(const lapilli::Json& event);

//services はそのチャネルの enabled のサービス (設定順)。links はトーク ID ごとの紐付け。
//回し先は設定順に並べ、各回し先のイベントは受けた順のまま (line-wh-C-9)
std::vector<Delivery> route_events(const std::vector<lapilli::Json>& events, const std::vector<Target>& services, const TalkLinksOf& links);

//ボットが抜けたトーク (Cc の紐付けを消す対象)
std::vector<Talk> left_talks(const std::vector<lapilli::Json>& events);

} // namespace concordia::line_webhook
