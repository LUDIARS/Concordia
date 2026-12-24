// Domain: line-webhook-relay
#include "line_webhook/line_api.hpp"

#include <lapilli/json.hpp>

#include <chrono>

namespace concordia::line_webhook {

using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;

namespace {

constexpr std::chrono::milliseconds kApiTimeout{5000};

ClientRequest api_request(const std::string& url, const std::string& access_token, std::string body) {
	ClientRequest request;
	request.method = "POST";
	request.url = url;
	request.headers.emplace_back("content-type", "application/json");
	request.headers.emplace_back("authorization", "Bearer " + access_token);
	request.body = std::move(body);
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = kApiTimeout;
	request.timeout = kApiTimeout;
	request.max_body = 1024 * 1024;
	request.user_agent = "concordia-line-relay";
	return request;
}

//送って status を返す。送れなかったら nullopt (本文は見ない)
std::optional<int> send(const FetchFn& fetch, const ClientRequest& request) {
	try {
		const ClientResponse response = fetch ? fetch(request) : lapilli::http::fetch(request);
		return response.status;
	} catch (...) {
		return std::nullopt;
	}
}

} // namespace

ReplySender make_reply_sender(std::string api_base, FetchFn fetch) {
	const std::string url = std::move(api_base) + std::string(kLineReplyPath);
	return [url, fetch = std::move(fetch)](const ReplyRequest& input) {
		Json body = Json::object();
		body["replyToken"] = input.reply.reply_token;
		body["messages"] = Json(input.reply.messages);
		const auto status = send(fetch, api_request(url, input.access_token, lapilli::json::stringify(body)));
		if (!status) return ApiOutcome{false, std::nullopt};
		if (*status >= 200 && *status <= 299) return ApiOutcome{true, std::nullopt};
		return ApiOutcome{false, *status};
	};
}

PushSender make_push_sender(std::string api_base, FetchFn fetch) {
	const std::string url = std::move(api_base) + std::string(kLinePushPath);
	return [url, fetch = std::move(fetch)](const PushRequest& input) {
		Json body = Json::object();
		body["to"] = input.to;
		Json messages = Json::array();
		for (const auto& text : input.texts) {
			Json message = Json::object();
			message["type"] = "text";
			message["text"] = text;
			messages.push_back(std::move(message));
		}
		body["messages"] = std::move(messages);
		auto request = api_request(url, input.access_token, lapilli::json::stringify(body));
		request.headers.emplace_back("x-line-retry-key", input.retry_key);
		const auto status = send(fetch, request);
		if (!status) return ApiOutcome{false, std::nullopt};
		if ((*status >= 200 && *status <= 299) || *status == 409) return ApiOutcome{true, std::nullopt};
		return ApiOutcome{false, *status};
	};
}

} // namespace concordia::line_webhook
