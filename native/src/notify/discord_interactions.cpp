#include "notify/discord_interactions.hpp"

#include <charconv>

namespace concordia::notify {

using lapilli::json::Json;

namespace {

std::optional<std::string> text_at(const Json& object, const char* key) {
	if (!object.is_object()) return std::nullopt;
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

} // namespace

std::string focused_value(const Json& options) {
	if (!options.is_array()) return {};
	for (const auto& option : options) {
		if (!option.is_object()) continue;
		if (option.value("focused", Json(false)) == true) return text_at(option, "value").value_or("");
		if (option.contains("options")) {
			if (auto inner = focused_value(option.at("options")); !inner.empty()) return inner;
		}
	}
	return {};
}

std::optional<InteractionContext> parse_command_interaction(const Json& data) {
	if (!data.is_object()) return std::nullopt;
	const auto type = data.find("type");
	if (type == data.end() || !type->is_number_integer() || (type->get<int>() != 2 && type->get<int>() != 4)) return std::nullopt;
	InteractionContext context;
	context.completing = type->get<int>() == 4;
	const auto id = text_at(data, "id");
	const auto token = text_at(data, "token");
	const auto application = text_at(data, "application_id");
	const auto channel = text_at(data, "channel_id");
	if (!id || !is_snowflake(*id) || !token || token->empty() || !application || !is_snowflake(*application)) return std::nullopt;
	context.id = *id;
	context.token = *token;
	context.application_id = *application;
	context.channel_id = channel.value_or("");
	context.guild_id = text_at(data, "guild_id");
	//ギルドの中では member.user、DM では user
	std::optional<std::string> user;
	if (const auto member = data.find("member"); member != data.end() && member->is_object() && member->contains("user")) {
		user = text_at(member->at("user"), "id");
		const auto held = text_at(*member, "permissions").value_or("0");
		std::from_chars(held.data(), held.data() + held.size(), context.member_permissions);
	} else if (const auto u = data.find("user"); u != data.end()) {
		user = text_at(*u, "id");
	}
	if (!user || !is_snowflake(*user)) return std::nullopt;
	context.user_id = *user;
	const auto body = data.find("data");
	if (body == data.end() || !body->is_object()) return std::nullopt;
	const auto name = text_at(*body, "name");
	if (!name || name->empty()) return std::nullopt;
	context.command = *name;
	if (const auto options = body->find("options"); options != body->end() && options->is_array()) context.options = *options;
	if (const auto resolved = body->find("resolved"); resolved != body->end() && resolved->is_object()) context.resolved = *resolved;
	return context;
}

InteractionRouter::InteractionRouter(std::vector<SlashCommand> commands, std::string guild_id, const DiscordRest& rest,
	std::function<void(const std::string&)> warn)
	: commands_(std::move(commands)), guild_id_(std::move(guild_id)), rest_(rest), warn_(std::move(warn)) {}

InteractionReply InteractionRouter::decide(const InteractionContext& context) const {
	if (!context.guild_id || *context.guild_id != guild_id_) return {std::string(kInteractionOutsideGuild), true};
	for (const auto& command : commands_) {
		if (command.name != context.command) continue;
		try {
			return command.run(context);
		} catch (const std::exception& error) {
			warn_("discord command /" + command.name + " failed: " + error.what());
			return {std::string(kInteractionFailed), true};
		}
	}
	return {std::string(kInteractionUnknownCommand), true};
}

const SlashCommand* InteractionRouter::find(const InteractionContext& context) const {
	if (!context.guild_id || *context.guild_id != guild_id_) return nullptr;
	for (const auto& command : commands_) {
		if (command.name == context.command) return &command;
	}
	return nullptr;
}

void InteractionRouter::send_original(const InteractionContext& context, const InteractionReply& reply) const {
	Json message = Json::object();
	if (!reply.content.empty() || reply.embeds.empty()) message["content"] = reply.content;
	if (!reply.embeds.empty()) message["embeds"] = reply.embeds;
	Json allowed = Json::object();
	allowed["parse"] = Json::array();
	//見せる範囲は考え中のときに決まっている
	message["allowed_mentions"] = std::move(allowed);
	const auto sent = rest_.call("PATCH", "/webhooks/" + context.application_id + "/" + context.token + "/messages/@original", message);
	if (!sent.ok) warn_("discord interaction /" + context.command + " reply failed: " + sent.error);
}

void InteractionRouter::callback(const InteractionContext& context, int type, Json data) const {
	const auto sent = rest_.call("POST", "/interactions/" + context.id + "/" + context.token + "/callback", Json{{"type", type}, {"data", std::move(data)}});
	if (!sent.ok) warn_("discord interaction /" + context.command + " reply failed: " + sent.error);
}

//候補を出せないときは空の一覧 (入力はそのまま続けられる)
void InteractionRouter::complete(const InteractionContext& context, const SlashCommand* command) const {
	Json choices = Json::array();
	try {
		if (command != nullptr && command->choices) choices = command->choices(context);
	} catch (const std::exception& error) {
		warn_("discord command /" + context.command + " choices failed: " + error.what());
	}
	callback(context, 8, Json{{"choices", std::move(choices)}});
}

void InteractionRouter::handle(const Json& data) const {
	auto context = parse_command_interaction(data);
	if (!context) return;
	const SlashCommand* command = find(*context);
	if (context->completing) return complete(*context, command);
	if (command != nullptr && command->modal) {
		try {
			if (auto modal = command->modal(*context); !modal.is_null()) return callback(*context, 9, std::move(modal));
		} catch (const std::exception& error) {
			warn_("discord command /" + command->name + " modal failed: " + error.what());
		}
	}
	if (command != nullptr && command->guard) {
		std::optional<InteractionReply> denied;
		try {
			denied = command->guard(*context);
		} catch (const std::exception& error) {
			warn_("discord command /" + command->name + " guard failed: " + error.what());
			denied = InteractionReply{std::string(kInteractionFailed), true, Json::array()};
		}
		if (denied) {
			callback(*context, 4, Json{{"content", denied->content}, {"flags", 64}, {"allowed_mentions", Json{{"parse", Json::array()}}}});
			return;
		}
	}
	const bool defer = command != nullptr && command->defer && is_snowflake(context->application_id);
	if (defer) {
		//DEFERRED_CHANNEL_MESSAGE_WITH_SOURCE。既定は本人にだけ見せる「考え中」
		Json body = Json::object();
		body["type"] = 5;
		Json flags = Json::object();
		if (!command->defer_public) flags["flags"] = 64;
		body["data"] = std::move(flags);
		const auto sent = rest_.call("POST", "/interactions/" + context->id + "/" + context->token + "/callback", body);
		if (!sent.ok) {
			warn_("discord interaction /" + context->command + " defer failed: " + sent.error);
			return;
		}
		const InteractionContext base = *context;
		context->edit = [this, base](const std::string& content) { send_original(base, InteractionReply{content, false, Json::array()}); };
		if (command->post) {
			auto job = [this, context = *context] { send_original(context, decide(context)); };
			bool queued = false;
			try {
				queued = command->post(*context, job);
			} catch (const std::exception& error) {
				warn_("discord interaction /" + context->command + " queue failed: " + error.what());
			}
			if (!queued) send_original(*context, InteractionReply{std::string(kInteractionBusy), true, Json::array()});
			return;
		}
		send_original(*context, decide(*context));
		return;
	}
	const auto reply = decide(*context);
	Json message = Json::object();
	if (!reply.content.empty() || reply.embeds.empty()) message["content"] = reply.content;
	if (!reply.embeds.empty()) message["embeds"] = reply.embeds;
	Json allowed = Json::object();
	allowed["parse"] = Json::array();
	if (reply.ephemeral) message["flags"] = 64;
	message["allowed_mentions"] = std::move(allowed);
	callback(*context, 4, std::move(message));	//CHANNEL_MESSAGE_WITH_SOURCE
}

Json InteractionRouter::definitions() const {
	Json out = Json::array();
	for (const auto& command : commands_) {
		Json item = Json::object();
		item["name"] = command.name;
		item["description"] = command.description;
		item["type"] = 1;
		if (!command.options.empty()) item["options"] = command.options;
		if (command.default_member_permissions) item["default_member_permissions"] = *command.default_member_permissions;
		if (command.guild_only) item["dm_permission"] = false;
		out.push_back(std::move(item));
	}
	return out;
}

bool InteractionRouter::register_commands(const std::string& application_id) const {
	if (!is_snowflake(application_id) || !is_snowflake(guild_id_)) return false;
	const auto sent = rest_.call("PUT", "/applications/" + application_id + "/guilds/" + guild_id_ + "/commands", definitions());
	if (!sent.ok) warn_("discord command registration failed: " + sent.error);
	return sent.ok;
}

bool InteractionRouter::add_commands(const std::string& application_id) const {
	if (!is_snowflake(application_id) || !is_snowflake(guild_id_)) return false;
	for (const auto& definition : definitions()) {
		const auto sent = rest_.call("POST", "/applications/" + application_id + "/guilds/" + guild_id_ + "/commands", definition);
		if (sent.ok) continue;
		warn_("discord command registration failed: " + sent.error);
		return false;
	}
	return true;
}

} // namespace concordia::notify
