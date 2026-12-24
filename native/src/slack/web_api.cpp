// Domain: chat-platforms
#include "slack/web_api.hpp"

#include "shared/narrow.hpp"
#include "shared/number_text.hpp"

#include <lapilli/url.hpp>

#include <cmath>
#include <thread>

namespace concordia::slack {

using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::json::Json;

namespace {

constexpr const char* kUserAgent = "concordia-slack";

std::optional<std::int64_t> retry_after_ms(const ClientResponse& response) {
	const auto header = response.header("retry-after");
	const auto seconds = header ? shared::parse_number(*header) : std::nullopt;
	if (!seconds) return std::nullopt;
	return shared::saturate_int64(std::ceil(*seconds * 1000));
}

std::optional<std::string> text_at(const Json& object, const char* key) {
	if (!object.is_object()) return std::nullopt;
	const auto it = object.find(key);
	if (it == object.end() || !it->is_string()) return std::nullopt;
	return it->get<std::string>();
}

//Slack の error の符号は英小文字と _ だけ。違う形ならログに出さない
std::string error_code(const Json& body) {
	const auto code = text_at(body, "error");
	if (!code || code->empty() || code->size() > 64) return "unknown";
	for (const char c : *code) {
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return "unknown";
	}
	return *code;
}

} // namespace

bool usable_socket_url(const std::string& url, bool loopback) {
	const auto parsed = lapilli::url::parse(url);
	if (!parsed || !parsed->username.empty() || !parsed->password.empty()) return false;
	const auto host = parsed->bare_hostname();
	if (parsed->protocol == "wss:") {
		return host == "slack.com" || (host.size() > 10 && host.compare(host.size() - 10, 10, ".slack.com") == 0);
	}
	return loopback && parsed->protocol == "ws:" && host == "127.0.0.1";
}

bool usable_upload_url(const std::string& url, bool loopback) {
	const auto parsed = lapilli::url::parse(url);
	if (!parsed || !parsed->username.empty() || !parsed->password.empty()) return false;
	const auto host = parsed->bare_hostname();
	return parsed->protocol == "https:" ? host == "slack.com" || host.ends_with(".slack.com") : loopback && parsed->protocol == "http:" && host == "127.0.0.1";
}

SlackWebApi::SlackWebApi(SlackApiConfig config, Fetch fetch, Sleep sleep)
	: config_(std::move(config)),
	  fetch_(fetch ? std::move(fetch) : Fetch([](const ClientRequest& r) { return lapilli::http::fetch(r); })),
	  sleep_(sleep ? std::move(sleep) : Sleep([](std::chrono::milliseconds d) { std::this_thread::sleep_for(d); })) {}

SlackCallResult SlackWebApi::call(const std::string& method, const Json& body, bool app_level) const {
	//apps.connections.open は引数を持たない (公式の client と同じく form で送る)
	if (app_level) return send(method, true, "application/x-www-form-urlencoded", {});
	return send(method, false, "application/json; charset=utf-8", lapilli::json::stringify(body));
}

SlackCallResult SlackWebApi::call_form(const std::string& method, const lapilli::url::QueryList& params) const {
	return send(method, false, "application/x-www-form-urlencoded", lapilli::url::serialize_query(params));
}

SlackCallResult SlackWebApi::upload_file(const std::string& channel_id, const std::optional<std::string>& thread, const std::string& filename, const std::string& bytes, const std::string& comment) const {
	const auto place = call_form("files.getUploadURLExternal", {{"filename", filename}, {"length", std::to_string(bytes.size())}});
	if (!place.ok) return place;
	const auto url = text_at(*place.body, "upload_url");
	const auto id = text_at(*place.body, "file_id");
	SlackCallResult failed;
	if (!url || !id || !usable_upload_url(*url, config_.loopback)) {
		failed.error = "slack gave an unusable upload url";
		return failed;
	}
	ClientRequest request;
	request.method = "POST";
	request.url = *url;
	request.headers = {{"content-type", "application/octet-stream"}};
	request.body = bytes;
	request.user_agent = kUserAgent;
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = config_.connect_timeout;
	request.timeout = config_.timeout;
	try {
		failed.status = fetch_(request).status;
	} catch (const lapilli::http::FetchError& error) {
		failed.error = std::string("slack upload failed: ") + lapilli::http::kind_name(error.kind());
		return failed;
	}
	if (failed.status < 200 || failed.status > 299) {
		failed.error = "slack upload responded " + std::to_string(failed.status);
		return failed;
	}
	Json body{{"files", Json::array({Json{{"id", *id}, {"title", filename}}})}, {"channel_id", channel_id}, {"initial_comment", comment}};
	if (thread) body["thread_ts"] = *thread;
	return call("files.completeUploadExternal", body);
}

SlackCallResult SlackWebApi::send(const std::string& method, bool app_level, std::string content_type, std::string body) const {
	SlackCallResult result;
	const auto& token = app_level ? config_.app_token : config_.bot_token;
	if (token.empty()) {
		result.error = app_level ? "slack app token is not set" : "slack bot token is not set";
		return result;
	}
	ClientRequest request;
	request.method = "POST";
	request.url = config_.api_base + "/" + method;
	request.headers = {{"authorization", "Bearer " + token}, {"content-type", std::move(content_type)}};
	request.body = std::move(body);
	request.user_agent = kUserAgent;
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = config_.connect_timeout;
	request.timeout = config_.timeout;
	request.max_body = 4u << 20;
	for (int attempt = 0; attempt < 2; ++attempt) {
		ClientResponse response;
		try {
			response = fetch_(request);
		} catch (const lapilli::http::FetchError& error) {
			result.status = 0;
			result.error = std::string("slack request failed: ") + lapilli::http::kind_name(error.kind());
			return result;
		}
		result.status = response.status;
		if (response.status == 429 && attempt == 0) {
			const auto wait = retry_after_ms(response);
			if (wait && *wait >= 0 && *wait <= 5000) {
				sleep_(std::chrono::milliseconds(*wait));
				continue;
			}
		}
		if (!response.ok()) {
			result.error = "slack responded " + std::to_string(response.status);
			return result;
		}
		const auto parsed = lapilli::json::try_parse(response.body);
		if (!parsed || !parsed->is_object()) {
			result.error = "slack responded with no json";
			return result;
		}
		const auto ok = parsed->find("ok");
		if (ok == parsed->end() || !ok->is_boolean() || !ok->get<bool>()) {
			result.code = error_code(*parsed);
			result.error = "slack error " + result.code;
			return result;
		}
		result.ok = true;
		result.error.clear();
		result.body = *parsed;
		return result;
	}
	return result;
}

SlackCallResult SlackWebApi::post_message(const std::string& channel_id, const std::string& text) const {
	Json body = Json::object();
	body["channel"] = channel_id;
	body["text"] = text;
	//Slack の書き方・名前の解決・リンクの展開をしない (誰も呼ばない、外のページを読みに行かない)
	body["mrkdwn"] = false;
	body["parse"] = "none";
	body["link_names"] = false;
	body["unfurl_links"] = false;
	body["unfurl_media"] = false;
	return call("chat.postMessage", body);
}

std::optional<SlackIdentity> SlackWebApi::auth_test() const {
	const auto result = call("auth.test", Json::object());
	if (!result.ok || !result.body) return std::nullopt;
	const auto team = text_at(*result.body, "team_id");
	const auto user = text_at(*result.body, "user_id");
	if (!team || team->empty()) return std::nullopt;
	return SlackIdentity{*team, user.value_or("")};
}

std::optional<std::string> SlackWebApi::open_connection(std::string* why) const {
	const auto result = call("apps.connections.open", Json::object(), true);
	if (!result.ok || !result.body) {
		if (why) *why = result.error;
		return std::nullopt;
	}
	auto url = text_at(*result.body, "url");
	if (!url || !usable_socket_url(*url, config_.loopback)) {
		if (why) *why = "slack gave an unusable socket url";
		return std::nullopt;
	}
	return url;
}

} // namespace concordia::slack
