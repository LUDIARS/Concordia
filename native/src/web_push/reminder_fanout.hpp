// 管制カードの催促の届け先に Web Push を足す (計画の決定 28、P6d)。催促の判定と記録は control_cards/reminder のまま。
//   - Discord を点けているとき: 記録と送り直しは今まで通り Discord の結果だけで決める (Discord の振る舞いは変えない)。
//     Web Push は同じ催促の予定ごとに 1 回だけ並べて出す (Discord が失敗して毎分送り直す間に重ねて出さない)
//   - Discord を点けていないとき: Web Push だけが届け先。有効な購読が 1 件でもあれば出したものとして "web-push" で記録する
//     (届かなかった購読は購読ごとに失敗の数を足す。購読が 0 件なら記録せず、次の回にまた見る)
//   - 持ち主の付いたカードは Web Push に出さない (購読が利用者に結び付いていないため)
#pragma once
#include "control_cards/reminder.hpp"
#include "web_push/notification.hpp"
#include "web_push/sender.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::web_push {

using ReminderDeliver = std::function<std::optional<std::string>(const control_cards::ReminderInput&)>;

inline constexpr std::string_view kReminderChannel = "web-push";

struct ReminderFanout {
	//Discord の管制チャンネル (点けていなければ空)
	ReminderDeliver discord;
	//Web Push (点けていなければ空)
	std::function<DeliveryReport(const Notification&)> push;
	std::function<void(const std::string&)> warn;
};

ReminderDeliver make_reminder_delivery(ReminderFanout fanout);

} // namespace concordia::web_push
