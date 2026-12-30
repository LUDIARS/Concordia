// Domain: worker-gate
#include "worker_gate/token_requests.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <utility>

namespace concordia::worker_gate {

using lapilli::Json;

namespace {

constexpr std::size_t kMostRequests = 20;
constexpr std::string_view kLetters = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";	//見間違えやすい字を除いた 32 字

std::string new_code() {
	std::string out;
	for (const char byte : lapilli::crypto::random_bytes(8)) {
		if (out.size() == 4) out += '-';
		out += kLetters[static_cast<unsigned char>(byte) % kLetters.size()];
	}
	return out;
}

} // namespace

void TokenRequests::sweep() {
	const auto now = now_ms_();
	std::erase_if(entries_, [now](const auto& entry) { return entry.second.expires_at <= now; });
}

std::optional<TokenRequests::Opened> TokenRequests::open(Json ask) {
	const std::lock_guard lock(mutex_);
	sweep();
	if (entries_.size() >= kMostRequests) return std::nullopt;
	Opened out{.code = new_code(), .key = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32)), .expires_at = now_ms_() + kTokenRequestMs};
	entries_[out.code] = {.key_hash = lapilli::crypto::sha256_hex(out.key), .ask = std::move(ask), .result = {}, .expires_at = out.expires_at};
	return out;
}

std::optional<Json> TokenRequests::ask_of(const std::string& code) {
	const std::lock_guard lock(mutex_);
	sweep();
	const auto found = entries_.find(code);
	return found != entries_.end() && found->second.result.is_null() ? std::optional(found->second.ask) : std::nullopt;
}

bool TokenRequests::decide(const std::string& code, const std::function<Json(const Json& ask)>& run) {
	Json ask;
	{
		const std::lock_guard lock(mutex_);
		sweep();
		const auto found = entries_.find(code);
		if (found == entries_.end() || !found->second.result.is_null()) return false;
		found->second.result = Json{{"state", "waiting"}};	//2 度許させない
		ask = found->second.ask;
	}
	auto result = run(ask);
	const std::lock_guard lock(mutex_);
	if (const auto found = entries_.find(code); found != entries_.end()) found->second.result = std::move(result);
	return true;
}

std::optional<Json> TokenRequests::collect(const std::string& key) {
	const auto hash = lapilli::crypto::sha256_hex(key);
	const std::lock_guard lock(mutex_);
	sweep();
	const auto found = std::ranges::find_if(entries_, [&](const auto& entry) { return entry.second.key_hash == hash; });
	if (found == entries_.end()) return std::nullopt;
	if (found->second.result.is_null() || found->second.result.value("state", "") == "waiting") return Json{{"state", "waiting"}};
	auto out = std::move(found->second.result);
	entries_.erase(found);
	return out;
}

} // namespace concordia::worker_gate
