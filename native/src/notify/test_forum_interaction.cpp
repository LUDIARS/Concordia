// Domain: chat-platforms
// 審査の掲示のボタンの受け口 (P7j)。説明は test_forum_interaction.hpp。
#include "notify/test_forum_interaction.hpp"

#include "notify/discord_interactions.hpp"
#include "notify/test_forum_controls.hpp"

#include <stdexcept>

namespace concordia::notify {

namespace {

using lapilli::Json;

constexpr int kComponentInteraction = 3;
constexpr int kComponentButton = 2;
constexpr int kCallbackMessage = 4;
constexpr int kCallbackUpdateMessage = 7;
constexpr int kFlagEphemeral = 64;

std::string text_at(const Json& value, const char* key) {
	if (!value.is_object()) return {};
	const auto found = value.find(key);
	return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}

Json no_mentions() { return Json{{"parse", Json::array()}}; }

Json ephemeral_message(std::string_view content) {
	return Json{{"content", std::string(content)}, {"flags", kFlagEphemeral}, {"allowed_mentions", no_mentions()}};
}

Json view_message(MergeView view, const TestSurfaceRow& row) {
	if (view == MergeView::controls) {
		const auto payload = render_test_forum_controls(row);
		return Json{{"content", payload.content}, {"components", payload.components}, {"allowed_mentions", no_mentions()}};
	}
	if (view == MergeView::merge_button) return Json{{"components", merge_button_rows(row.id)}};
	return Json{{"components", Json::array()}};
}

void reply(const TestForumButtonDeps& deps, const ComponentInteraction& interaction, std::string_view content) {
	deps.responder.callback(interaction, Json{{"type", kCallbackMessage}, {"data", ephemeral_message(content)}});
}

} // namespace

std::optional<ComponentInteraction> parse_component_interaction(const Json& data) {
	if (!data.is_object()) return std::nullopt;
	const auto type = data.find("type");
	if (type == data.end() || !type->is_number_integer() || type->get<int>() != kComponentInteraction) return std::nullopt;
	ComponentInteraction out;
	out.id = text_at(data, "id");
	out.token = text_at(data, "token");
	out.application_id = text_at(data, "application_id");
	if (const auto guild = text_at(data, "guild_id"); !guild.empty()) out.guild_id = guild;
	out.channel_id = text_at(data, "channel_id");
	if (const auto member = data.find("member"); member != data.end() && member->is_object()) {
		if (const auto user = member->find("user"); user != member->end()) out.user_id = text_at(*user, "id");
	}
	if (out.user_id.empty()) {
		if (const auto user = data.find("user"); user != data.end()) out.user_id = text_at(*user, "id");
	}
	const auto component = data.find("data");
	if (component == data.end() || !component->is_object()) return std::nullopt;
	out.custom_id = text_at(*component, "custom_id");
	if (const auto kind = component->find("component_type"); kind != component->end() && kind->is_number_integer()) out.component_type = kind->get<int>();
	if (const auto message = data.find("message"); message != data.end()) out.message_id = text_at(*message, "id");
	if (!is_snowflake(out.id) || out.token.empty() || !is_snowflake(out.application_id) || !is_snowflake(out.user_id) || out.custom_id.empty()) {
		return std::nullopt;
	}
	return out;
}

std::optional<ModalSubmit> parse_modal_submit(const Json& data) {
	if (!data.is_object() || data.value("type", Json(0)) != 5 || !data.contains("data") || !data.at("data").is_object()) return std::nullopt;
	//本人・サーバー・トークンの読み方は部品と同じ
	auto as_component = data;
	as_component["type"] = 3;
	auto base = parse_component_interaction(as_component);
	if (!base) return std::nullopt;
	ModalSubmit out{std::move(*base), {}};
	const auto rows = data.at("data").value("components", Json::array());
	if (!rows.is_array()) return std::nullopt;
	for (const auto& row : rows) {
		if (!row.is_object()) continue;
		const auto fields = row.value("components", Json::array());
		for (const auto& field : fields) {
			if (const auto id = text_at(field, "custom_id"); !id.empty()) out.fields[id] = text_at(field, "value");
		}
	}
	return out;
}

ComponentResponder rest_component_responder(const DiscordRest& rest) {
	ComponentResponder responder;
	const DiscordRest* r = &rest;
	responder.callback = [r](const ComponentInteraction& interaction, const Json& body) {
		const auto sent = r->call("POST", "/interactions/" + interaction.id + "/" + interaction.token + "/callback", body);
		if (!sent.ok) throw std::runtime_error("discord interaction callback failed: " + sent.error);
	};
	responder.follow_up = [r](const ComponentInteraction& interaction, const Json& message) {
		const auto sent = r->call("POST", "/webhooks/" + interaction.application_id + "/" + interaction.token, message);
		if (!sent.ok) throw std::runtime_error("discord interaction follow-up failed: " + sent.error);
	};
	responder.edit_original = [r](const ComponentInteraction& interaction, const Json& message) {
		const auto sent = r->call("PATCH", "/webhooks/" + interaction.application_id + "/" + interaction.token + "/messages/@original", message);
		if (!sent.ok) throw std::runtime_error("discord interaction edit failed: " + sent.error);
	};
	return responder;
}

bool handle_test_forum_component(const ComponentInteraction& interaction, const TestForumButtonDeps& deps) {
	const auto control = parse_test_control_id(interaction.custom_id);
	if (!control) return false;
	if (!interaction.guild_id || *interaction.guild_id != deps.guild_id) {
		reply(deps, interaction, kInteractionOutsideGuild);
		return true;
	}
	if (deps.merge.surfaces == nullptr) {
		reply(deps, interaction, "テスト操作の準備ができていません。Bot の設定を確認してください。");
		return true;
	}
	const auto surface = deps.merge.surfaces->find_open(control->surface_id);
	if (!surface) {
		reply(deps, interaction, "このテスト候補は既に閉じられたため操作できません。");
		return true;
	}
	if (control->action != "merge") {
		reply(deps, interaction, kTestStartUnavailableReply);
		return true;
	}
	if (interaction.component_type != kComponentButton) {
		reply(deps, interaction, kTestControlLegacyReply);
		return true;
	}
	MergeInteraction merge;
	merge.user_id = interaction.user_id;
	merge.message_id = interaction.message_id;
	merge.reply = [&](const std::string& content) { reply(deps, interaction, content); };
	merge.update = [&](MergeView view, const TestSurfaceRow& row) {
		deps.responder.callback(interaction, Json{{"type", kCallbackUpdateMessage}, {"data", view_message(view, row)}});
	};
	merge.follow_up = [&](const std::string& content) { deps.responder.follow_up(interaction, ephemeral_message(content)); };
	merge.edit_reply = [&](MergeView view, const TestSurfaceRow& row) { deps.responder.edit_original(interaction, view_message(view, row)); };
	merge_test(merge, surface, deps.merge);
	return true;
}

} // namespace concordia::notify
