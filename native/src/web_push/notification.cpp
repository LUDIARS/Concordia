// Domain: session-message-webui
#include "web_push/notification.hpp"

#include "shared/text.hpp"

#include <lapilli/json.hpp>

namespace concordia::web_push {

namespace {

std::string kind_label(const control_cards::ControlCard& card) {
	return card.card_kind == control_cards::CardKind::human_action ? "人間のアクション" : "人間の判断";
}

} // namespace

std::optional<Notification> card_opened_notification(const control_cards::ControlCard& card) {
	if (card.state != control_cards::CardState::open) return std::nullopt;
	Notification out;
	out.title = "管制カード (" + kind_label(card);
	if (card.project && !card.project->empty()) out.title += "、" + shared::clip_text(*card.project, 60);
	out.title += ")";
	out.body = shared::clip_text(card.summary, kNotificationBodyChars);
	out.tag = "control-card:" + card.id;
	out.card_id = card.id;
	out.owner_user_id = card.owner_user_id;
	return out;
}

std::optional<Notification> card_reminder_notification(const control_cards::ControlCard& card, const std::string& text) {
	if (card.state != control_cards::CardState::open) return std::nullopt;
	Notification out;
	const auto newline = text.find('\n');
	out.title = shared::clip_text(text.substr(0, newline), 100);
	out.body = newline == std::string::npos ? std::string() : shared::clip_text(text.substr(newline + 1), kNotificationBodyChars);
	out.tag = "control-card:" + card.id;
	out.card_id = card.id;
	out.owner_user_id = card.owner_user_id;
	return out;
}

std::string notification_payload(const Notification& notification) {
	lapilli::Json body = lapilli::Json::object();
	body["title"] = notification.title;
	body["body"] = notification.body;
	body["tag"] = notification.tag;
	body["cardId"] = notification.card_id;
	return lapilli::json::stringify(body);
}

bool ReminderPushGate::first_for(const control_cards::ControlCard& card) {
	const std::lock_guard lock(mutex_);
	const std::int64_t slot = card.remind_at.value_or(0);
	const auto it = sent_.find(card.id);
	if (it != sent_.end() && it->second == slot) return false;
	//閉じたカードの記憶が溜まりすぎないよう、大きくなったら一度忘れる (重なりは最悪 1 回)
	if (sent_.size() >= 10000) sent_.clear();
	sent_[card.id] = slot;
	return true;
}

} // namespace concordia::web_push
