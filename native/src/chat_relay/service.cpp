// Domain: discord-chat-relay
#include "chat_relay/service.hpp"

#include "chat_relay/replies.hpp"

namespace concordia::chat_relay {

bool MessageLedger::claim(const std::string& message_id) {
	std::lock_guard lock(mutex_);
	if (!seen_.insert(message_id).second) return false;
	order_.push_back(message_id);
	if (order_.size() > capacity_) {
		seen_.erase(order_.front());
		order_.pop_front();
	}
	return true;
}

const char* failure_name(Failure failure) {
	switch (failure) {
	case Failure::relay_token_missing: return "relay_token_missing";
	case Failure::upstream_status: return "upstream_status";
	case Failure::timeout: return "timeout";
	case Failure::connect: return "connect";
	case Failure::response_too_large: return "response_too_large";
	case Failure::invalid_response: return "invalid_response";
	}
	return "connect";
}

RelayService::RelayService(ServiceDeps deps) : deps_(std::move(deps)), ledger_(deps_.ledger_capacity) {
	if (!deps_.send) deps_.send = [](const line_webhook::RelayInput& input) { return line_webhook::relay_http(input); };
}

std::vector<Target> RelayService::targets() const {
	try {
		return deps_.targets ? deps_.targets() : std::vector<Target>{};
	} catch (...) {
		return {};
	}
}

RelayService::Posted RelayService::post(const std::string& message_id, const Target& target, const lapilli::Json& payload) {
	Posted out;
	//転送の前に記録する。結果不明 (タイムアウト) でも再送しない (DCR-INV-03)
	if (!ledger_.claim(message_id)) {
		out.kind = ResultKind::duplicate;
		return out;
	}
	const auto token = deps_.relay_token ? deps_.relay_token(target.name) : std::nullopt;
	if (!token) {
		out.failure = Failure::relay_token_missing;
		return out;
	}
	line_webhook::RelayInput input;
	input.url = target.url;
	input.body = lapilli::json::stringify(payload);
	input.headers = build_relay_headers(target, *token, input.body.size());
	input.user_agent = "concordia-discord-relay";
	const auto outcome = deps_.send(input);
	if (!outcome.responded) {
		out.failure = outcome.reason == "timeout" ? Failure::timeout
			: outcome.reason == "response_too_large" ? Failure::response_too_large
			: Failure::connect;
		return out;
	}
	if (outcome.status < 200 || outcome.status >= 300) {
		out.failure = Failure::upstream_status;
		out.status = outcome.status;
		return out;
	}
	out.kind = ResultKind::replied;
	out.status = outcome.status;
	out.body = outcome.body;
	return out;
}

ChatResult RelayService::forward(const ChatMessage& message, const Route& route) {
	ChatResult result;
	result.target = route.target.name;
	const auto posted = post(message.message_id, route.target, build_chat_payload(message, route.channel_id, route.thread_id));
	if (posted.kind != ResultKind::replied) {
		result.kind = posted.kind;
		result.failure = posted.failure;
		result.status = posted.status;
		return result;
	}
	auto replies = parse_replies(posted.body);
	if (!replies) {
		result.failure = Failure::invalid_response;
		result.status = posted.status;
		return result;
	}
	result.kind = ResultKind::replied;
	result.replies = std::move(*replies);
	return result;
}

NoticeResult RelayService::forward_notice(const NoticeMessage& message, const Route& route) {
	NoticeResult result;
	result.target = route.target.name;
	const auto posted = post(message.message_id, route.target, build_notice_payload(message, route.channel_id, route.thread_id));
	if (posted.kind != ResultKind::replied) {
		result.kind = posted.kind;
		result.failure = posted.failure;
		result.status = posted.status;
		return result;
	}
	auto answer = parse_notice_answer(posted.body);
	if (!answer) {
		result.failure = Failure::invalid_response;
		result.status = posted.status;
		return result;
	}
	result.kind = ResultKind::replied;
	result.replies = std::move(answer->replies);
	//target 名と同じ名前の LINE サービスへの push を頼む (DCR-INV-15)
	if (!answer->line_push.empty() && deps_.line_push) {
		result.line_push = deps_.line_push(line_webhook::NoticePushRequest{route.target.name, message.message_id, answer->line_push});
	}
	return result;
}

} // namespace concordia::chat_relay
