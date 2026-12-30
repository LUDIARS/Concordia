// Domain: session-message-webui
// 管制カードの催促の届け先に Web Push (計画の決定 28、P6d) と Slack の Hub のチャンネル (決定 35、P6e) を足す。
// 催促の判定と記録は control_cards/reminder のまま。記録と送り直しを決める届け先は、点けているうちの最初のもの
// (Discord → Slack → Web Push)。残りは写しで、同じ催促の予定 (remind_at) ごとに 1 回だけ並べて出す
// (決める届け先が失敗して毎分送り直す間に重ねて出さない。写しが送れたかどうかは問わない)。
//   - Discord を点けているとき: 今まで通り Discord の結果だけで決める (Discord の振る舞いは変えない)。Slack と Web Push は写し
//   - Discord が無く Slack を点けているとき: Slack が送れたら "slack" で記録する (送れなければ次の回に送り直す)。Web Push は写し
//   - Web Push だけのとき: 有効な購読が 1 件でもあれば出したものとして "web-push" で記録する
//     (届かなかった購読は購読ごとに失敗の数を足す。購読が 0 件なら記録せず、次の回にまた見る)
//   - 持ち主の付いたカードは共有のチャンネル (Discord・Slack) に出さず、Web Push でその人の購読にだけ送る。記録も Web Push の結果で決める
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
inline constexpr std::string_view kSlackReminderChannel = "slack";

struct ReminderFanout {
	//Discord の管制チャンネル (点けていなければ空)
	ReminderDeliver discord;
	//Slack の Hub のチャンネル (点けていなければ空)。送れたら true。持ち主の付いたカードは呼ぶ側が false を返す
	std::function<bool(const control_cards::ReminderInput&)> slack;
	//Web Push (点けていなければ空)
	std::function<DeliveryReport(const Notification&)> push;
	std::function<void(const std::string&)> warn;
};

ReminderDeliver make_reminder_delivery(ReminderFanout fanout);

} // namespace concordia::web_push
