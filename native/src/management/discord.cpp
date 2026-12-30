// Domain: management
#include "management/discord.hpp"
#include "shared/number_text.hpp"

#include <lapilli/text.hpp>

#include <map>
#include <regex>

namespace concordia::management {

namespace {

constexpr const char* kChannelName = "cdgd管理";
constexpr const char* kChannelTopic = "CDGD マネジメント層 (dots) の依頼のうち、人間の判断・受入・効果確認が要るものを表示します。";
constexpr int kUnknownMessage = 10008;
constexpr int kMessageReply = 4;
constexpr int kDeferredUpdate = 6;
constexpr int kEphemeral = 64;

std::string cut(const Json& value, long long max) { return lapilli::text::js_slice(value.get<std::string>(), 0, max); }

std::string state_label(const std::string& state) {
	static const std::map<std::string, const char*> kLabels = {{"waiting_human", "人間の判断待ち"}, {"rejected", "却下"}, {"queued", "起動待ち"}, {"launching", "起動中・受け取り待ち"},
		{"launch_unknown", "起動結果不明・照合中"}, {"launch_failed", "起動失敗"}, {"attached", "既存依頼へ合流"}, {"dispatched", "作業中"},
		{"execution_finished", "作業終了・成果未記録"}, {"outcome_recorded", "成果記録済み・受入待ち"}, {"accepted", "受入済み"}, {"effect_confirmed", "効果あり"},
		{"effect_not_met", "効果なし"}};
	const auto it = kLabels.find(state);
	return it == kLabels.end() ? state : std::string(it->second);
}

struct ButtonLook {
	const char* label;
	int style;	//1 青、2 灰、3 緑、4 赤
};
ButtonLook button_look(const std::string& action) {
	if (action == "approve") return {"承認", 1};
	if (action == "reject") return {"却下", 4};
	if (action == "accept") return {"受入", 1};
	return action == "effect_confirmed" ? ButtonLook{"効果あり", 3} : ButtonLook{"効果なし", 2};
}

Json private_message(const std::string& content) { return Json{{"content", content}, {"flags", kEphemeral}, {"allowed_mentions", Json{{"parse", Json::array()}}}}; }

} // namespace

Json management_card(const RequestCard& card) {
	std::vector<std::string> lines = {"**CDGD 依頼 " + card.at("request_key").get<std::string>() + " — " + state_label(card.at("state").get<std::string>()) + "**",
		"任務: " + card.at("mission_name").get<std::string>() + " / 種別: " + card.at("kind").get<std::string>() + " / 対象: " + card.at("project_code").get<std::string>() + " " +
			card.at("target_key").get<std::string>(),
		"目的: " + cut(card.at("purpose"), 400), "完了条件: " + cut(card.at("completion_criteria"), 300)};
	const auto add = [&](const char* title, const char* column, long long max) {
		if (card.at(column).is_string() && card.at(column) != "") lines.push_back(title + cut(card.at(column), max));
	};
	add("担当ランナー: ", "session_id", 200);
	add("成果: ", "outcome_summary", 600);
	std::string refs;
	for (const auto& ref : card.at("outcome_refs")) {
		if (&ref - &card.at("outcome_refs")[0] >= 5) break;
		refs += (refs.empty() ? "" : " / ") + ref.get<std::string>();
	}
	if (!refs.empty()) lines.push_back("参照: " + refs);
	add("エラー: ", "error", 300);
	lines.push_back("この依頼は AI (dots) の判断によるものです。承認・受入は人間の判断として記録されます。");
	std::string content;
	for (const auto& line : lines) content += (content.empty() ? "" : "\n") + line;

	Json row = Json::array();
	for (const auto& action : card.at("actions")) {
		const auto name = action.get<std::string>();
		const auto look = button_look(name);
		row.push_back(Json{{"type", 2}, {"custom_id", "mgmt:" + card.at("id").get<std::string>() + ":" + name}, {"label", look.label}, {"style", look.style}});
	}
	const auto components = row.empty() ? Json::array() : Json::array({Json{{"type", 1}, {"components", row}}});
	return Json{{"content", lapilli::text::js_slice(content, 0, 1900)}, {"components", components}, {"allowed_mentions", Json{{"parse", Json::array()}}}};
}

std::optional<CardButton> parse_card_button(const std::string& custom_id) {
	static const std::regex kButton("mgmt:([0-9a-f-]{36}):([a-z_]+)");
	std::smatch match;
	if (!std::regex_match(custom_id, match, kButton) || !is_human_action(match[2].str())) return std::nullopt;
	return CardButton{match[1].str(), match[2].str()};
}

std::string DiscordCards::ensure_channel() {
	{
		const std::lock_guard lock(mutex_);
		if (!channel_id_.empty()) return channel_id_;
	}
	const auto saved = deps_.saved_channel();
	std::optional<teams::Channel> found;
	for (const auto& channel : deps_.guild->channels()) {
		if (channel.is(teams::ChannelType::text) && (saved ? channel.id == *saved : channel.name == kChannelName)) {
			found = channel;
			break;
		}
	}
	if (!found) {
		teams::NewChannel wanted;
		wanted.name = kChannelName;
		wanted.topic = kChannelTopic;
		found = deps_.guild->create_channel(wanted);
	}
	//cdgd管理はカテゴリを持たないチャンネル
	if (found->parent_id) deps_.guild->move_channel(found->id, std::nullopt, "management channel moved out of category");
	if (saved != found->id) deps_.save_channel(found->id);
	const std::lock_guard lock(mutex_);
	return channel_id_ = found->id;
}

void DiscordCards::deliver_one(const std::string& channel_id, const RequestCard& card) {
	auto message = management_card(card);
	auto message_id = org::text_of(card, "discord_message_id");
	if (message_id) {
		try {
			deps_.guild->edit(channel_id, *message_id, message);
		} catch (const teams::DiscordError& error) {
			if (error.code != kUnknownMessage) throw;
			message_id.reset();
		}
	}
	if (!message_id) {
		//送った後で記録の前に落ちても、同じ番号で二重の投稿を防ぐ (ID の先頭 60 ビット)
		std::string digits;
		for (const char c : card.at("id").get<std::string>()) {
			if (c != '-' && digits.size() < 15) digits += c;
		}
		message["nonce"] = std::to_string(shared::require_integer<unsigned long long>(digits, 16));
		message["enforce_nonce"] = true;
		message_id = deps_.guild->send(channel_id, message).at("id").get<std::string>();
	}
	deps_.service->record_delivery(card.at("id").get<std::string>(), Json{{"revision", card.at("revision")}, {"message_id", *message_id}});
}

void DiscordCards::deliver() {
	try {
		const auto cards = deps_.service->deliveries();
		if (cards.empty()) return;
		const auto channel_id = ensure_channel();
		for (const auto& card : cards) deliver_one(channel_id, card);
	} catch (const std::exception& error) {
		deps_.log(std::string("management delivery failed: ") + error.what());
	}
}

bool DiscordCards::press(const notify::ComponentInteraction& press) {
	if (!press.custom_id.starts_with("mgmt:")) return false;
	const auto reply = [&](const std::string& text) { deps_.responder.callback(press, Json{{"type", kMessageReply}, {"data", private_message(text)}}); };
	const auto expected = deps_.saved_channel();
	if (press.guild_id != deps_.guild->id() || !expected || press.channel_id != *expected || !deps_.allowed(press.user_id)) {
		reply("この依頼を操作する権限がありません。");
		return true;
	}
	const auto button = parse_card_button(press.custom_id);
	if (!button) {
		reply("不正なボタンです。");
		return true;
	}
	deps_.responder.callback(press, Json{{"type", kDeferredUpdate}});
	try {
		//カードの書き直しは deliver が新しい revision で行う
		deps_.service->human_action(button->request_id, button->action, Json{{"actor", "discord:" + press.user_id}});
	} catch (const std::exception& error) {
		deps_.responder.follow_up(press, private_message(std::string("操作できませんでした: Error: ") + lapilli::text::js_slice(error.what(), 0, 1493)));
	}
	return true;
}

} // namespace concordia::management
