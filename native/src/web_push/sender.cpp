// Domain: session-message-webui
// @spec セッションメッセージ層 — 後続フェーズ設計 / 1. WebUI / 1.4 通知 (Web Push・確定)
#include "web_push/sender.hpp"

#include "web_push/encryption.hpp"

#include <lapilli/crypto.hpp>

#include <stdexcept>

namespace concordia::web_push {

namespace {

//購読の鍵 (末尾の = は 2 つまで許す。TS 版の検査と同じ)
std::optional<std::string> decode_key(std::string_view text) {
	while (!text.empty() && text.back() == '=') text.remove_suffix(1);
	return lapilli::crypto::base64url_decode(text);
}

bool is_test_endpoint(std::string_view endpoint, const EndpointPolicy& policy) {
	return policy.test_base && endpoint.substr(0, policy.test_base->size() + 1) == *policy.test_base + "/";
}

} // namespace

PushSender::PushSender(SenderOptions options) : options_(std::move(options)) {
	if (!options_.fetch) options_.fetch = [](const lapilli::http::ClientRequest& request) { return lapilli::http::fetch(request); };
}

lapilli::http::ClientRequest PushSender::build_request(const Subscription& subscription, std::string_view payload) const {
	if (!is_allowed_endpoint(subscription.endpoint, options_.policy)) throw std::invalid_argument("endpoint_not_allowed");
	auto p256dh = decode_key(subscription.p256dh);
	auto auth = decode_key(subscription.auth);
	if (!p256dh || !auth) throw std::invalid_argument("subscription_keys_unreadable");
	const auto audience = vapid_audience(subscription.endpoint);
	if (!audience) throw std::invalid_argument("endpoint_not_allowed");
	lapilli::http::ClientRequest request;
	try {
		request.body = encrypt_aes128gcm(payload, *p256dh, *auth);
	} catch (const EncryptionError&) {
		lapilli::crypto::cleanse(*auth);
		throw std::invalid_argument("subscription_keys_invalid");
	}
	lapilli::crypto::cleanse(*auth);
	const std::int64_t now = options_.now_seconds();
	const std::string jwt = make_vapid_jwt(*audience, options_.subject, now + kVapidExpirySeconds, options_.keys);
	request.method = "POST";
	request.url = subscription.endpoint;
	request.headers.emplace_back("ttl", std::to_string(kDefaultTtlSeconds));
	request.headers.emplace_back("content-encoding", "aes128gcm");
	request.headers.emplace_back("content-type", "application/octet-stream");
	request.headers.emplace_back("authorization", vapid_authorization(jwt, options_.keys));
	request.redirect = lapilli::http::RedirectMode::manual;
	//押し出し先は公開のアドレスだけ (DNS で内側へ向けられても繋がない)。試験の口だけは loopback
	request.address_policy = is_test_endpoint(subscription.endpoint, options_.policy) ? lapilli::http::AddressPolicy::allow
																					   : lapilli::http::AddressPolicy::public_only;
	request.connect_timeout = std::chrono::milliseconds(10000);
	request.timeout = std::chrono::milliseconds(20000);
	request.max_body = 64u << 10;
	request.user_agent = "concordia-web-push";
	return request;
}

SendOutcome PushSender::send(const Subscription& subscription, std::string_view payload) const {
	SendOutcome out;
	lapilli::http::ClientRequest request;
	try {
		request = build_request(subscription, payload);
	} catch (const std::invalid_argument& error) {
		out.error = error.what();
		return out;
	} catch (const std::exception&) {
		out.error = "encrypt_failed";
		return out;
	}
	try {
		const auto response = options_.fetch(request);
		out.status = response.status;
		if (response.ok()) {
			out.kind = SendKind::delivered;
		} else if (response.status == 404 || response.status == 410) {
			out.kind = SendKind::gone;
		} else {
			out.error = "status";
		}
	} catch (const std::exception&) {
		//文言に URL が入りうるので出さない
		out.error = "fetch_failed";
	}
	return out;
}

WebPushService::WebPushService(WebPushRepository& repo, PushSender sender, std::function<std::int64_t()> now_seconds,
	std::function<void(const std::string&)> warn)
	: repo_(repo), sender_(std::move(sender)), now_seconds_(std::move(now_seconds)), warn_(std::move(warn)) {}

DeliveryReport WebPushService::notify(const Notification& notification) {
	DeliveryReport report;
	const std::string payload = notification_payload(notification);
	for (const auto& subscription : repo_.list_active(notification.owner_user_id)) {
		++report.attempted;
		const auto outcome = sender_.send(subscription, payload);
		try {
			switch (outcome.kind) {
			case SendKind::delivered:
				++report.delivered;
				repo_.record_success(subscription.endpoint);
				break;
			case SendKind::gone:
				++report.removed;
				repo_.remove(subscription.endpoint);
				break;
			case SendKind::failed:
				++report.failed;
				repo_.record_failure(subscription.endpoint, now_seconds_());
				warn_("web push delivery failed (" + outcome.error + (outcome.status ? " " + std::to_string(outcome.status) : "") + ")");
				break;
			}
		} catch (const std::exception&) {
			warn_("web push bookkeeping failed");
		}
	}
	return report;
}

} // namespace concordia::web_push
