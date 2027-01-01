// Domain: nexus-intake
#include "nexus/session_chat.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <type_traits>
#include <variant>

namespace concordia::nexus {

using federation::Frame;

namespace {

struct Outline {
	std::string user_id;
	std::string run_id;
	ChatRequest request;
};

//出す物の宛先と種類。会話の書き込みでなければ nullopt
std::optional<Outline> outline_of(const std::string& site_id, const Frame& frame) {
	return std::visit([&](const auto& f) -> std::optional<Outline> {
		using T = std::decay_t<decltype(f)>;
		if constexpr (std::is_same_v<T, federation::ChatSendFrame> || std::is_same_v<T, federation::ChatReplyFrame> || std::is_same_v<T, federation::ChatControlFrame>) {
			Outline out{f.user_id, f.run_id, {}};
			out.request.request_id = f.request_id;
			out.request.site_id = site_id;
			out.request.kind = std::is_same_v<T, federation::ChatSendFrame> ? "send" : std::is_same_v<T, federation::ChatReplyFrame> ? "reply" : "control";
			auto timeless = f;
			timeless.sent_at = 0;
			out.request.digest = lapilli::crypto::sha256_hex(site_id + "\n" + federation::serialize_frame(timeless));
			return out;
		} else if constexpr (std::is_same_v<T, federation::ChatOpenFrame>) {
			//資格は頼むたびに違う。同じ番号なら同じ頼みと見る
			Outline out{f.user_id, {}, {}};
			out.request.request_id = f.request_id;
			out.request.site_id = site_id;
			out.request.kind = "open";
			out.request.digest = lapilli::crypto::sha256_hex(site_id + "\nchat-open");
			return out;
		} else {
			return std::nullopt;
		}
	}, frame);
}

} // namespace

SessionChatRelay::SessionChatRelay(SessionChatDeps deps, SessionChatLimits limits) : deps_(std::move(deps)), limits_(limits), requests_(limits.requests) {}

void SessionChatRelay::site_connected(const std::string& site_id) {
	{
		std::lock_guard lock(mutex_);
		drop_connection(site_id);
		connected_.insert(site_id);
		const auto now = deps_.now_ms();
		for (auto& [key, watch] : watches_) {
			if (key.first == site_id && watch.status != Status::Closed) ask(key, watch, now);
		}
	}
	flush();
}

void SessionChatRelay::site_disconnected(const std::string& site_id) {
	std::lock_guard lock(mutex_);
	drop_connection(site_id);
}

void SessionChatRelay::forget_site(const std::string& site_id) {
	std::lock_guard lock(mutex_);
	drop_connection(site_id);
	std::erase_if(watches_, [&](const auto& item) { return item.first.first == site_id; });
}

void SessionChatRelay::drop_connection(const std::string& site_id) {
	if (connected_.erase(site_id) == 0) return;
	requests_.lose(site_id);
	//まだ出していない物は、次の接続へ持ち越さない
	std::erase_if(outbox_, [&](const Outgoing& out) {
		if (out.site_id != site_id) return false;
		if (out.request) requests_.mark_unsent(out.request->first, out.request->second);
		return true;
	});
	for (auto& [key, watch] : watches_) {
		if (key.first != site_id || watch.status == Status::Closed) continue;
		watch.status = Status::Connecting;
		watch.awaiting = true;
	}
}

void SessionChatRelay::ask(const RunKey& key, Watch& watch, std::int64_t now_ms) {
	watch.status = Status::Connecting;
	watch.awaiting = true;
	watch.asked_at_ms = now_ms;
	outbox_.push_back({key.first, federation::ChatWatchFrame{"cw-" + deps_.new_id(), key.second, watch.user_id, limits_.snapshot_messages}, std::nullopt});
}

void SessionChatRelay::expire(std::int64_t now_ms) {
	requests_.expire(now_ms);
	for (auto it = watches_.begin(); it != watches_.end();) {
		auto& [key, watch] = *it;
		const bool online = connected_.contains(key.first);
		if (now_ms - watch.read_at_ms >= limits_.idle_ms) {
			if (online && watch.status != Status::Closed) outbox_.push_back({key.first, federation::ChatUnwatchFrame{key.second}, std::nullopt});
			it = watches_.erase(it);
			continue;
		}
		if (online && watch.status == Status::Connecting && now_ms - watch.asked_at_ms >= limits_.watch_answer_ms) watch.status = Status::Unsupported;
		++it;
	}
}

void SessionChatRelay::tick() {
	{
		std::lock_guard lock(mutex_);
		expire(deps_.now_ms());
	}
	flush();
}

bool SessionChatRelay::connected(const std::string& site_id) const {
	std::lock_guard lock(mutex_);
	return connected_.contains(site_id);
}

bool SessionChatRelay::watching(const std::string& site_id, const std::string& run_id) const {
	std::lock_guard lock(mutex_);
	return watches_.contains({site_id, run_id});
}

std::optional<std::string> SessionChatRelay::live_state(const std::string& site_id, const std::string& run_id) const {
	const std::lock_guard lock(mutex_);
	const auto it = watches_.find({site_id, run_id});
	if (it == watches_.end() || it->second.status != Status::Live) return std::nullopt;
	return it->second.state.value_or("");
}

SessionChatReading SessionChatRelay::reading_of(const Watch& watch, const std::optional<std::string>& after) {
	SessionChatReading out;
	switch (watch.status) {
	case Status::Connecting: out.status = "connecting"; break;
	case Status::Live: out.status = "live"; break;
	case Status::Unsupported: out.status = "unsupported"; break;
	case Status::Closed: out.status = "closed"; break;
	}
	out.closed_reason = watch.closed_reason;
	out.state = watch.state;
	out.truncated = watch.truncated;
	out.log = watch.log.read(after);
	return out;
}

SessionChatReading SessionChatRelay::read(const std::string& site_id, const std::string& run_id, const std::string& user_id, const std::optional<std::string>& after) {
	SessionChatReading out;
	{
		std::lock_guard lock(mutex_);
		const auto now = deps_.now_ms();
		expire(now);
		const RunKey key{site_id, run_id};
		auto it = watches_.find(key);
		const bool online = connected_.contains(site_id);
		if (it == watches_.end() && online) {
			const auto own = std::count_if(watches_.begin(), watches_.end(), [&](const auto& item) { return item.second.user_id == user_id; });
			if (watches_.size() >= limits_.watches_total || static_cast<std::size_t>(own) >= limits_.watches_per_user) {
				out.outcome = SessionChatReading::Outcome::TooMany;
			} else {
				it = watches_.emplace(key, Watch{user_id, Status::Connecting, {}, {}, false, true, false, now, now, ChatLog(deps_.new_id())}).first;
				ask(key, it->second, now);
			}
		} else if (it == watches_.end() || it->second.user_id != user_id) {
			out.outcome = SessionChatReading::Outcome::SiteOffline;
			it = watches_.end();
		}
		if (it != watches_.end()) {
			//切れている間も読みに来ていれば残し、つながり直したら続きから流す
			it->second.read_at_ms = now;
			if (online || it->second.status == Status::Closed) out = reading_of(it->second, after);
			else out.outcome = SessionChatReading::Outcome::SiteOffline;
		}
	}
	flush();
	return out;
}

SessionChatSubmission SessionChatRelay::submit(const std::string& site_id, const Frame& frame, bool ended) {
	using Outcome = SessionChatSubmission::Outcome;
	auto outline = outline_of(site_id, frame);
	if (!outline) return {Outcome::Reused, std::nullopt};
	const auto user_id = outline->user_id;
	const auto request_id = outline->request.request_id;
	{
		std::lock_guard lock(mutex_);
		const auto now = deps_.now_ms();
		requests_.expire(now);
		//もう出した物なら、走行が終わっていても切れていても、その結果を返す
		const auto known = requests_.find(user_id, request_id);
		if (!known || known->unsent) {
			const auto watch = watches_.find({site_id, outline->run_id});
			if (ended || (watch != watches_.end() && watch->second.closed_reason == "ended")) return {Outcome::SessionEnded, std::nullopt};
			if (!connected_.contains(site_id)) return {Outcome::SiteOffline, std::nullopt};
		}
		switch (requests_.admit(user_id, std::move(outline->request), now)) {
		case ChatRequestBook::Admission::Known: return {Outcome::Known, known};
		case ChatRequestBook::Admission::Reused: return {Outcome::Reused, std::nullopt};
		case ChatRequestBook::Admission::Full: return {Outcome::TooMany, std::nullopt};
		case ChatRequestBook::Admission::Send: break;
		}
		outbox_.push_back({site_id, frame, std::pair{user_id, request_id}});
	}
	flush();
	std::lock_guard lock(mutex_);
	auto sent = requests_.find(user_id, request_id);
	if (sent && sent->unsent) return {Outcome::SiteOffline, std::nullopt};
	if (!sent) {	//控えの期限と行き違うことは無いが、番号だけは必ず返す
		sent.emplace();
		sent->request_id = request_id;
	}
	return {Outcome::Sent, std::move(sent)};
}

std::optional<ChatRequest> SessionChatRelay::request(const std::string& user_id, const std::string& request_id) {
	std::lock_guard lock(mutex_);
	requests_.expire(deps_.now_ms());
	return requests_.find(user_id, request_id);
}

void SessionChatRelay::receive(const std::string& site_id, const Frame& frame) {
	if (const auto* ack = std::get_if<federation::ChatAckFrame>(&frame)) {
		std::lock_guard lock(mutex_);
		requests_.settle(site_id, ack->request_id, ack->result, ack->reason);
		return;
	}
	if (const auto* opened = std::get_if<federation::ChatOpenedFrame>(&frame)) {
		{
			std::lock_guard lock(mutex_);
			if (!requests_.settle_open(site_id, opened->request_id, opened->result, opened->reason, opened->run_id)) return;
		}
		if (deps_.opened && opened->result != "unknown") deps_.opened(site_id, opened->request_id, opened->run_id);
		return;
	}
	if (const auto* closed = std::get_if<federation::ChatClosedFrame>(&frame)) {
		if (deps_.closed && (closed->reason == "ended" || closed->reason == "not_found")) deps_.closed(site_id, closed->run_id);
		std::lock_guard lock(mutex_);
		const auto it = watches_.find({site_id, closed->run_id});
		if (it == watches_.end() || it->second.status == Status::Closed) return;
		it->second.status = Status::Closed;
		it->second.closed_reason = closed->reason;
		return;
	}
	const auto* snapshot = std::get_if<federation::ChatSnapshotFrame>(&frame);
	const auto* update = std::get_if<federation::ChatMessagesFrame>(&frame);
	if (!snapshot && !update) return;
	const auto& run_id = snapshot ? snapshot->run_id : update->run_id;
	//見ていない走行の文は、調べもせずに捨てる (chat-unwatch と行き違った分)
	if (!watching(site_id, run_id)) return;
	auto messages = snapshot ? snapshot->messages : update->messages;
	for (auto& message : messages) sanitize_message(message);	//鍵を持たずに調べる
	std::lock_guard lock(mutex_);
	const auto it = watches_.find({site_id, run_id});
	if (it == watches_.end() || it->second.status == Status::Closed) return;
	auto& watch = it->second;
	store(site_id, watch, std::move(messages), snapshot ? snapshot->skipped : update->skipped, snapshot ? snapshot->state : update->state);
	if (snapshot && snapshot->truncated) watch.truncated = true;
}

void SessionChatRelay::store(const std::string& site_id, Watch& watch, std::vector<federation::ChatMessage> messages, std::size_t skipped,
	const std::optional<std::string>& state) {
	if (watch.awaiting) {
		watch.awaiting = false;
		//切れている間に limit より多く進んでいたら、間が抜ける。抜けたまま並べず、初めから見せ直す
		if (!watch.log.continues(messages)) {
			watch.log.restart(deps_.new_id());
			watch.truncated = true;
		}
	}
	watch.status = Status::Live;	//遅れて届いた分でも、会話に対応していると分かる
	if (state) watch.state = *state;
	for (auto& message : messages) {
		watch.log.apply(std::move(message));
		trim(watch);
	}
	if (skipped > 0 && !watch.skip_logged) {
		watch.skip_logged = true;
		if (deps_.log) deps_.log("session chat: skipped messages with an unexpected shape (site " + site_id + ")");
	}
}

void SessionChatRelay::trim(Watch& watch) {
	while (watch.log.size() > limits_.messages_per_run || watch.log.bytes() > limits_.bytes_per_run) {
		watch.log.drop_oldest();
		watch.truncated = true;
	}
	for (;;) {
		std::size_t total = 0;
		Watch* largest = nullptr;
		for (auto& [key, each] : watches_) {
			total += each.log.bytes();
			if (!largest || each.log.bytes() > largest->log.bytes()) largest = &each;
		}
		if (total <= limits_.bytes_total || !largest || largest->log.size() == 0) return;
		largest->log.drop_oldest();
		largest->truncated = true;
	}
}

void SessionChatRelay::flush() {
	std::unique_lock lock(mutex_);
	if (sending_) return;
	sending_ = true;
	while (!outbox_.empty()) {
		const auto out = std::move(outbox_.front());
		outbox_.pop_front();
		lock.unlock();
		bool sent = false;
		try {
			sent = deps_.send(out.site_id, out.frame);
		} catch (const std::exception&) {
			if (deps_.log) deps_.log("session chat: sending failed (site " + out.site_id + ", type " + std::string(federation::frame_type(out.frame)) + ")");
		}
		lock.lock();
		if (!sent && out.request) requests_.mark_unsent(out.request->first, out.request->second);
	}
	sending_ = false;
}

} // namespace concordia::nexus
