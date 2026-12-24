// Domain: line-webhook-relay
#include "line_webhook/notice_push.hpp"

#include "shared/narrow.hpp"

#include <memory>

namespace concordia::line_webhook {

NoticePushTalks resolve_notice_push_talks(const std::vector<NoticePushTarget>& targets, const std::vector<PushTalkRow>& links,
	std::string_view service) {
	NoticePushTalks out;
	const NoticePushTarget* found = nullptr;
	for (const auto& candidate : targets) {
		if (candidate.target.name == service) {
			found = &candidate;
			break;
		}
	}
	if (!found) {
		out.skipped = "unknown_service";
		return out;
	}
	if (!found->target.enabled) {
		out.skipped = "service_disabled";
		return out;
	}
	if (!found->push_enabled) {
		out.skipped = "push_disabled";
		return out;
	}
	out.channel = found->target.channel;
	out.talk_ids = select_push_talks(links, out.channel, service);
	return out;
}

std::string notice_push_retry_key(std::string_view channel, std::string_view service, std::string_view message_id, std::size_t index) {
	return derive_push_retry_key(channel, service, "discord-notice:" + std::string(message_id), std::to_string(index));
}

NoticePusher make_notice_pusher(NoticePushDeps deps) {
	auto shared = std::make_shared<NoticePushDeps>(std::move(deps));
	return [shared](const NoticePushRequest& request) {
		NoticePushReport report;
		const auto resolved = resolve_notice_push_talks(shared->targets(), shared->talk_links(), request.service);
		if (!resolved.skipped.empty()) {
			report.skipped = resolved.skipped;
			return report;
		}
		if (resolved.talk_ids.empty()) return report;
		const auto access_token = shared->access_token(resolved.channel);
		if (!access_token) {
			report.skipped = "channel_access_token_missing";
			return report;
		}
		//再送しない (LINE-WH-INV-30)。トークごとに 1 回だけ送る (TS 版は同時に送るが、集計は宛先の順で同じ)
		report.talks = shared::narrow<int>(resolved.talk_ids.size());
		for (std::size_t index = 0; index < resolved.talk_ids.size(); ++index) {
			PushRequest push;
			push.access_token = *access_token;
			push.to = resolved.talk_ids[index];
			push.texts = request.texts;
			push.retry_key = notice_push_retry_key(resolved.channel, request.service, request.message_id, index);
			ApiOutcome outcome;
			try {
				outcome = shared->send ? shared->send(push) : ApiOutcome{};
			} catch (...) {
				outcome = ApiOutcome{};
			}
			if (outcome.ok) ++report.sent;
			else report.failed_statuses.push_back(outcome.status);
		}
		return report;
	};
}

} // namespace concordia::line_webhook
