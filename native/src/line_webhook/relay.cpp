// Domain: line-webhook-relay
#include "line_webhook/relay.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::line_webhook {

using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::http::FetchError;
using lapilli::http::FetchErrorKind;

bool verify_signature(std::string_view channel_secret, std::string_view body, const std::optional<std::string>& signature) {
	if (channel_secret.empty() || !signature || signature->empty()) return false;
	const std::string expected = lapilli::crypto::hmac_sha256(channel_secret, body);
	//base64 として読めない (正規の形でない)・長さ違いは不一致
	const auto given = lapilli::crypto::base64_decode(*signature);
	if (!given || given->size() != expected.size()) return false;
	return lapilli::crypto::constant_time_equal(*given, expected);
}

lapilli::http::Headers build_relay_headers(const Target& service, std::string_view relay_token, std::size_t body_bytes) {
	lapilli::http::Headers headers{
		{"content-type", "application/json"},
		{"authorization", "Bearer " + std::string(relay_token)},
		{"x-concordia-line-target", service.name},
		{"x-concordia-line-channel", service.channel},
		{"content-length", std::to_string(body_bytes)},
	};
	//指定が無ければ HTTP クライアントが URL のホストを入れる
	if (service.host) headers.emplace_back("host", *service.host);
	return headers;
}

RelayOutcome relay_http(const RelayInput& input, const FetchFn& fetch) {
	ClientRequest request;
	request.method = "POST";
	request.url = input.url;
	request.headers = input.headers;
	request.body = input.body;
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = input.timeout;
	request.timeout = input.timeout;
	request.max_body = kMaxRelayResponseBytes;
	request.user_agent = input.user_agent;
	RelayOutcome outcome;
	try {
		const ClientResponse response = fetch ? fetch(request) : lapilli::http::fetch(request);
		outcome.responded = true;
		outcome.status = response.status;
		outcome.body = response.body;
	} catch (const FetchError& error) {
		switch (error.kind()) {
		case FetchErrorKind::timeout:
			outcome.reason = "timeout";
			break;
		case FetchErrorKind::too_large:
			outcome.reason = "response_too_large";
			break;
		default:
			outcome.reason = "connect";
			break;
		}
	} catch (...) {
		outcome.reason = "connect";
	}
	return outcome;
}

} // namespace concordia::line_webhook
