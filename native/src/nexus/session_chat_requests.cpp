// Domain: nexus-intake
#include "nexus/session_chat_requests.hpp"

namespace concordia::nexus {

ChatRequestBook::Admission ChatRequestBook::admit(const std::string& user_id, ChatRequest request, std::int64_t now_ms) {
	const Key key{user_id, request.request_id};
	const auto known = requests_.find(key);
	if (known != requests_.end()) {
		if (!known->second.unsent) return known->second.digest == request.digest ? Admission::Known : Admission::Reused;
		requests_.erase(known);	//出していないので、初めての物と同じ
	}
	std::size_t remembered = 0;
	std::size_t pending = 0;
	for (auto it = requests_.lower_bound({user_id, std::string()}); it != requests_.end() && it->first.first == user_id; ++it) {
		++remembered;
		if (it->second.result == "pending") ++pending;
	}
	//覚えている物を早めに忘れると二度送りうるので、いっぱいなら新しい方を断る
	if (remembered >= limits_.remembered_per_user || pending >= limits_.pending_per_user) return Admission::Full;
	request.result = "pending";
	request.reason.reset();
	request.unsent = false;
	request.submitted_at_ms = now_ms;
	requests_.emplace(key, std::move(request));
	return Admission::Send;
}

std::optional<ChatRequest> ChatRequestBook::find(const std::string& user_id, const std::string& request_id) const {
	const auto it = requests_.find({user_id, request_id});
	return it == requests_.end() ? std::nullopt : std::optional<ChatRequest>(it->second);
}

void ChatRequestBook::settle(const std::string& site_id, const std::string& request_id, const std::string& result, const std::optional<std::string>& reason) {
	for (auto& [key, request] : requests_) {
		if (request.site_id != site_id || request.request_id != request_id || request.unsent || request.kind == "open") continue;
		//決まった結果は変えない。分からなくなった物は、遅れて届いた答えで直す
		if (request.result != "pending" && request.result != "unknown") continue;
		request.result = result;
		request.reason = reason;
	}
}

bool ChatRequestBook::settle_open(const std::string& site_id, const std::string& request_id, const std::string& result, const std::optional<std::string>& reason,
	const std::optional<std::string>& run_id) {
	bool settled = false;
	for (auto& [key, request] : requests_) {
		if (request.site_id != site_id || request.request_id != request_id || request.unsent || request.kind != "open") continue;
		if (request.result != "pending" && request.result != "unknown") continue;
		request.result = result;
		request.reason = reason;
		request.run_id = run_id;
		settled = true;
	}
	return settled;
}

void ChatRequestBook::mark_unsent(const std::string& user_id, const std::string& request_id) {
	const auto it = requests_.find({user_id, request_id});
	if (it == requests_.end()) return;
	it->second.result = "rejected";
	it->second.reason = "site_offline";
	it->second.unsent = true;
}

void ChatRequestBook::lose(const std::string& site_id) {
	for (auto& [key, request] : requests_) {
		if (request.site_id != site_id || request.result != "pending") continue;
		request.result = "unknown";
		request.reason = "disconnected";
	}
}

void ChatRequestBook::expire(std::int64_t now_ms) {
	for (auto it = requests_.begin(); it != requests_.end();) {
		auto& request = it->second;
		const auto age = now_ms - request.submitted_at_ms;
		if (age >= limits_.remember_ms) {
			it = requests_.erase(it);
			continue;
		}
		if (request.result == "pending" && age >= limits_.answer_timeout_ms) {
			request.result = "unknown";
			request.reason = "no_answer";
		}
		++it;
	}
}

} // namespace concordia::nexus
