// Domain: nexus-intake
#include "nexus/session_chat_log.hpp"

#include "nexus/secret_shapes.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <charconv>

namespace concordia::nexus {

using federation::ChatMessage;

namespace {

//入れ物そのものの分を足した、おおよその大きさ
constexpr std::size_t kMessageOverhead = 256;

std::size_t size_of(const ChatMessage& m) {
	std::size_t total = kMessageOverhead + m.id.size() * 2 + m.role.size() + m.text.size();
	if (m.tool) total += m.tool->name.size() + m.tool->summary.value_or("").size() + m.tool->error.value_or("").size();
	if (m.prompt) {
		total += m.prompt->id.size();
		for (const auto& option : m.prompt->options) total += option.size() + sizeof(std::string);
	}
	return total;
}

} // namespace

std::string sanitize_text(std::string text, std::size_t max) {
	if (find_secret_shape(text)) return std::string(kSecretPlaceholder);
	if (text.size() <= max) return text;	//バイト数が収まれば文字数も収まる
	const auto length = lapilli::text::js_length(text);
	if (length <= max || (text.ends_with(kClipMark) && length <= max + lapilli::text::js_length(kClipMark))) return text;
	return lapilli::text::js_slice(text, 0, static_cast<long long>(max)) + std::string(kClipMark);
}

void sanitize_message(ChatMessage& m) {
	m.text = sanitize_text(std::move(m.text), kChatTextChars);
	if (m.tool) {
		m.tool->name = sanitize_text(std::move(m.tool->name), kChatToolNameChars);
		if (m.tool->summary) m.tool->summary = sanitize_text(std::move(*m.tool->summary), kChatToolSummaryChars);
		if (m.tool->error) m.tool->error = sanitize_text(std::move(*m.tool->error), kChatToolErrorChars);
	}
	if (m.prompt) {
		for (auto& option : m.prompt->options) option = sanitize_text(std::move(option), kChatOptionChars);
	}
}

bool ChatLog::apply(ChatMessage message) {
	if (const auto known = seq_by_id_.find(message.id); known != seq_by_id_.end()) {
		auto& stored = messages_.at({known->second, message.id});
		if (message.rev <= stored.message.rev) return false;
		message.seq = known->second;	//順は直しても変えない (違う値が来ても、始めの順を保つ)
		bytes_ -= stored.bytes;
		stored.bytes = size_of(message);
		bytes_ += stored.bytes;
		stored.message = std::move(message);
		stored.change = ++change_;
		return true;
	}
	Stored stored;
	stored.bytes = size_of(message);
	stored.change = ++change_;
	bytes_ += stored.bytes;
	Key key{message.seq, message.id};
	seq_by_id_[message.id] = message.seq;
	stored.message = std::move(message);
	messages_.emplace(std::move(key), std::move(stored));
	return true;
}

void ChatLog::restart(std::string nonce) {
	nonce_ = std::move(nonce);
	change_ = 0;
	messages_.clear();
	seq_by_id_.clear();
	bytes_ = 0;
}

bool ChatLog::continues(const std::vector<ChatMessage>& messages) const {
	if (messages.empty() || messages_.empty()) return true;
	std::int64_t first = messages.front().seq;
	for (const auto& message : messages) {
		if (seq_by_id_.contains(message.id)) return true;
		first = std::min(first, message.seq);
	}
	return first <= messages_.rbegin()->first.first + 1;
}

void ChatLog::drop_oldest() {
	const auto oldest = messages_.begin();
	if (oldest == messages_.end()) return;
	bytes_ -= oldest->second.bytes;
	seq_by_id_.erase(oldest->first.second);
	messages_.erase(oldest);
}

std::optional<std::uint64_t> ChatLog::parse_cursor(const std::string& cursor) const {
	if (cursor.size() <= nonce_.size() + 1 || !cursor.starts_with(nonce_) || cursor[nonce_.size()] != '.') return std::nullopt;
	std::uint64_t change = 0;
	const char* end = cursor.data() + cursor.size();
	const auto parsed = std::from_chars(cursor.data() + nonce_.size() + 1, end, change);
	if (parsed.ec != std::errc() || parsed.ptr != end || change > change_) return std::nullopt;
	return change;
}

ChatLog::Reading ChatLog::read(const std::optional<std::string>& after) const {
	Reading out;
	out.cursor = nonce_ + "." + std::to_string(change_);
	std::uint64_t since = 0;
	if (after) {
		if (const auto known = parse_cursor(*after)) since = *known;
		else out.reset = true;
	}
	for (const auto& [key, stored] : messages_) {
		if (stored.change > since) out.messages.push_back(stored.message);
	}
	return out;
}

} // namespace concordia::nexus
