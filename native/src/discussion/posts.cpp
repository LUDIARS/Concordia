// Domain: team-discussion-conversation
#include "discussion/posts.hpp"

#include "chat_relay/surface.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <array>

namespace concordia::discussion {

namespace {

constexpr int kPublicThread = 11;
constexpr int kNewsThread = 10;
constexpr int kPrivateThread = 12;
constexpr int kSuppressEmbeds = 1 << 2;

bool is_thread(int type) { return type == kNewsThread || type == kPublicThread || type == kPrivateThread; }

bool true_at(const Json& value, const char* key) {
	const auto* found = member(value, key);
	return found && found->is_boolean() && found->get<bool>();
}

std::int64_t integer_at(const Json& value, const char* key) {
	const auto* found = member(value, key);
	return found && found->is_number_integer() ? found->get<std::int64_t>() : 0;
}

bool older(const std::string& a, const std::string& b) { return a.size() != b.size() ? a.size() < b.size() : a < b; }

} // namespace

bool is_image_attachment(const std::optional<std::string>& content_type, const std::string& name) {
	const auto type = lapilli::text::ascii_lower(lapilli::text::js_trim(content_type.value_or("").substr(0, content_type.value_or("").find(';'))));
	if (type.starts_with("image/")) return true;
	static constexpr std::array<std::string_view, 12> kExtensions = {".avif", ".bmp", ".gif", ".heic", ".heif", ".ico", ".jpg", ".jpeg", ".png", ".svg", ".tif", ".tiff"};
	const auto lower = lapilli::text::ascii_lower(name);
	return lower.ends_with(".webp") || std::any_of(kExtensions.begin(), kExtensions.end(), [&](std::string_view e) { return lower.ends_with(e); });
}

Json describe_attachments(const Json* attachments) {
	Json out = Json::array();
	if (!attachments || !attachments->is_array()) return out;
	for (const auto& item : *attachments) {
		const auto name = org::text_of(item, "filename").value_or("");
		const auto type = org::text_of(item, "content_type");
		out.push_back(Json{{"id", org::text_of(item, "id").value_or("")}, {"name", name}, {"content_type", org::or_null(type)}, {"size", integer_at(item, "size")},
			{"kind", is_image_attachment(type, name) ? "image" : "file"}});
	}
	return out;
}

std::optional<Post> parse_post(const Json& message) {
	const auto* author = member(message, "author");
	const auto id = message.is_object() ? org::text_of(message, "id") : std::nullopt;
	const auto channel = message.is_object() ? org::text_of(message, "channel_id") : std::nullopt;
	const auto author_id = author && author->is_object() ? org::text_of(*author, "id") : std::nullopt;
	if (!id || !channel || !author_id) return std::nullopt;
	Post post;
	post.id = *id;
	post.channel_id = *channel;
	post.author_id = *author_id;
	post.content = org::text_of(message, "content").value_or("");
	post.created_at = chat_relay::snowflake_ms(*id);
	if (const auto edited = org::text_of(message, "edited_timestamp")) post.edited_at = shared::parse_iso_ms(*edited);
	post.attachments = describe_attachments(member(message, "attachments"));
	if (const auto* mentions = member(message, "mentions"); mentions && mentions->is_array()) {
		post.mentions_bot = std::any_of(mentions->begin(), mentions->end(), [](const Json& user) { return true_at(user, "bot"); });
	}
	//普通の投稿・返信・コマンドの応答 (discord.js の NonSystemMessageTypes) 以外はシステムの投稿
	const auto type = integer_at(message, "type");
	const bool system = type != 0 && type != 19 && type != 20 && type != 23;
	post.human = !true_at(*author, "bot") && !org::text_of(message, "webhook_id") && !system;
	return post;
}

void ChannelPlaces::observe(const std::string& event, const Json& data) {
	const auto put = [&](const Json& channel, const std::string& guild_id) {
		const auto id = channel.is_object() ? org::text_of(channel, "id") : std::nullopt;
		if (!id || guild_id != guild_->id()) return;
		places_[*id] = {static_cast<int>(integer_at(channel, "type")), org::text_of(channel, "parent_id")};
	};
	if (!data.is_object()) return;
	const std::lock_guard lock(mutex_);
	if (event == "GUILD_CREATE") {
		for (const char* key : {"channels", "threads"}) {
			if (const auto* list = member(data, key); list && list->is_array()) {
				for (const auto& channel : *list) put(channel, org::text_of(data, "id").value_or(""));
			}
		}
	} else if (event == "CHANNEL_CREATE" || event == "CHANNEL_UPDATE" || event == "THREAD_CREATE" || event == "THREAD_UPDATE") {
		put(data, org::text_of(data, "guild_id").value_or(""));
	} else if (event == "CHANNEL_DELETE" || event == "THREAD_DELETE") {
		places_.erase(org::text_of(data, "id").value_or(""));
	}
}

void ChannelPlaces::remember(const teams::Channel& channel) {
	const std::lock_guard lock(mutex_);
	places_[channel.id] = {channel.type, channel.parent_id};
}

std::optional<ChannelPlace> ChannelPlaces::known(const std::string& channel_id) {
	const std::lock_guard lock(mutex_);
	const auto found = places_.find(channel_id);
	return found == places_.end() ? std::nullopt : std::optional(found->second);
}

std::optional<ChannelPlace> ChannelPlaces::find(const std::string& channel_id) {
	if (auto place = known(channel_id)) return place;
	const auto channel = guild_->channel(channel_id);
	if (!channel) return std::nullopt;
	remember(*channel);
	return ChannelPlace{channel->type, channel->parent_id};
}

std::optional<PostCollector::Surface> PostCollector::surface_of(const Post& post) {
	if (!post.human) return std::nullopt;
	auto surface_id = post.channel_id;
	auto place = places_.find(surface_id);
	if (!place || place->type == kPrivateThread) return std::nullopt;
	if (is_thread(place->type)) {
		surface_id = place->parent_id.value_or("");
		place = places_.find(surface_id);
		if (!place) return std::nullopt;
	}
	auto team = store_.owner_of(surface_id, place->parent_id);
	if (!team) return std::nullopt;
	return Surface{*team, surface_id};
}

std::optional<std::string> PostCollector::owner(const Post& post) {
	const auto surface = surface_of(post);
	return surface ? std::optional(surface->team_id) : std::nullopt;
}

std::optional<std::string> PostCollector::collect(const Post& post) {
	if (post.content.empty() && post.attachments.empty()) return std::nullopt;
	const auto surface = surface_of(post);
	if (!surface || !store_.owns_team(surface->team_id) || store_.is_claimed_elsewhere(surface->surface_id)) return std::nullopt;
	store_.save_post(surface->team_id, surface->surface_id, post);
	return surface->team_id;
}

void PostCollector::read_channel(const std::string& channel_id, const std::string& team_id, std::int64_t started_at, const std::function<bool()>& stopped, std::vector<Post>& recent) {
	std::optional<std::string> before;
	while (!stopped()) {
		const auto page = guild_->messages(channel_id, before);
		std::optional<std::string> oldest;
		for (const auto& message : page) {
			const auto post = parse_post(message);
			if (!post) continue;
			if (!oldest || older(post->id, *oldest)) oldest = post->id;
			//長い読み取りの間に来た投稿は、始めた時刻より新しいことがある
			if (collect(*post) == team_id && is_recent_post(post->created_at, std::max(started_at, post->created_at))) recent.push_back(*post);
		}
		if (page.size() < 100 || !oldest || oldest == before) return;
		before = oldest;
	}
}

std::vector<Post> PostCollector::read_history(const std::string& team_id, std::int64_t started_at, const std::function<bool()>& stopped) {
	std::vector<Post> recent;
	std::optional<std::vector<teams::Channel>> active;
	for (const auto& channel_id : store_.discussion_channels(team_id)) {
		if (stopped()) return {};
		if (store_.is_claimed_elsewhere(channel_id)) continue;
		const auto surface = guild_->channel(channel_id);
		if (!surface) continue;
		places_.remember(*surface);
		const bool text = surface->is(teams::ChannelType::text);
		if (store_.owner_of(surface->id, surface->parent_id) != team_id || (!text && !surface->is(teams::ChannelType::forum))) continue;
		if (text) read_channel(surface->id, team_id, started_at, stopped, recent);
		if (!active) active = guild_->active_threads();
		const auto read_threads = [&](const std::vector<teams::Channel>& threads) {
			for (const auto& thread : threads) {
				if (thread.parent_id != surface->id || thread.type == kPrivateThread || stopped()) continue;
				places_.remember(thread);
				read_channel(thread.id, team_id, started_at, stopped, recent);
			}
		};
		read_threads(*active);
		std::optional<std::string> before;
		while (!stopped()) {
			const auto archived = guild_->archived_threads(surface->id, before);
			read_threads(archived.threads);
			if (!archived.next || archived.next == before) break;
			before = archived.next;
		}
	}
	if (stopped()) return {};
	return recent;
}

AnswerDelivery answer_delivery(const teams::Guild& guild, PostCollector& collector, const Post& post, const std::string& team_id, const std::atomic<bool>& stopping) {
	AnswerDelivery out;
	out.react = [&guild, post](const std::string& emoji) { guild.react(post.channel_id, post.id, emoji); };
	out.recheck = [&guild, &collector, &stopping, post, team_id] {
		const auto current = parse_post(guild.message(post.channel_id, post.id));
		return !stopping && current && current->channel_id == post.channel_id && current->edited_at == post.edited_at && current->content == post.content && collector.owner(*current) == team_id;
	};
	out.reply = [&guild, post](const std::string& content) {
		const auto sent = guild.send(post.channel_id, Json{{"content", content}, {"allowed_mentions", Json{{"parse", Json::array()}, {"replied_user", false}}}, {"nonce", post.id}, {"enforce_nonce", true},
			{"flags", kSuppressEmbeds}, {"message_reference", Json{{"message_id", post.id}, {"fail_if_not_exists", true}}}});
		const auto id = org::text_of(sent, "id");
		if (!id) throw std::runtime_error("Discord answered without a message id");
		return *id;
	};
	return out;
}

} // namespace concordia::discussion
