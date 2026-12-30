// Domain: daily-goal-run
#include "daily_goals/discord.hpp"

#include "daily_goals/texts.hpp"
#include "desk/discord.hpp"
#include "shared/number_text.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::daily_goals {

namespace {

using lapilli::text::js_slice;
using teams::DiscordError;

constexpr const char* kChannelName = "デイリーゴール";
constexpr const char* kThreadName = "デイリーゴールの読み取り";
constexpr int kThreadArchiveMinutes = 1440;
constexpr std::int64_t kThreadExists = 160004;	//この投稿にはもうスレッドがある
constexpr std::int64_t kChannelRetryMs = 60'000;
constexpr long long kReplyLimit = 1990;
constexpr long long kErrorReplyLimit = 1500;
constexpr int kEphemeral = 64;

//作られなかったとはっきり分かる断り (届かなかった・時間切れは分からない)
bool is_definite_rejection(const std::exception& error) {
	const auto* discord = dynamic_cast<const DiscordError*>(&error);
	return discord && discord->status >= 400 && discord->status < 500 && discord->status != 408;
}

Json quiet(const std::string& text) {
	const bool fits = static_cast<long long>(lapilli::text::js_length(text)) <= kReplyLimit;
	return Json{{"content", fits ? text : js_slice(text, 0, kReplyLimit - 1) + "…"}, {"allowed_mentions", Json{{"parse", Json::array()}}}};
}

Json replying(Json message, const std::string& message_id) {
	message["message_reference"] = Json{{"message_id", message_id}};
	return message;
}

//投稿の二重を Discord の側でも防ぐ番号
std::string nonce_of(const std::string& card_id) { return std::to_string(shared::require_integer<unsigned long long>(lapilli::crypto::sha256_hex(card_id).substr(0, 15), 16)); }

std::string sent_id(const Json& message) {
	const auto id = org::text_of(message, "id");
	if (!id) throw std::runtime_error("Discord answered without a message id");
	return *id;
}

} // namespace

DiscordSurface::DiscordSurface(DiscordDeps deps) : deps_(std::move(deps)), guild_(deps_.rest, deps_.guild_id) {
	if (const auto saved = deps_.saved_channel()) channel_id_ = *saved;
}

std::string DiscordSurface::channel_id() const {
	const std::lock_guard lock(mutex_);
	return channel_id_;
}

Actor DiscordSurface::actor_of(const std::string& user_id, const std::string& channel_id, const std::optional<std::string>& message_id) const {
	return {user_id, deps_.guild_id, channel_id, message_id, false, false, deps_.role_of(user_id)};
}

bool DiscordSurface::takes(const Json& data, bool edited, const std::optional<std::string>& parent_id, std::optional<Message>& out) const {
	const auto channel = channel_id();
	const auto message = desk::parse_desk_message_create(data);
	if (!message || channel.empty() || message->guild_id != deps_.guild_id) return false;
	if (message->channel_id != channel && parent_id != channel) return false;
	//編集の知らせに本文が無ければ、本文は変わっていない
	const bool unreadable = edited && !org::text_of(data, "content");
	if (!message->author_bot && !message->webhook && !message->system && !unreadable) {
		out = Message{message->id, message->channel_id, message->channel_id == channel ? std::nullopt : parent_id, message->content, message->author_id, edited};
	}
	return true;
}

void DiscordSurface::on_message(Message message) {
	inbox_.push_back(std::move(message));
	advance();
}

bool DiscordSurface::advance() {
	while (!inbox_.empty()) {
		const auto& message = inbox_.front();
		try {
			const auto result = reading_ ? deps_.service->resume(*reading_) : take(message);
			if (result.kind == IntakeResult::Kind::waiting) {
				reading_ = result.reading;
				return waiting_ = true;
			}
			answer(message, result);
		} catch (const std::exception& error) {
			deps_.log(std::string("daily goal ") + (message.edited ? "edited " : "") + "post intake failed message=" + message.id + ": " + error.what());
		}
		reading_.reset();
		inbox_.pop_front();
	}
	return waiting_ = false;
}

IntakeResult DiscordSurface::take(const Message& message) {
	//スレッドの中の編集は読まない
	if (!deps_.enabled() || (message.edited && message.parent_id)) return {};
	const auto now = deps_.now_ms();
	const auto actor = actor_of(message.author_id, message.parent_id.value_or(message.channel_id), message.id);
	auto& service = *deps_.service;
	if (message.edited) return service.edited(message.content, message.id, actor, now);
	return message.parent_id ? service.thread_reply(message.channel_id, message.content, actor, now) : service.post(message.content, message.id, actor, now);
}

void DiscordSurface::answer(const Message& message, const IntakeResult& result) {
	if (result.kind == IntakeResult::Kind::ignored) return;
	if (result.kind == IntakeResult::Kind::reply) {
		guild_.send(message.channel_id, replying(quiet(result.reply), message.id));
		return;
	}
	auto thread = message.parent_id ? std::optional(message.channel_id) : result.thread_id;
	if (!thread) {
		thread = start_thread(message);
		deps_.service->attach_thread(result.draft_id, *thread, deps_.now_ms());
	}
	guild_.send(*thread, quiet(result.reply));
}

std::string DiscordSurface::start_thread(const Message& message) const {
	const auto made = deps_.rest->call("POST", "/channels/" + message.channel_id + "/messages/" + message.id + "/threads",
		Json{{"name", kThreadName}, {"auto_archive_duration", kThreadArchiveMinutes}});
	if (made.ok) return sent_id(made.body.value_or(Json(nullptr)));
	//投稿から作ったスレッドの ID は投稿と同じ
	if (made.code == kThreadExists) return message.id;
	throw DiscordError(made);
}

std::string DiscordSurface::press_answer(const notify::ComponentInteraction& interaction) {
	const auto now = deps_.now_ms();
	const auto actor = actor_of(interaction.user_id, interaction.channel_id, std::nullopt);
	const auto& id = interaction.custom_id;
	if (id.starts_with(kStopPrefix)) return "デイリーゴール " + deps_.service->stop_by_human(id.substr(kStopPrefix.size()), actor, now).id + " を停止しました。";
	const auto day = deps_.service->resend_summary(id.substr(kResendPrefix.size()), actor, now);
	return day.business_date + " のまとめを再送しました (日記: " + day.diary_state + " / ノート: " + day.note_state + ")。";
}

bool DiscordSurface::press(const notify::ComponentInteraction& interaction, const notify::ComponentResponder& responder) {
	const auto& id = interaction.custom_id;
	if (!id.starts_with("dg:") || interaction.component_type != 2) return false;
	const auto show = [&](const std::string& text) { responder.callback(interaction, Json{{"type", 4}, {"data", Json{{"content", text}, {"flags", kEphemeral}}}}); };
	if (!deps_.enabled()) {
		show("デイリーゴールは設定で無効です。");
		return true;
	}
	if (interaction.guild_id != deps_.guild_id || interaction.channel_id.empty()) return true;
	const bool resend = id.starts_with(kResendPrefix);
	if (!resend && !id.starts_with(kStopPrefix)) {
		show("候補カードは廃止されました。デイリーゴールチャンネルへの投稿で登録してください。");
		return true;
	}
	//Memoria を待つので、先に「考え中」を返す
	if (resend) responder.callback(interaction, Json{{"type", 5}, {"data", Json{{"flags", kEphemeral}}}});
	std::string text;
	try {
		text = press_answer(interaction);
		deps_.deliver_soon();
	} catch (const GoalConflict& error) {
		text = js_slice(error.what(), 0, kErrorReplyLimit);
	} catch (const std::exception& error) {
		deps_.log(std::string("daily goal button failed: ") + error.what());
		text = "デイリーゴールの操作に失敗しました。";
	}
	if (resend) responder.edit_original(interaction, Json{{"content", text}});
	else show(text);
	return true;
}

//入口のチャンネルを用意し、説明を投稿の書き方にそろえる。できていれば true
bool DiscordSurface::ensure_channel() {
	if (channel_ready_) return true;
	if (deps_.now_ms() < next_channel_try_) return false;
	next_channel_try_ = deps_.now_ms() + kChannelRetryMs;
	const auto channels = guild_.channels();
	const auto saved = channel_id();
	const teams::Channel* found = nullptr;
	for (const auto& channel : channels) {
		if (!channel.is(teams::ChannelType::text)) continue;
		if (channel.id == saved) {
			found = &channel;
			break;
		}
		if (!found && channel.name == kChannelName) found = &channel;
	}
	const auto topic = channel_topic();
	teams::NewChannel wanted;
	wanted.name = kChannelName;
	wanted.topic = topic;
	const auto channel = found ? *found : guild_.create_channel(wanted);
	{
		const std::lock_guard lock(mutex_);
		channel_id_ = channel.id;
	}
	deps_.save_channel(channel.id);
	if (channel.parent_id) guild_.move_channel(channel.id, std::nullopt, "daily goal channel moved out of category");
	channel_ready_ = true;
	if (channel.topic != topic) {
		try {
			guild_.set_topic(channel.id, topic);
		} catch (const DiscordError& error) {
			deps_.log(std::string("daily goal channel topic update failed: ") + error.what());
		}
	}
	return true;
}

void DiscordSurface::reconcile_unknown(const std::string& channel) {
	const auto cards = deps_.service->goals.unknown_cards();
	if (cards.empty()) return;
	if (bot_id_.empty()) bot_id_ = guild_.bot_user_id();
	const auto recent = guild_.messages(channel, std::nullopt);
	for (const auto& card : cards) {
		const auto found = std::find_if(recent.begin(), recent.end(), [&](const Json& message) {
			return org::text_of(message.value("author", Json::object()), "id") == bot_id_ && !org::text_of(message, "webhook_id") &&
				org::text_of(message, "content").value_or("").ends_with(card_marker(card.id));
		});
		//版は 0 のまま置き、次に今の中身で書き換える
		if (found != recent.end()) deps_.service->card_delivered(card.id, 0, channel, sent_id(*found), deps_.now_ms());
	}
}

void DiscordSurface::deliver_card(const std::string& channel, const Card& card) {
	auto& service = *deps_.service;
	auto message = service.card_message(card, deps_.now_ms());
	if (!message) return;
	try {
		if (card.message_id) {
			guild_.edit(channel, *card.message_id, *message);
			service.card_delivered(card.id, card.revision, channel, *card.message_id, deps_.now_ms());
			return;
		}
		if (!service.goals.claim_card(card.id, channel)) return;
		(*message)["nonce"] = nonce_of(card.id);
		(*message)["enforce_nonce"] = true;
		service.card_delivered(card.id, card.revision, channel, sent_id(guild_.send(channel, *message)), deps_.now_ms());
	} catch (const std::exception& error) {
		//書き換えは何度行っても同じなので後でやり直す。新しい投稿は、はっきり断られたときだけ戻す
		if (card.message_id || is_definite_rejection(error)) service.goals.card_rejected(card.id, error.what(), deps_.now_ms());
		else service.goals.card_unknown(card.id, error.what());
	}
}

void DiscordSurface::deliver_alert(const std::string& channel, const Alert& alert) {
	auto& service = *deps_.service;
	const auto target = service.alert_target(alert);
	if (!target) return;
	bool in_thread = false;
	if (target->thread_id) {
		try {
			const auto found = guild_.channel(*target->thread_id);
			in_thread = found && found->type >= 10 && found->type <= 12;
		} catch (const DiscordError&) {
			//読めなければスレッド無しとして扱う
		}
	}
	//スレッドが無く、カードもまだ出ていなければ次の回まで待つ
	if ((!in_thread && !target->card_message_id) || !service.alerts.claim(alert.id)) return;
	const auto message = alert_message(alert.mention_user_id, alert.text);
	try {
		const auto sent = in_thread ? guild_.send(*target->thread_id, message) : guild_.send(channel, replying(message, *target->card_message_id));
		service.alerts.sent(alert.id, sent_id(sent));
	} catch (const std::exception& error) {
		if (is_definite_rejection(error)) service.alerts.rejected(alert.id, error.what(), deps_.now_ms());
		else service.alerts.unknown(alert.id, error.what());
	}
}

void DiscordSurface::run() {
	if (!deps_.enabled() || !ensure_channel()) return;
	const auto channel = channel_id();
	reconcile_unknown(channel);
	for (const auto& card : deps_.service->goals.pending_cards(deps_.now_ms())) deliver_card(channel, card);
	for (const auto& alert : deps_.service->alerts.pending(deps_.now_ms())) deliver_alert(channel, alert);
}

void DiscordSurface::deliver() {
	try {
		run();
	} catch (const std::exception& error) {
		deps_.log(std::string("daily goal card delivery failed: ") + error.what());
	}
}

} // namespace concordia::daily_goals
