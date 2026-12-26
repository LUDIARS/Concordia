// Domain: discord-chat-relay
#include "chat_relay/replies.hpp"

#include "line_webhook/replies.hpp"

#include <lapilli/json.hpp>
#include <lapilli/text.hpp>

namespace concordia::chat_relay {

using lapilli::Json;

namespace {

//[{ "text": 1〜max 字 }] を max_items 件まで。形が違えば nullopt
std::optional<std::vector<std::string>> read_texts(const Json& value, std::size_t max_items, std::size_t max_length) {
	if (!value.is_array() || value.size() > max_items) return std::nullopt;
	std::vector<std::string> out;
	for (const auto& item : value) {
		if (!item.is_object()) return std::nullopt;
		const auto text = item.find("text");
		if (text == item.end() || !text->is_string()) return std::nullopt;
		const auto length = lapilli::text::js_length(text->get<std::string>());
		if (length < 1 || length > max_length) return std::nullopt;
		out.push_back(text->get<std::string>());
	}
	return out;
}

std::optional<std::vector<std::string>> replies_of(const Json& value) {
	if (!value.is_object()) return std::nullopt;
	const auto replies = value.find("replies");
	if (replies == value.end()) return std::nullopt;
	return read_texts(*replies, kMaxReplies, kMaxReplyLength);
}

} // namespace

std::optional<std::vector<std::string>> parse_replies(std::string_view body) {
	const auto value = line_webhook::parse_json_bytes(body);
	if (!value) return std::nullopt;
	return replies_of(*value);
}

std::optional<NoticeAnswer> parse_notice_answer(std::string_view body) {
	const auto value = line_webhook::parse_json_bytes(body);
	if (!value) return std::nullopt;
	auto replies = replies_of(*value);
	if (!replies) return std::nullopt;
	NoticeAnswer answer;
	answer.replies = std::move(*replies);
	const auto push = value->find("linePush");
	if (push != value->end()) {
		auto texts = read_texts(*push, kMaxNoticeLinePush, kMaxNoticeLinePushLength);
		if (!texts) return std::nullopt;
		answer.line_push = std::move(*texts);
	}
	return answer;
}

} // namespace concordia::chat_relay
