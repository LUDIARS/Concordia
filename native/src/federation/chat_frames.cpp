// Domain: federation
#include "federation/chat_frames.hpp"

#include "federation/frame_reader.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace concordia::federation {

namespace {

using frame_reader::fail;
using frame_reader::Reader;
using lapilli::Json;

constexpr std::int64_t kMaxInt = static_cast<std::int64_t>(frame_reader::kMaxSafeInteger);
constexpr std::size_t kMaxRunId = 200;
constexpr std::size_t kMaxRequestId = 100;
constexpr std::size_t kMaxMessageId = 100;
//文と欄の長さは、フレームの 64KB で頭打ちになる。切るのは中継
constexpr std::size_t kFrameBound = 64 * 1024;

constexpr std::array<std::string_view, 8> kRoles = {"user", "assistant", "thinking", "tool", "task", "question", "permission", "system"};
constexpr std::array<std::string_view, 6> kStates = {"active", "idle", "waiting", "ended", "archived", "unknown"};

template <std::size_t N>
bool one_of(const std::array<std::string_view, N>& names, std::string_view text) {
	return std::find(names.begin(), names.end(), text) != names.end();
}

//決まった語の形 (英小文字と _) でない物は unknown にする。ここへ文章が入っても、画面と記録へ流さない
std::string code_word(const std::string& text) {
	const bool ok = !text.empty() && text.size() <= 40 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; });
	return ok ? text : "unknown";
}

bool flag(const Reader& r, const std::string& key) {
	const Json* value = r.find(key);
	return value && value->is_boolean() && value->get<bool>();
}

//無い・null は無し。文字列でなければ誤り
std::optional<std::string> nullable_text(const Reader& r, const std::string& key) {
	const Json* value = r.find(key);
	if (!value || value->is_null()) return std::nullopt;
	return r.string(key, 0, kFrameBound);
}

std::optional<std::string> state_of(const Reader& r) {
	const auto text = nullable_text(r, "state");
	if (!text) return std::nullopt;
	return one_of(kStates, *text) ? *text : "unknown";
}

std::string read_result(const Reader& r) {
	auto result = r.string("result", 1, 40);
	if (result != "accepted" && result != "rejected" && result != "unknown") fail("result: invalid enum value");
	return result;
}

ChatTool read_tool(const Json& value, const std::string& path) {
	const Reader r(value, path);
	ChatTool tool;
	tool.name = r.string("name", 0, kFrameBound);
	if (const Json* ok = r.find("ok"); ok && ok->is_boolean()) tool.ok = ok->get<bool>();
	tool.summary = nullable_text(r, "summary");
	tool.error = nullable_text(r, "error");
	return tool;
}

ChatPrompt read_prompt(const Json& value, const std::string& path) {
	const Reader r(value, path);
	ChatPrompt prompt;
	prompt.id = r.string("id", 1, kChatMaxPromptId);
	const Json* options = r.find("options");
	if (options && !options->is_null()) {
		if (!options->is_array()) fail(r.at("options") + ": array expected");
		//上限を超えた選択肢は見せない (番号は頭から数えるので、残りの答えは変わらない)
		for (const auto& option : *options) {
			if (prompt.options.size() >= kChatMaxOptions) break;
			if (!option.is_string()) fail(r.at("options") + ": string expected");
			prompt.options.push_back(option.get<std::string>());
		}
	}
	prompt.multiple = flag(r, "multiple");
	prompt.answered = flag(r, "answered");
	return prompt;
}

ChatMessage read_message(const Json& value) {
	const Reader r(value, "message");
	ChatMessage out;
	out.id = r.string("id", 1, kMaxMessageId);
	out.rev = r.integer("rev", 0, kMaxInt);
	out.seq = r.integer("seq", 0, kMaxInt);
	out.role = r.string("role", 1, 40);
	if (!one_of(kRoles, out.role)) out.role = "system";	//先の版で増えた役も、文は見せる
	out.text = r.string("text", 0, kFrameBound);
	out.created_at = r.integer("created_at", 0, kMaxInt);
	const Json* tool = r.find("tool");
	if (out.role == "tool" && tool && !tool->is_null()) out.tool = read_tool(*tool, "message.tool");
	const Json* prompt = r.find("prompt");
	if ((out.role == "question" || out.role == "permission") && prompt && !prompt->is_null()) out.prompt = read_prompt(*prompt, "message.prompt");
	return out;
}

//形の違う文は 1 件だけ除く。続きの文まで失わない
std::vector<ChatMessage> read_messages(const Reader& r, std::size_t& skipped) {
	const Json& list = r.need("messages");
	if (!list.is_array() || list.size() > kChatMaxMessagesPerFrame) fail("messages: array size out of range");
	std::vector<ChatMessage> out;
	out.reserve(list.size());
	for (const auto& item : list) {
		try {
			out.push_back(read_message(item));
		} catch (const frame_reader::Error&) {
			++skipped;
		}
	}
	return out;
}

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

Json messages_json(const std::vector<ChatMessage>& messages) {
	Json out = Json::array();
	for (const auto& message : messages) out.push_back(chat_message_json(message));
	return out;
}

} // namespace

bool is_chat_type(std::string_view type) { return type.starts_with("chat-"); }

ChatSnapshotFrame read_chat_snapshot(const Json& input) {
	const Reader r(input, "");
	ChatSnapshotFrame f;
	f.request_id = nullable_text(r, "request_id").value_or("");
	f.run_id = r.string("run_id", 1, kMaxRunId);
	f.state = state_of(r);
	f.messages = read_messages(r, f.skipped);
	f.more = flag(r, "more");
	f.truncated = flag(r, "truncated");
	return f;
}

ChatMessagesFrame read_chat_messages(const Json& input) {
	const Reader r(input, "");
	ChatMessagesFrame f;
	f.run_id = r.string("run_id", 1, kMaxRunId);
	f.state = state_of(r);
	f.messages = read_messages(r, f.skipped);
	return f;
}

ChatAckFrame read_chat_ack(const Json& input) {
	const Reader r(input, "");
	ChatAckFrame f;
	f.request_id = r.string("request_id", 1, kMaxRequestId);
	f.result = read_result(r);
	if (const auto reason = nullable_text(r, "reason")) f.reason = code_word(*reason);
	return f;
}

ChatClosedFrame read_chat_closed(const Json& input) {
	const Reader r(input, "");
	return {r.string("run_id", 1, kMaxRunId), code_word(nullable_text(r, "reason").value_or(""))};
}

ChatOpenedFrame read_chat_opened(const Json& input) {
	const Reader r(input, "");
	ChatOpenedFrame f;
	f.request_id = r.string("request_id", 1, kMaxRequestId);
	f.result = read_result(r);
	if (const auto reason = nullable_text(r, "reason")) f.reason = code_word(*reason);
	if (f.result == "accepted") f.run_id = r.string("run_id", 1, kMaxRunId);
	return f;
}

Json chat_message_json(const ChatMessage& m) {
	Json out{{"id", m.id}, {"rev", m.rev}, {"seq", m.seq}, {"role", m.role}, {"text", m.text}, {"created_at", m.created_at}};
	if (m.tool) {
		out["tool"] = Json{{"name", m.tool->name}, {"ok", m.tool->ok ? Json(*m.tool->ok) : Json(nullptr)}, {"summary", nullable(m.tool->summary)},
			{"error", nullable(m.tool->error)}};
	}
	if (m.prompt) out["prompt"] = Json{{"id", m.prompt->id}, {"options", m.prompt->options}, {"multiple", m.prompt->multiple}, {"answered", m.prompt->answered}};
	return out;
}

Json to_json(const ChatWatchFrame& f) {
	return {{"type", "chat-watch"}, {"request_id", f.request_id}, {"run_id", f.run_id}, {"user_id", f.user_id}, {"limit", f.limit}};
}
Json to_json(const ChatUnwatchFrame& f) { return {{"type", "chat-unwatch"}, {"run_id", f.run_id}}; }
Json to_json(const ChatSendFrame& f) {
	return {{"type", "chat-send"}, {"request_id", f.request_id}, {"run_id", f.run_id}, {"user_id", f.user_id}, {"text", f.text}, {"sent_at", f.sent_at}};
}
Json to_json(const ChatReplyFrame& f) {
	return {{"type", "chat-reply"}, {"request_id", f.request_id}, {"run_id", f.run_id}, {"user_id", f.user_id}, {"prompt_id", f.prompt_id},
		{"choices", f.choices}, {"text", nullable(f.text)}, {"sent_at", f.sent_at}};
}
Json to_json(const ChatControlFrame& f) {
	return {{"type", "chat-control"}, {"request_id", f.request_id}, {"run_id", f.run_id}, {"user_id", f.user_id}, {"action", f.action}, {"sent_at", f.sent_at}};
}
Json to_json(const ChatSnapshotFrame& f) {
	Json out{{"type", "chat-snapshot"}, {"request_id", f.request_id}, {"run_id", f.run_id}, {"messages", messages_json(f.messages)}, {"more", f.more},
		{"truncated", f.truncated}};
	if (f.state) out["state"] = *f.state;
	return out;
}
Json to_json(const ChatMessagesFrame& f) {
	Json out{{"type", "chat-messages"}, {"run_id", f.run_id}, {"messages", messages_json(f.messages)}};
	if (f.state) out["state"] = *f.state;
	return out;
}
Json to_json(const ChatAckFrame& f) { return {{"type", "chat-ack"}, {"request_id", f.request_id}, {"result", f.result}, {"reason", nullable(f.reason)}}; }
Json to_json(const ChatClosedFrame& f) { return {{"type", "chat-closed"}, {"run_id", f.run_id}, {"reason", f.reason}}; }
Json to_json(const ChatOpenFrame& f) {
	return {{"type", "chat-open"}, {"request_id", f.request_id}, {"user_id", f.user_id}, {"purpose", "cc-assistant"}, {"instructions", f.instructions},
		{"access", Json{{"token", f.access_token}}}, {"sent_at", f.sent_at}};
}
Json to_json(const ChatOpenedFrame& f) {
	return {{"type", "chat-opened"}, {"request_id", f.request_id}, {"result", f.result}, {"reason", nullable(f.reason)}, {"run_id", nullable(f.run_id)}};
}

} // namespace concordia::federation
