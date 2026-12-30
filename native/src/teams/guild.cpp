// Domain: chat-platforms
#include "teams/guild.hpp"

#include "org/store.hpp"

#include <lapilli/url.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::teams {

namespace {

constexpr std::size_t kMemberPage = 1000;

std::uint64_t bits(const Json& row, const char* name) {
	const auto text = org::text_of(row, name).value_or("0");
	std::uint64_t value = 0;
	std::from_chars(text.data(), text.data() + text.size(), value);
	return value;
}

bool flag(const Json& row, const char* name) { return row.value(name, Json(false)) == true; }

//ID の数の大小 (桁の揃わない ID も数として比べる)
bool id_less(const std::string& a, const std::string& b) { return a.size() != b.size() ? a.size() < b.size() : a < b; }

Role to_role(const Json& row) {
	return {org::text_of(row, "id").value_or(""), org::text_of(row, "name").value_or(""), bits(row, "permissions"), row.value("position", std::int64_t{0}), flag(row, "managed"),
		flag(row, "mentionable"), flag(row, "hoist")};
}

Channel to_channel(const Json& row, const std::string& guild_id) {
	Channel out{org::text_of(row, "id").value_or(""), row.value("type", 0), org::text_of(row, "name").value_or(""), org::text_of(row, "guild_id").value_or(guild_id),
		org::text_of(row, "parent_id"), {}, org::text_of(row, "topic").value_or("")};
	if (const auto it = row.find("permission_overwrites"); it != row.end() && it->is_array()) {
		for (const auto& o : *it) out.overwrites.push_back({org::text_of(o, "id").value_or(""), o.value("type", 0) == 1, bits(o, "allow"), bits(o, "deny")});
	}
	return out;
}

Member to_member(const Json& row) {
	const Json user = row.value("user", Json::object());
	return {org::text_of(user, "id").value_or(""), org::text_of(user, "username").value_or(""), org::text_of(user, "global_name"), org::text_of(row, "nick"),
		row.value("roles", std::vector<std::string>{})};
}

Json overwrite_json(const Overwrite& o) {
	return Json{{"id", o.id}, {"type", o.member ? 1 : 0}, {"allow", std::to_string(o.allow)}, {"deny", std::to_string(o.deny)}};
}

} // namespace

DiscordError::DiscordError(const notify::DiscordCallResult& result)
	: std::runtime_error(result.error + (result.code ? " code=" + std::to_string(*result.code) : std::string())), status(result.status), code(result.code) {}

bool is_above(const Role& a, const Role& b) { return a.position != b.position ? a.position > b.position : id_less(a.id, b.id); }

const Role* GuildInfo::role(const std::string& role_id) const {
	const auto it = std::find_if(roles.begin(), roles.end(), [&](const Role& r) { return r.id == role_id; });
	return it == roles.end() ? nullptr : &*it;
}

std::uint64_t GuildInfo::permissions_of(const std::string& user_id, const std::vector<std::string>& role_ids) const {
	if (user_id == owner_id) return permission::all;
	std::uint64_t out = 0;
	if (const auto* everyone = role(id)) out |= everyone->permissions;
	for (const auto& role_id : role_ids) {
		if (const auto* r = role(role_id)) out |= r->permissions;
	}
	return (out & permission::administrator) != 0 ? permission::all : out;
}

const Role* GuildInfo::highest(const std::vector<std::string>& role_ids) const {
	const Role* top = role(id);
	for (const auto& role_id : role_ids) {
		const auto* r = role(role_id);
		if (r && (!top || is_above(*r, *top))) top = r;
	}
	return top;
}

std::uint64_t Channel::permissions_of(const GuildInfo& guild, const std::string& user_id, const std::vector<std::string>& role_ids) const {
	auto out = guild.permissions_of(user_id, role_ids);
	if (out == permission::all) return out;
	const auto apply = [&out](std::uint64_t deny, std::uint64_t allow) { out = (out & ~deny) | allow; };
	const auto find = [this](const std::string& id) {
		const auto it = std::find_if(overwrites.begin(), overwrites.end(), [&](const Overwrite& o) { return o.id == id; });
		return it == overwrites.end() ? nullptr : &*it;
	};
	if (const auto* everyone = find(guild.id)) apply(everyone->deny, everyone->allow);
	std::uint64_t deny = 0;
	std::uint64_t allow = 0;
	for (const auto& role_id : role_ids) {
		if (const auto* o = find(role_id)) {
			deny |= o->deny;
			allow |= o->allow;
		}
	}
	apply(deny, allow);
	if (const auto* own = find(user_id)) apply(own->deny, own->allow);
	return out;
}

Json Guild::request(const std::string& method, const std::string& path, const std::optional<Json>& body, const std::string& reason) const {
	const auto result = rest_->call(method, path, body, reason);
	if (!result.ok) throw DiscordError(result);
	return result.body.value_or(Json(nullptr));
}

GuildInfo Guild::info() const {
	const auto row = request("GET", path(""));
	GuildInfo out{.id = id_, .owner_id = org::text_of(row, "owner_id").value_or(""), .roles = {}};
	for (const auto& role : row.at("roles")) out.roles.push_back(to_role(role));
	return out;
}

std::vector<Channel> Guild::channels() const {
	std::vector<Channel> out;
	for (const auto& row : request("GET", path("/channels"))) out.push_back(to_channel(row, id_));
	return out;
}

std::optional<Channel> Guild::channel(const std::string& channel_id) const {
	if (!notify::is_snowflake(channel_id)) return std::nullopt;
	try {
		auto out = to_channel(request("GET", "/channels/" + channel_id), {});
		if (out.guild_id != id_) return std::nullopt;
		return out;
	} catch (const DiscordError& error) {
		if (error.unknown_channel()) return std::nullopt;
		throw;
	}
}

Channel Guild::create_channel(const NewChannel& channel, const std::string& reason) const {
	Json body{{"name", channel.name}, {"type", static_cast<int>(channel.type)}};
	if (channel.parent_id) body["parent_id"] = *channel.parent_id;
	if (!channel.topic.empty()) body["topic"] = channel.topic;
	if (!channel.overwrites.empty()) {
		body["permission_overwrites"] = Json::array();
		for (const auto& o : channel.overwrites) body["permission_overwrites"].push_back(overwrite_json(o));
	}
	return to_channel(request("POST", path("/channels"), body, reason), id_);
}

void Guild::rename_channel(const std::string& channel_id, const std::string& name) const { request("PATCH", "/channels/" + channel_id, Json{{"name", name}}); }

void Guild::set_topic(const std::string& channel_id, const std::string& topic) const { request("PATCH", "/channels/" + channel_id, Json{{"topic", topic}}); }

void Guild::move_channel(const std::string& channel_id, const std::optional<std::string>& parent_id, const std::string& reason) const {
	request("PATCH", "/channels/" + channel_id, Json{{"parent_id", parent_id ? Json(*parent_id) : Json(nullptr)}}, reason);
}

void Guild::set_overwrite(const std::string& channel_id, const Overwrite& overwrite, const std::string& reason) const {
	auto body = overwrite_json(overwrite);
	body.erase("id");
	request("PUT", "/channels/" + channel_id + "/permissions/" + overwrite.id, body, reason);
}

void Guild::replace_overwrites(const std::string& channel_id, const std::vector<Overwrite>& overwrites, const std::string& reason) const {
	Json rows = Json::array();
	for (const auto& o : overwrites) rows.push_back(overwrite_json(o));
	request("PATCH", "/channels/" + channel_id, Json{{"permission_overwrites", rows}}, reason);
}

std::vector<Json> Guild::messages(const std::string& channel_id, const std::optional<std::string>& before) const {
	std::vector<Json> out;
	const auto page = request("GET", "/channels/" + channel_id + "/messages?limit=100" + (before ? "&before=" + *before : ""));
	for (const auto& message : page) out.push_back(message);
	return out;
}

void Guild::delete_overwrite(const std::string& channel_id, const std::string& target_id, const std::string& reason) const {
	request("DELETE", "/channels/" + channel_id + "/permissions/" + target_id, std::nullopt, reason);
}

void Guild::create_role(const std::string& name, const std::string& reason) const {
	request("POST", path("/roles"), Json{{"name", name}, {"permissions", "0"}, {"hoist", false}, {"mentionable", false}}, reason);
}

void Guild::change_member_role(const std::string& user_id, const std::string& role_id, bool add, const std::string& reason) const {
	request(add ? "PUT" : "DELETE", path("/members/" + user_id + "/roles/" + role_id), std::nullopt, reason);
}

Member Guild::member(const std::string& user_id) const { return to_member(request("GET", path("/members/" + user_id))); }

std::vector<Member> Guild::members() const {
	std::vector<Member> out;
	std::string cursor;
	while (true) {
		const auto page = request("GET", path("/members?limit=" + std::to_string(kMemberPage) + (cursor.empty() ? "" : "&after=" + cursor)));
		auto highest = cursor;
		for (const auto& row : page) {
			out.push_back(to_member(row));
			if (highest.empty() || id_less(highest, out.back().user_id)) highest = out.back().user_id;
		}
		if (page.size() < kMemberPage) return out;
		if (highest == cursor) throw std::runtime_error("discord member list did not advance");
		cursor = highest;
	}
}

std::string Guild::bot_user_id() const {
	const auto id = org::text_of(request("GET", "/users/@me"), "id");
	if (!id) throw std::runtime_error("Discord bot user is unavailable");
	return *id;
}

std::vector<Channel> Guild::active_threads() const {
	std::vector<Channel> out;
	for (const auto& row : request("GET", path("/threads/active")).at("threads")) out.push_back(to_channel(row, id_));
	return out;
}

Guild::ArchivedThreads Guild::archived_threads(const std::string& channel_id, const std::optional<std::string>& before) const {
	const auto page = request("GET", "/channels/" + channel_id + "/threads/archived/public?limit=100" + (before ? "&before=" + lapilli::url::encode_uri_component(*before) : ""));
	ArchivedThreads out;
	for (const auto& row : page.at("threads")) out.threads.push_back(to_channel(row, id_));
	if (page.value("has_more", false) && !page.at("threads").empty()) {
		const auto& last = page.at("threads").back();
		if (last.contains("thread_metadata")) out.next = org::text_of(last.at("thread_metadata"), "archive_timestamp");
	}
	return out;
}

Json Guild::message(const std::string& channel_id, const std::string& message_id) const { return request("GET", "/channels/" + channel_id + "/messages/" + message_id); }

void Guild::react(const std::string& channel_id, const std::string& message_id, const std::string& emoji) const {
	request("PUT", "/channels/" + channel_id + "/messages/" + message_id + "/reactions/" + lapilli::url::encode_uri_component(emoji) + "/@me");
}

Json Guild::send(const std::string& channel_id, const Json& message) const { return request("POST", "/channels/" + channel_id + "/messages", message); }

void Guild::edit(const std::string& channel_id, const std::string& message_id, const Json& message) const {
	request("PATCH", "/channels/" + channel_id + "/messages/" + message_id, message);
}

} // namespace concordia::teams
