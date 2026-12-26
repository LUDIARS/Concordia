// Domain: chat-platforms
#include "slack/slash.hpp"

#include "shared/text.hpp"
#include "slack/text.hpp"

#include <lapilli/text.hpp>

namespace concordia::slack {

using lapilli::json::Json;

namespace {

std::string label(const std::string& display) {
	if (display == "ok") return "正常";
	if (display == "degraded") return "一部に問題";
	if (display == "blocked") return "止まっている";
	if (display == "unreachable") return "届かない";
	if (display == "stale") return "観測が古い";
	return "不明";
}

//サービスの名前などを mrkdwn の飾りにさせない (Discord の /stat と同じ考え)
std::string safe(const std::string& text, std::size_t max) {
	std::string out = shared::clip_text(text, max);
	for (auto& c : out) {
		if (c == '`' || c == '*' || c == '_' || c == '~' || c == '|' || c == '<' || c == '>' || c == '@' || c == '!') c = ' ';
	}
	return out;
}

bool is_dropped_sub(const std::string& sub) { return sub == "spawn" || sub == "end" || sub == "rename"; }

std::string run_sub(const SlashDeps& deps, const SlashText& parsed) {
	const auto& sub = parsed.sub;
	if (sub == "stat") return slack::render_stat(deps.read_stat());
	if (sub == "prs" || sub == "pr") return deps.read_prs ? deps.read_prs() : std::string(kSlashPrsUnavailable);
	if (sub == "help" || sub.empty()) return format_help();
	if (is_dropped_sub(sub)) return std::string(kSlashUnknownCommand);
	//TS 版と同じく、知らないサブコマンドは打った語を添えてヘルプを返す
	std::string echo = safe(sub, 40);
	if (!parsed.args.empty()) echo += " " + safe(parsed.args, 100);
	return "未知のサブコマンド: `" + echo + "`\n" + format_help();
}

} // namespace

std::string format_help() {
	return "*Concordia slash*\n"
		   "• `/concordia stat` — Concordia の状態 (Hub のサービスと開いている管制カード)\n"
		   "• `/concordia prs` — PR キュー\n"
		   "• `/concordia help` — このヘルプ";
}

std::string render_stat(const notify::StatInputs& inputs) {
	std::string out = "*Concordia の状態*\n動作: " + safe(inputs.mode, 20);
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
		std::string line = "\n• " + safe(service.value("name", service.value("code", std::string("?"))), 60) + ": " + label(display);
		if (cards) line += " (要注意 " + std::to_string(cards) + ")";
		//section の 3000 字に収める (行の途中では切らない。Discord の /stat と同じ上限)
		if (omitted || lapilli::text::js_length(lines) + lapilli::text::js_length(line) > 1600) {
			++omitted;
			continue;
		}
		lines += line;
	}
	out += "\nHub: " + std::to_string(services.size()) + " サービス (届かない " + std::to_string(unreachable) + "・観測が古い " +
		std::to_string(stale) + "・要注意 " + std::to_string(attention) + ")";
	out += lines;
	if (omitted) out += "\n• ほか " + std::to_string(omitted) + " サービス";
	out += "\n開いている管制カード: " + (inputs.open_cards ? std::to_string(*inputs.open_cards) + " 件" : std::string("(DB なし)"));
	return out;
}

std::string decide_slash(const SlashDeps& deps, const SlashEnvelope& envelope) {
	const auto team = deps.team_id ? deps.team_id() : std::nullopt;
	if (!team || envelope.team_id != *team) return neutralize(kSlashOutsideTeam);
	if (envelope.channel_id != deps.channel_id) return neutralize(kSlashOutsideChannel);
	std::string out;
	try {
		//TS 版と同じ振り分け: /co-spawn は起動 (C++ 版には無い)、/co-<sub> はその sub、ほかは text をそのまま読む
		const std::string co = sub_from_co_command(envelope.command);
		if (co == "spawn") {
			out = std::string(kSlashUnknownCommand);
		} else if (!co.empty()) {
			auto parsed = parse_slash_text(co + " " + envelope.text);
			out = run_sub(deps, parsed);
		} else {
			out = run_sub(deps, parse_slash_text(envelope.text));
		}
	} catch (const std::exception& error) {
		if (deps.warn) deps.warn(std::string("slack slash command failed: ") + error.what());
		out = std::string(kSlashFailed);
	}
	return neutralize(truncate_for_slack(out));
}

Json slash_payload(const std::string& text) {
	Json payload = Json::object();
	payload["response_type"] = "ephemeral";
	payload["text"] = text;
	return payload;
}

} // namespace concordia::slack
