// Domain: request-desk
#include "desk/discord.hpp"

#include "desk/cards.hpp"

namespace concordia::desk {

namespace {

std::optional<std::string> text_of(const lapilli::Json& data, const char* key) {
	const auto it = data.find(key);
	if (it == data.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

} // namespace

std::optional<DeskMessage> parse_desk_message_create(const lapilli::Json& data) {
	if (!data.is_object()) return std::nullopt;
	DeskMessage message;
	const auto id = text_of(data, "id");
	const auto channel = text_of(data, "channel_id");
	const auto author = data.find("author");
	if (!id || !channel || author == data.end() || !author->is_object()) return std::nullopt;
	const auto author_id = text_of(*author, "id");
	if (!author_id) return std::nullopt;
	message.id = *id;
	message.channel_id = *channel;
	message.guild_id = text_of(data, "guild_id");
	message.content = text_of(data, "content").value_or("");
	message.author_id = *author_id;
	const auto bot = author->find("bot");
	message.author_bot = bot != author->end() && bot->is_boolean() && bot->get<bool>();
	const auto webhook = data.find("webhook_id");
	message.webhook = webhook != data.end() && webhook->is_string();
	//discord.js の system と同じ (type が 0・19・20・23 以外)
	const auto type = data.find("type");
	if (type != data.end() && type->is_number_integer()) {
		const auto value = type->get<std::int64_t>();
		message.system = !(value == 0 || value == 19 || value == 20 || value == 23);
	}
	return message;
}

DeskDiscord::DeskDiscord(DeskDiscordPorts ports) : ports_(std::move(ports)) {}

void DeskDiscord::warn(const std::string& message) const {
	if (ports_.log) ports_.log(message);
}

bool DeskDiscord::handles(const DeskMessage& message) const {
	return message.guild_id == ports_.guild_id && message.channel_id == ports_.channel_id;
}

bool DeskDiscord::post_once(const std::string& key, const std::optional<std::string>& thread, const std::string& content) {
	if (!thread || !ports_.config->compare_and_swap(key, std::nullopt, std::string("pending"))) return false;
	//送れなかった・結果不明は pending のまま残す (同じ知らせを繰り返さない)
	if (!ports_.send(*thread, content, std::nullopt)) return false;
	ports_.config->compare_and_swap(key, std::string("pending"), std::string("done"));
	return true;
}

void DeskDiscord::on_message(const DeskMessage& message) {
	if (message.author_bot || message.webhook || message.system || !handles(message)) return;
	if (!ports_.allowed || !ports_.allowed(message.author_id)) {
		ports_.reply(message.channel_id, message.id, "依頼にはセッション起動権限が必要です。");
		return;
	}
	const auto parsed = parse_desk_message(message.content);
	const auto key = discord_request_key(ports_.guild_id, message.id);
	if (parsed.body.empty() || !key) return;
	SubmitDeskInput input;
	input.request_key = *key;
	input.requester = message.author_id;
	input.provider = parsed.provider;
	input.body = parsed.body;
	input.trusted = true;	//依頼できるのは持ち主だけ
	const auto outcome = ports_.service->submit(input);
	using Kind = SubmitDeskOutcome::Kind;
	if (outcome.kind == Kind::disabled) {
		ports_.reply(message.channel_id, message.id, "依頼窓口は停止中です (設定 desk.enabled)。");
		return;
	}
	if (outcome.kind == Kind::invalid) {
		ports_.reply(message.channel_id, message.id, "依頼を受け付けられません: " + outcome.problem);
		return;
	}
	if (outcome.kind == Kind::conflict || !outcome.request) return;
	auto request = *outcome.request;
	const auto thread_key = "desk_thread:" + request.id;
	if (!request.discord_thread_id && ports_.config->compare_and_swap(thread_key, std::nullopt, std::string("pending"))) {
		const auto thread = ports_.start_thread(message.channel_id, message.id, desk_thread_name(request));
		if (!thread) {
			warn("desk thread was not created request=" + request.id);
			return;
		}
		ports_.service->attach_thread(request.id, *thread);
		ports_.config->compare_and_swap(thread_key, std::string("pending"), std::string("done"));
		if (auto fresh = ports_.service->get(request.id)) request = std::move(*fresh);
	}
	post_once("desk_notice:" + request.id + ":accepted", request.discord_thread_id,
		accepted_notice(request, ports_.web_url("/desk?request=" + request.id)));
	//スレッドより先に状態が進んでいたら、その知らせもここで出す
	on_request(request);
}

void DeskDiscord::on_request(const DeskRequest& request) {
	const auto text = state_notice(request);
	if (!text) return;
	try {
		post_once("desk_notice:" + request.id + ":" + state_notice_event(request), request.discord_thread_id, *text);
	} catch (const std::exception& error) {
		warn("desk notice failed request=" + request.id + ": " + error.what());
	}
}

void DeskDiscord::on_card(const std::string& change, const control_cards::ControlCard& card) {
	const auto id = desk_request_id_of(card);
	if (id.empty()) return;
	try {
		const auto request = ports_.service->get(id);
		if (!request) return;
		const auto stamp = change == "opened" ? std::to_string(card.updated_at) : (card.closed_at ? std::to_string(*card.closed_at) : std::string("null"));
		post_once("desk_card:" + card.id + ":" + change + ":" + stamp, request->discord_thread_id,
			card_notice(change, card.card_kind == control_cards::CardKind::human_action, card.summary, card.link));
	} catch (const std::exception& error) {
		warn("desk card notice failed card=" + card.id + ": " + error.what());
	}
}

std::optional<std::string> DeskDiscord::remind(const control_cards::ReminderInput& input) {
	const auto id = desk_request_id_of(input.card);
	if (id.empty()) return std::nullopt;
	const auto request = ports_.service->get(id);
	if (!request || !request->discord_thread_id) return std::nullopt;
	if (!ports_.send(*request->discord_thread_id, input.text, input.mention_user_id)) return std::nullopt;
	return "desk-thread:" + *request->discord_thread_id;
}

} // namespace concordia::desk
