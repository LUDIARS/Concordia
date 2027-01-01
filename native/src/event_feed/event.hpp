// Domain: event-feed
// 出来事 1 件と、その出どころ (spec/feature/event-feed.md 第 2・3 章)。
// 持つのは、いつ・どこで・何が起きたかと、決まった語だけ。カードの文・会話・コマンド・ファイルの道・人の名前は持たない。
// Thread-safety: 値と、変えない表だけ。
#pragma once
#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::event_feed {

using lapilli::json::Json;

//出来事を見つけた所。見せてよい人と、画面に要る許可は、ここで決まる
enum class Origin { nexus, cloud, github, revisor, excubitor, hub, cards, loops, hooks };

//元の口と同じ線引き
enum class Reach {
	everyone,	//入れた人の全員
	managers,	//管理者、公開側でない手元、操作の一覧を通った鍵と画面
	own_site,	//管理者と、拠点の持ち主
	card_owner,	//カードの持ち主と管理者。持ち主の無いカードは全員
};

struct OriginRule {
	Origin origin = Origin::nexus;
	std::string_view name;	//表に残す名前
	std::string_view grant;	//クライアントの鍵と個人の画面に要る許可 (元の口と同じ物)
	Reach reach = Reach::managers;
	std::vector<std::string_view> kinds;	//この出どころが出す出来事
};
const std::vector<OriginRule>& origin_rules();
const OriginRule& rule_of(Origin origin);
const OriginRule* find_rule(std::string_view name);

struct Event {
	std::string key;	//同じ出来事を 2 度残さないための鍵
	std::string kind;	//"session.started" など
	Origin origin = Origin::nexus;
	std::int64_t at = 0;	//起きた時刻。epoch ms
	bool exact = true;	//false は「この時刻には、もうそうなっていた」
	std::optional<std::string> site;
	std::optional<std::string> project;
	std::string subject;	//走行・カード・PR など、元の台帳の ID
	Json detail = Json::object();	//決まった語と数。PR の題とサービスの名前だけは文
};

} // namespace concordia::event_feed
