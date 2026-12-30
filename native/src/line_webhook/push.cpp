// Domain: line-webhook-relay
#include "line_webhook/push.hpp"

#include "line_webhook/routing.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::line_webhook {

using lapilli::Json;

namespace {

constexpr std::string_view kRetryKeyNamespace = "concordia.line-push.v1";

bool has_only_keys(const Json& object, std::initializer_list<std::string_view> keys) {
	for (const auto& [key, _] : object.items()) {
		if (std::find(keys.begin(), keys.end(), key) == keys.end()) return false;
	}
	return true;
}

//空白・制御文字を含まない 1〜64 文字 (表示可能な ASCII)
bool is_request_id(std::string_view value) {
	if (value.empty() || value.size() > 64) return false;
	return std::all_of(value.begin(), value.end(), [](char c) { return c >= 0x21 && c <= 0x7e; });
}

bool is_sha256_hex(std::string_view value) {
	return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

} // namespace

std::optional<PushBody> parse_push_request(const Json& body) {
	if (!body.is_object() || !has_only_keys(body, {"requestId", "messages"})) return std::nullopt;
	const auto request_id = body.find("requestId");
	if (request_id == body.end() || !request_id->is_string() || !is_request_id(request_id->get_ref<const std::string&>())) return std::nullopt;
	const auto messages = body.find("messages");
	if (messages == body.end() || !messages->is_array() || messages->empty() || messages->size() > kMaxPushMessages) return std::nullopt;
	PushBody out;
	out.request_id = request_id->get<std::string>();
	for (const auto& message : *messages) {
		if (!message.is_object() || !has_only_keys(message, {"text"})) return std::nullopt;
		const auto text = message.find("text");
		if (text == message.end() || !text->is_string()) return std::nullopt;
		const auto& value = text->get_ref<const std::string&>();
		if (lapilli::text::js_trim(value).empty() || lapilli::text::js_length(value) > kMaxPushTextLength) return std::nullopt;
		out.texts.push_back(value);
	}
	return out;
}

std::string hash_push_token(std::string_view token) {
	return lapilli::crypto::sha256_hex(token);
}

bool match_push_token(const std::optional<std::string>& stored_hash, const std::optional<std::string>& authorization) {
	if (!stored_hash || !is_sha256_hex(*stored_hash) || !authorization) return false;
	//^Bearer (\S+)$
	constexpr std::string_view prefix = "Bearer ";
	if (authorization->rfind(prefix, 0) != 0) return false;
	const std::string token = authorization->substr(prefix.size());
	if (token.empty()) return false;
	for (const char16_t unit : lapilli::text::to_utf16(token)) {
		if (is_js_space(unit)) return false;
	}
	const auto expected = lapilli::crypto::from_hex(*stored_hash);
	if (!expected) return false;
	return lapilli::crypto::constant_time_equal(lapilli::crypto::sha256_raw(token), *expected);
}

std::vector<std::string> select_push_talks(const std::vector<PushTalkRow>& links, std::string_view channel, std::string_view service) {
	std::vector<std::string> talks;
	for (const auto& link : links) {
		if (link.channel != channel || link.service != service || !link.is_default) continue;
		if (std::find(talks.begin(), talks.end(), link.talk_id) == talks.end()) talks.push_back(link.talk_id);
	}
	return talks;
}

std::string derive_push_retry_key(std::string_view channel, std::string_view service, std::string_view request_id, std::string_view talk_id) {
	std::string material(kRetryKeyNamespace);
	for (const auto part : {channel, service, request_id, talk_id}) {
		material += '\n';
		material += part;
	}
	//UUID version 5 と同じ形 (SHA-1 ではなく SHA-256 の先頭 16 バイトから作る。LINE が見るのは UUID の形だけ)
	std::string bytes = lapilli::crypto::sha256_raw(material).substr(0, 16);
	bytes[6] = static_cast<char>((static_cast<unsigned char>(bytes[6]) & 0x0f) | 0x50);
	bytes[8] = static_cast<char>((static_cast<unsigned char>(bytes[8]) & 0x3f) | 0x80);
	const std::string hex = lapilli::crypto::to_hex(bytes);
	return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20);
}

PushSlot take_push_slot(const std::vector<std::int64_t>& history, std::int64_t now) {
	PushSlot slot;
	for (const auto at : history) {
		if (now - at < kPushRateWindowMs) slot.history.push_back(at);
	}
	if (slot.history.size() >= kPushRateLimit) return slot;
	slot.allowed = true;
	slot.history.push_back(now);
	return slot;
}

void PushLedger::prune_locked(std::int64_t now) {
	for (auto it = results_.begin(); it != results_.end();) {
		if (now - it->second.at >= kPushRequestMemoMs) it = results_.erase(it);
		else ++it;
	}
}

std::optional<std::shared_future<PushResult>> PushLedger::recall(const std::string& memo_key, std::int64_t now) {
	std::lock_guard lock(mutex_);
	prune_locked(now);
	const auto it = results_.find(memo_key);
	if (it == results_.end()) return std::nullopt;
	return it->second.result;
}

void PushLedger::remember(const std::string& memo_key, std::int64_t now, std::shared_future<PushResult> result) {
	std::lock_guard lock(mutex_);
	results_[memo_key] = Memo{now, std::move(result)};
}

bool PushLedger::take(const std::string& service, std::int64_t now) {
	std::lock_guard lock(mutex_);
	auto slot = take_push_slot(slots_[service], now);
	slots_[service] = std::move(slot.history);
	return slot.allowed;
}

PushLedger::Start PushLedger::begin(const std::string& memo_key, const std::string& service, std::int64_t now, bool access_configured) {
	std::lock_guard lock(mutex_);
	Start start;
	prune_locked(now);
	if (const auto it = results_.find(memo_key); it != results_.end()) {
		start.kind = Kind::Replay;
		start.previous = it->second.result;
		return start;
	}
	if (!access_configured) {
		start.kind = Kind::NotConfigured;
		return start;
	}
	auto slot = take_push_slot(slots_[service], now);
	slots_[service] = std::move(slot.history);
	if (!slot.allowed) {
		start.kind = Kind::RateLimited;
		return start;
	}
	start.kind = Kind::Fresh;
	start.promise = std::make_shared<std::promise<PushResult>>();
	results_[memo_key] = Memo{now, start.promise->get_future().share()};
	return start;
}

} // namespace concordia::line_webhook
