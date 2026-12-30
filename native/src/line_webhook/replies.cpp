// Domain: line-webhook-relay
#include "line_webhook/replies.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <iterator>

namespace concordia::line_webhook {

using lapilli::Json;

namespace {

bool is_plain_object(const Json& value) {
	return value.is_object();
}

std::optional<std::vector<Reply>> read_replies(const Json& object) {
	const auto it = object.find("replies");
	if (it == object.end() || !it->is_array()) return std::nullopt;
	std::vector<Reply> replies;
	for (const auto& item : *it) {
		if (!is_plain_object(item)) return std::nullopt;
		const auto token = item.find("replyToken");
		if (token == item.end() || !token->is_string() || token->get<std::string>().empty()) return std::nullopt;
		const auto messages = item.find("messages");
		if (messages == item.end() || !messages->is_array()) return std::nullopt;
		if (messages->empty() || messages->size() > kMaxMessagesPerReply) return std::nullopt;
		if (!std::all_of(messages->begin(), messages->end(), is_plain_object)) return std::nullopt;
		replies.push_back(Reply{token->get<std::string>(), std::vector<Json>(messages->begin(), messages->end())});
	}
	return replies;
}

//data を持ち、押されると postback イベントになるアクション
bool is_postback_action(const Json& object) {
	const auto type = object.find("type");
	if (type == object.end() || !type->is_string()) return false;
	const auto& name = type->get_ref<const std::string&>();
	return name == "postback" || name == "datetimepicker";
}

Json wrap_value(const Json& value, const std::string& prefix, std::size_t prefix_length, bool& overflow) {
	if (value.is_array()) {
		Json out = Json::array();
		for (const auto& item : value) out.push_back(wrap_value(item, prefix, prefix_length, overflow));
		return out;
	}
	if (!value.is_object()) return value;
	Json out = Json::object();
	for (const auto& [key, item] : value.items()) out[key] = wrap_value(item, prefix, prefix_length, overflow);
	const auto data = value.find("data");
	if (is_postback_action(value) && data != value.end() && data->is_string()) {
		const auto& text = data->get_ref<const std::string&>();
		if (prefix_length + lapilli::text::js_length(text) > kMaxPostbackDataLength) overflow = true;
		out["data"] = prefix + text;
	}
	return out;
}

} // namespace

std::optional<Json> parse_json_bytes(std::string_view body) {
	//Buffer#toString は壊れた UTF-8 を U+FFFD にしてから読む
	if (lapilli::text::is_valid_utf8(body)) return lapilli::json::try_parse(body);
	return lapilli::json::try_parse(lapilli::text::sanitize_utf8(body));
}

std::optional<std::vector<Reply>> parse_service_replies(std::string_view body) {
	const auto value = parse_json_bytes(body);
	if (!value || !is_plain_object(*value)) return std::nullopt;
	return read_replies(*value);
}

std::optional<ServiceAnswer> parse_service_answer(std::string_view body) {
	const auto value = parse_json_bytes(body);
	if (!value || !is_plain_object(*value)) return std::nullopt;
	auto replies = read_replies(*value);
	if (!replies) return std::nullopt;
	ServiceAnswer answer;
	answer.replies = std::move(*replies);
	for (const auto& [key, flag] : {std::pair<const char*, bool*>{"linked", &answer.linked}, {"unlinked", &answer.unlinked}}) {
		const auto it = value->find(key);
		if (it == value->end()) continue;
		if (!it->is_boolean()) return std::nullopt;
		*flag = it->get<bool>();
	}
	return answer;
}

WrappedReply wrap_reply_postbacks(const Reply& reply, std::string_view service) {
	const std::string prefix = "cc:" + std::string(service) + ":";
	const std::size_t prefix_length = lapilli::text::js_length(prefix);
	bool overflow = false;
	Reply wrapped{reply.reply_token, {}};
	for (const auto& message : reply.messages) wrapped.messages.push_back(wrap_value(message, prefix, prefix_length, overflow));
	if (overflow) return WrappedReply{reply, true};
	return WrappedReply{std::move(wrapped), false};
}

std::optional<UnwrappedPostback> unwrap_postback_data(const Json& data) {
	if (!data.is_string()) return std::nullopt;
	const auto& text = data.get_ref<const std::string&>();
	if (text.rfind("cc:", 0) != 0) return std::nullopt;
	std::size_t end = 3;
	while (end < text.size() && ((text[end] >= 'a' && text[end] <= 'z') || (text[end] >= '0' && text[end] <= '9') || text[end] == '-')) ++end;
	if (end == 3 || end >= text.size() || text[end] != ':') return std::nullopt;
	return UnwrappedPostback{text.substr(3, end - 3), text.substr(end + 1)};
}

MergedReplies merge_replies(const std::vector<std::vector<Reply>>& groups) {
	MergedReplies out;
	std::vector<Reply> merged;
	for (const auto& group : groups) {
		for (const auto& reply : group) {
			auto it = std::find_if(merged.begin(), merged.end(), [&reply](const Reply& r) { return r.reply_token == reply.reply_token; });
			if (it == merged.end()) {
				merged.push_back(Reply{reply.reply_token, {}});
				it = std::prev(merged.end());
			}
			for (const auto& message : reply.messages) {
				if (it->messages.size() < kMaxMessagesPerReply) it->messages.push_back(message);
				else ++out.dropped;
			}
		}
	}
	for (auto& reply : merged) {
		if (!reply.messages.empty()) out.replies.push_back(std::move(reply));
	}
	return out;
}

} // namespace concordia::line_webhook
