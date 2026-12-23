#include "sprints/input.hpp"

#include "sprints/card.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::sprints {

namespace {

constexpr int kMessage = 4;
constexpr int kModal = 9;
constexpr int kEphemeral = 64;
constexpr int kButton = 2;
constexpr int kParagraph = 2;
constexpr std::int64_t kChoiceTtlMs = 600000;
constexpr std::size_t kMaxReason = 2000;
constexpr const char* kSaved = "回答を保存しました。Actioで本人・チーム権限と対象版を確認中です。反映結果はこのスレッドへ通知します。";
constexpr const char* kDenied = "このスプリント回答を受け付ける権限を確認できません。";

Json message(const std::string& content) {
	return Json{{"type", kMessage}, {"data", Json{{"content", content}, {"flags", kEphemeral}, {"allowed_mentions", Json{{"parse", Json::array()}}}}}};
}

Json refusal(const std::exception& error) { return message(lapilli::text::js_slice(std::string("Error: ") + error.what(), 0, 1500)); }

struct Pressed {
	std::string dialogue_id;
	std::int64_t revision = 0;
	std::string action;
};
//sd:<24 桁の 16 進>:<版>:<選び>
std::optional<Pressed> parse_press(const std::string& custom_id) {
	const auto parts = lapilli::text::split(custom_id, ':');
	if (parts.size() != 4 || parts[1].size() != 24 || choice_label(parts[3]).empty()) return std::nullopt;
	if (!std::all_of(parts[1].begin(), parts[1].end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) return std::nullopt;
	Pressed out{parts[1], 0, parts[3]};
	const auto [end, error] = std::from_chars(parts[2].data(), parts[2].data() + parts[2].size(), out.revision);
	if (error != std::errc() || end != parts[2].data() + parts[2].size()) return std::nullopt;
	return out;
}

Json input_row(const char* id, const char* label, bool required) {
	return Json{{"type", 1}, {"components", Json::array({Json{{"type", 4}, {"custom_id", id}, {"label", label}, {"style", kParagraph}, {"required", required}, {"max_length", kMaxReason}}})}};
}

Json reason_modal(const Choice& choice, const Dialogue& dialogue) {
	Json rows = Json::array({input_row("reason", "判断の理由・確認した内容", true)});
	if (choice.action == "reject") rows.push_back(input_row("taskIds", "未達のタスクID（カンマ・空白区切り）", dialogue.projection.at("phase") != "planning"));
	return Json{{"type", kModal}, {"data", Json{{"custom_id", "sdm:" + choice.id}, {"title", std::string(choice_label(choice.action)) + " / 版 " + std::to_string(choice.revision)},
		{"components", std::move(rows)}}}};
}

//カンマと空白で分け、重なりを除く
std::vector<std::string> split_task_ids(const std::string& text) {
	std::vector<std::string> out;
	std::string current;
	const auto flush = [&] {
		if (!current.empty() && std::find(out.begin(), out.end(), current) == out.end()) out.push_back(current);
		current.clear();
	};
	for (const auto& unit : lapilli::text::js_split(text, "")) {
		if (unit == "," || lapilli::text::js_trim(unit).empty()) flush();
		else current += unit;
	}
	flush();
	return out;
}

std::string event_id(const notify::ComponentInteraction& interaction) { return "discord:" + interaction.guild_id.value_or("") + ":" + interaction.id; }

bool may_answer(const InputDeps& deps, const notify::ComponentInteraction& interaction) {
	return interaction.guild_id == deps.guild_id && !interaction.channel_id.empty() && deps.allowed(interaction.user_id);
}

Json press(const InputDeps& deps, const notify::ComponentInteraction& interaction) {
	const auto pressed = parse_press(interaction.custom_id);
	if (!pressed || interaction.component_type != kButton) throw std::runtime_error("確認カードを検証できません。");
	const auto dialogue = deps.ledger->by_id(pressed->dialogue_id);
	if (!dialogue || dialogue->card_id != interaction.message_id) throw std::runtime_error("現在の確認カードではありません。");
	assert_human_choice(*dialogue, pressed->revision, interaction.channel_id, *interaction.guild_id);
	const Choice choice{deps.new_uuid(), dialogue->id, interaction.user_id, *interaction.guild_id, interaction.channel_id, dialogue->revision(), pressed->action, deps.now_ms() + kChoiceTtlMs};
	deps.ledger->issue_choice(choice);
	if (choice.action != "approve") return reason_modal(choice, *dialogue);
	//承認は押した時点で決まる。差し戻し・保留などは理由を残す
	deps.ledger->consume_choice(choice.id, {event_id(interaction), interaction.user_id, *interaction.guild_id, interaction.channel_id, "Discord の承認ボタン (OK)", {}});
	return message(kSaved);
}

} // namespace

std::optional<ModalSubmit> parse_modal_submit(const Json& data) {
	if (!data.is_object() || data.value("type", Json(0)) != 5 || !data.contains("data") || !data.at("data").is_object()) return std::nullopt;
	//本人・サーバー・トークンの読み方は部品と同じ
	auto as_component = data;
	as_component["type"] = 3;
	auto base = notify::parse_component_interaction(as_component);
	if (!base) return std::nullopt;
	ModalSubmit out{std::move(*base), {}};
	const auto rows = data.at("data").value("components", Json::array());
	if (!rows.is_array()) return std::nullopt;
	for (const auto& row : rows) {
		if (!row.is_object()) continue;
		for (const auto& field : row.value("components", Json::array())) {
			if (const auto id = org::text_of(field, "custom_id")) out.fields[*id] = org::text_of(field, "value").value_or("");
		}
	}
	return out;
}

std::optional<Json> answer_button(const InputDeps& deps, const notify::ComponentInteraction& interaction) {
	if (!interaction.custom_id.starts_with("sd:")) return std::nullopt;
	if (!may_answer(deps, interaction)) return message(kDenied);
	try {
		return press(deps, interaction);
	} catch (const std::exception& error) {
		return refusal(error);
	}
}

std::optional<Json> answer_modal(const InputDeps& deps, const ModalSubmit& submit) {
	const auto& interaction = submit.base;
	if (!interaction.custom_id.starts_with("sdm:")) return std::nullopt;
	if (!may_answer(deps, interaction)) return message(kDenied);
	const auto field = [&](const char* name) {
		const auto it = submit.fields.find(name);
		return it == submit.fields.end() ? std::string() : it->second;
	};
	try {
		const auto reason = lapilli::text::js_trim(field("reason"));
		if (reason.empty() || lapilli::text::js_length(reason) > kMaxReason) throw std::runtime_error("判断理由を入力してください。");
		deps.ledger->consume_choice(interaction.custom_id.substr(4),
			{event_id(interaction), interaction.user_id, *interaction.guild_id, interaction.channel_id, reason, split_task_ids(field("taskIds"))});
		return message(kSaved);
	} catch (const std::exception& error) {
		return refusal(error);
	}
}

} // namespace concordia::sprints
