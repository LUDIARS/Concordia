// Domain: session-message-webui
// Web Push で知らせる中身を選ぶ (TS 版 src/push/service.ts の notificationFor の置き換え)。
// TS 版のきっかけはセッションのイベント (発言・終了・異常終了) だけで、C++ 版の Cc はセッションを持たないので、
// 計画の決定 28 (P6d) どおり「管制カードが開いた」と「管制カードの催促」に変える。
//   - 持ち主の付いたカードは、その人が購読したブラウザにだけ送る (M7、計画の決定 55)。共有のカードは全ての購読へ
//   - 中身の形は TS 版と同じ {title, body, tag} に cardId を足す (sessionId は付けない。Service Worker は
//     cardId があれば、押したときに管制の画面のそのカードを開く)。本文は TS 版と同じく 180 字まで
//   - tag はカードごと (control-card:<id>) にして、同じカードの知らせを 1 つにまとめる (renotify は Service Worker 側)
// 催促を Discord と並べて出すときの重なりの止め (ReminderPushGate) もここに置く。
#pragma once
#include "control_cards/card.hpp"

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace concordia::web_push {

inline constexpr std::size_t kNotificationBodyChars = 180;

struct Notification {
	std::string title;
	std::string body;
	std::string tag;
	std::string card_id;
	std::optional<std::string> owner_user_id = std::nullopt;	//あれば、この人の購読にだけ送る
};

//開いていないカードは nullopt
std::optional<Notification> card_opened_notification(const control_cards::ControlCard& card);
//text は催促の本文 (control_cards::render_reminder の出力)。1 行目を題、残りを本文にする
std::optional<Notification> card_reminder_notification(const control_cards::ControlCard& card, const std::string& text);
//Service Worker に渡す JSON
std::string notification_payload(const Notification& notification);

//Discord にも催促を出すとき、催促の記録は Discord の結果で決まる (送れなければ 1 分後に送り直す)。
//その間に同じ催促を Web Push で何度も出さないよう、カードの催促の予定 (remind_at) ごとに 1 回だけ通す。
//記憶はプロセスのメモリ (再起動の直後に 1 回重なることはある)
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class ReminderPushGate {
public:
	//まだこの予定で出していなければ true にして覚える (送れたかどうかは問わない。失敗した押し出し先へ毎分送り直さない)
	bool first_for(const control_cards::ControlCard& card);

private:
	std::mutex mutex_;
	std::map<std::string, std::int64_t> sent_;
};

} // namespace concordia::web_push
