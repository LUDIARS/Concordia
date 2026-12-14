#include "notify/discord_commands.hpp"

#include "shared/text.hpp"

#include <lapilli/text.hpp>

namespace concordia::notify {

using lapilli::json::Json;

SlashCommand budget_command() {
	SlashCommand command;
	command.name = "budget";
	command.description = "AI の相談の上限と使用の問い合わせ先を案内する (本人にだけ表示)";
	command.run = [](const InteractionContext&) { return InteractionReply{std::string(kSelfBudgetGuidance), true}; };
	return command;
}

namespace {

std::string label(const std::string& display) {
	if (display == "ok") return "正常";
	if (display == "degraded") return "一部に問題";
	if (display == "blocked") return "止まっている";
	if (display == "unreachable") return "届かない";
	if (display == "stale") return "観測が古い";
	return "不明";
}

std::string safe(const std::string& text, std::size_t max) {
	std::string out = shared::clip_text(text, max);
	for (auto& c : out) {
		if (c == '`' || c == '*' || c == '_' || c == '~' || c == '|' || c == '<' || c == '>' || c == '@' || c == '[' || c == ']') c = ' ';
	}
	return out;
}

} // namespace

std::string render_stat(const StatInputs& inputs) {
	std::string out = "## Concordia の状態\n動作: " + inputs.mode;
	const auto services = inputs.hub.contains("services") && inputs.hub["services"].is_array() ? inputs.hub["services"] : Json::array();
	std::size_t unreachable = 0;
	std::size_t stale = 0;
	std::size_t attention = 0;
	std::string lines;
	std::size_t omitted = 0;
	for (const auto& service : services) {
		const auto display = service.value("display", std::string("unknown"));
		if (display == "unreachable") ++unreachable;
		if (display == "stale") ++stale;
		const auto cards = service.contains("attention") && service["attention"].is_array() ? service["attention"].size() : 0u;
		attention += cards;
		std::string line = "\n- " + safe(service.value("name", service.value("code", std::string("?"))), 60) + ": " + label(display);
		if (cards) line += " (要注意 " + std::to_string(cards) + ")";
		//Discord の 2000 文字に収める (行の途中では切らない)
		if (omitted || lapilli::text::js_length(lines) + lapilli::text::js_length(line) > 1600) {
			++omitted;
			continue;
		}
		lines += line;
	}
	out += "\nHub: " + std::to_string(services.size()) + " サービス (届かない " + std::to_string(unreachable) + "・観測が古い " +
		std::to_string(stale) + "・要注意 " + std::to_string(attention) + ")";
	out += lines;
	if (omitted) out += "\n- ほか " + std::to_string(omitted) + " サービス";
	out += "\n開いている管制カード: " + (inputs.open_cards ? std::to_string(*inputs.open_cards) + " 件" : std::string("(DB なし)"));
	return out;
}

SlashCommand stat_command(std::function<StatInputs()> read) {
	SlashCommand command;
	command.name = "stat";
	command.description = "Concordia の状態 (Hub のサービスと開いている管制カード) を本人にだけ表示";
	command.run = [read = std::move(read)](const InteractionContext&) { return InteractionReply{render_stat(read()), true}; };
	return command;
}

} // namespace concordia::notify
