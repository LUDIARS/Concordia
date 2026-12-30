// Domain: chat-platforms
// Slack のテストで共に使う設定・カード・要求の作り方 (slack・slack_runtime・slack_socket)
#pragma once
#include "control_cards/reminder.hpp"
#include "control_cards/schema.hpp"
#include "shared/secret_box.hpp"
#include "slack/config.hpp"
#include "slack/runtime.hpp"
#include "slack/slash.hpp"
#include "slack/socket_mode.hpp"
#include "slack/socket_mode_session.hpp"
#include "slack/text.hpp"
#include "slack/web_api.hpp"
#include "web_push/reminder_fanout.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

namespace concordia::test::slack_kit {

using namespace concordia;
using namespace concordia::slack;
using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using namespace std::chrono_literals;

inline bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

inline const std::string kTeam = "T0TEAM0001";
inline const std::string kHub = "C0HUB00001";

inline EnvLookup env_of(const std::map<std::string, std::string>& values) {
	return [values](const char* name) -> std::optional<std::string> {
		const auto it = values.find(name);
		return it == values.end() ? std::nullopt : std::optional<std::string>(it->second);
	};
}

inline std::map<std::string, std::string> base_env() {
	return {{"CONCORDIA_SLACK_ENABLED", "1"}, {"CONCORDIA_SLACK_BOT_TOKEN", "xoxb-env-secret"}, {"CONCORDIA_SLACK_CHANNEL_ID", kHub}};
}

inline std::string key32() { return std::string(32, 'k'); }

inline ClientResponse json_response(int status, const std::string& body) {
	ClientResponse r;
	r.status = status;
	r.body = body;
	return r;
}

inline std::string header_of(const ClientRequest& request, const std::string& name) {
	for (const auto& [k, v] : request.headers) {
		if (k == name) return v;
	}
	return {};
}

inline control_cards::ControlCard card(std::string id = "card-1", std::optional<std::string> owner = std::nullopt) {
	control_cards::ControlCard c;
	c.id = std::move(id);
	c.summary = "Actio のタスクを確かめてほしい";
	c.project = "actio";
	c.state = control_cards::CardState::open;
	c.remind_at = 1000;
	c.raised_at = 1;
	c.owner_user_id = std::move(owner);
	return c;
}

inline notify::StatInputs stat_inputs() {
	notify::StatInputs inputs;
	inputs.mode = "solo";
	Json services = Json::array();
	services.push_back(Json{{"code", "actio"}, {"name", "Actio <!channel>"}, {"display", "ok"}, {"attention", Json::array()}});
	services.push_back(Json{{"code", "memoria"}, {"name", "Memoria"}, {"display", "unreachable"}, {"attention", Json::array({1, 2})}});
	inputs.hub = Json{{"services", services}};
	inputs.open_cards = 3;
	return inputs;
}

inline SlashDeps slash_deps(std::optional<std::string> team = kTeam) {
	SlashDeps deps;
	deps.channel_id = kHub;
	deps.team_id = [team] { return team; };
	deps.read_stat = [] { return stat_inputs(); };
	return deps;
}

inline SlashEnvelope envelope(const std::string& text, const std::string& command = "/concordia") {
	SlashEnvelope e;
	e.envelope_id = "env-1";
	e.command = command;
	e.text = text;
	e.team_id = kTeam;
	e.channel_id = kHub;
	e.user_id = "U0USER0001";
	return e;
}

} // namespace concordia::test::slack_kit
