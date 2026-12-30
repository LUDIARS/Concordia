// Domain: knowledge-search
#include "knowledge_search/slack.hpp"

#include "shared/unicode.hpp"

#include <memory>
#include <stdexcept>

namespace concordia::knowledge_search {

namespace {

constexpr std::size_t kSectionMax = 2900;

Json object_at(const Json& value, const char* key) {
	if (!value.is_object()) return Json::object();
	const auto found = value.find(key);
	return found != value.end() && found->is_object() ? *found : Json::object();
}

void require(const slack::SlackCallResult& result) {
	if (!result.ok) throw std::runtime_error(result.error);
}

//thread が無ければ、最初の投稿のスレッドへ続ける
ReplyPort thread_reply(const slack::SlackWebApi& api, const std::string& channel, std::optional<std::string> first) {
	const auto thread = std::make_shared<std::optional<std::string>>(std::move(first));
	ReplyPort out;
	out.post = [&api, channel, thread](const std::string& text, std::optional<std::int64_t> trial_request_id) {
		Json body{{"channel", channel}, {"text", text}, {"unfurl_links", false}};
		if (*thread) body["thread_ts"] = **thread;
		if (trial_request_id) body["blocks"] = trial_blocks(text, *trial_request_id);
		const auto sent = api.call("chat.postMessage", body);
		require(sent);
		if (!*thread) *thread = org::text_of(*sent.body, "ts");
	};
	out.attach_html = [&api, channel, thread](const std::string& filename, const std::string& html, const std::string& comment) { require(api.upload_file(channel, *thread, filename, html, comment)); };
	out.where = [channel, thread] { return Json{{"channel", channel}, {"thread", org::or_null(*thread)}}; };
	return out;
}

void tell_step(const SlackDeps& deps, const char* method, const Json& body) {
	if (const auto told = deps.api->call(method, body); !told.ok) deps.log("knowledge search workflow step answer failed: " + told.error);
}
//ワークフローのステップ id の出力に、最後の本文を入れる
SearchDone step_output(const SlackDeps& deps, const std::string& id) {
	return [deps, id](const SearchOutcome& result) { tell_step(deps, "functions.completeSuccess", Json{{"function_execution_id", id}, {"outputs", Json{{"result", result.text}}}}); };
}

} // namespace

Json trial_blocks(const std::string& text, std::int64_t request_id) {
	auto chars = shared::to_code_points(text);
	if (chars.size() > kSectionMax) chars.resize(kSectionMax);
	const Json button{{"type", "button"}, {"action_id", kTrialActionId}, {"value", std::to_string(request_id)}, {"text", Json{{"type", "plain_text"}, {"text", kTrialButtonLabel}}}};
	return Json::array({Json{{"type", "section"}, {"text", Json{{"type", "mrkdwn"}, {"text", shared::from_code_points(chars)}}}}, Json{{"type", "actions"}, {"elements", Json::array({button})}}});
}

std::optional<SearchInput> mention_search(const std::string& team, const Json& event, const std::optional<std::string>& bot_user_id) {
	const auto at = [&](const char* key) { return org::text_of(event, key).value_or(""); };
	if (!at("subtype").empty() || !at("bot_id").empty() || at("user").empty() || at("channel").empty() || at("ts").empty() || at("user") == bot_user_id) return std::nullopt;
	auto command = parse_mention_command(at("text"), bot_user_id);
	if (command.kind == Command::Kind::none) return std::nullopt;
	return SearchInput{"slack:" + (team.empty() ? "-" : team) + ":" + at("channel") + ":" + at("ts"), at("channel"), at("thread_ts").empty() ? at("ts") : at("thread_ts"), at("user"), std::move(command)};
}

void answer_mention(const SlackDeps& deps, const SearchInput& input) { deps.service->search(input, thread_reply(*deps.api, input.channel, input.thread)); }

void answer_function(const SlackDeps& deps, const Json& event) {
	const auto id = org::text_of(event, "function_execution_id").value_or("");
	if (id.empty()) return;
	try {
		if (!deps.service) throw std::runtime_error("ナレッジ検索は有効になっていません");
		const auto inputs = object_at(event, "inputs");
		const auto channel = org::text_of(inputs, "channel_id").value_or("");
		if (channel.empty()) throw std::runtime_error("channel_id が指定されていません");
		const auto user = org::text_of(event, "user_id");
		auto reply = thread_reply(*deps.api, channel, std::nullopt);
		reply.where = [where = reply.where, id] {
			auto out = where();
			out["step"] = id;
			return out;
		};
		deps.service->search({"slack-function:" + id, channel, std::nullopt, user ? user : org::text_of(inputs, "user_id"), parse_workflow_query(org::text_of(inputs, "query"))},
			reply, step_output(deps, id));
	} catch (const std::exception& error) {
		deps.log(std::string("knowledge search workflow step failed: ") + error.what());
		tell_step(deps, "functions.completeError", Json{{"function_execution_id", id}, {"error", error.what()}});
	}
}

Service::Reopened reopen(const SlackDeps& deps, const Json& where) {
	const auto step = org::text_of(where, "step");
	Service::Reopened out;
	out.reply = thread_reply(*deps.api, org::text_of(where, "channel").value_or(""), org::text_of(where, "thread"));
	if (step) out.done = step_output(deps, *step);
	return out;
}

bool is_trial_action(const Json& payload) {
	const auto actions = payload.find("actions");
	return actions != payload.end() && actions->is_array() && !actions->empty() && actions->front().is_object() && org::text_of(actions->front(), "action_id") == std::string(kTrialActionId);
}

void answer_trial(const SlackDeps& deps, const Json& payload) {
	const auto id = parse_trial_value(org::text_of(payload.at("actions").front(), "value"));
	const auto channel = org::text_of(object_at(payload, "channel"), "id").value_or("");
	const auto user = org::text_of(object_at(payload, "user"), "id").value_or("");
	if (!id || channel.empty() || user.empty()) return;
	const auto message = object_at(payload, "message");
	const auto thread = org::text_of(message, "thread_ts");
	Json body{{"channel", channel}, {"user", user}, {"text", deps.service->trial(*id, deps.launch_allowed(user))}};
	if (const auto ts = thread ? thread : org::text_of(message, "ts")) body["thread_ts"] = *ts;
	if (const auto sent = deps.api->call("chat.postEphemeral", body); !sent.ok) deps.log("knowledge trial reply failed: " + sent.error);
}

} // namespace concordia::knowledge_search
