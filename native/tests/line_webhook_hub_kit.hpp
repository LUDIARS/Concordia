// Domain: line-webhook-relay
// LINE の webhook の hub のテストで共に使う送り先・要求・台本 (line_webhook_hub・line_webhook_hub_reply・line_webhook_admin・line_webhook_runtime)
#pragma once
#include "http/line_webhook_routes.hpp"
#include "line_webhook/hub.hpp"
#include "line_webhook/runtime.hpp"
#include "line_webhook/secrets.hpp"
#include "line_webhook/talk_links.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>
#include <filesystem>
#include <future>
#include <map>
#include <mutex>
#include <thread>

namespace concordia::test::line_hub_kit {

using namespace concordia;
using namespace concordia::line_webhook;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

//テスト値 (実物ではない)
inline const std::string kChannelSecret = "example-channel-secret";
inline const std::string kAccessToken = "example-access-token";
inline const std::map<std::string, std::string> kRelayTokens = {{"mf", "example-relay-token-mf"}, {"mm", "example-relay-token-mm"}};
inline const std::string kGroup = "C0000000000000000000000000000000a";
inline const std::string kUser = "U0000000000000000000000000000000b";
inline const std::string kPushToken = "example-push-token";

inline std::string sign(const std::string& body) {
	return lapilli::crypto::base64_encode(lapilli::crypto::hmac_sha256(kChannelSecret, body));
}

inline Json obj(const char* text) { return lapilli::json::parse(text); }

inline Json say(const std::string& text) { return Json::array({{{"type", "text"}, {"text", text}}}); }

struct Upstream {
	std::string url;
	std::vector<RelayInput> received;
	std::function<std::pair<int, Json>()> answer = [] { return std::pair<int, Json>{200, obj(R"({"replies":[]})")}; };
};

inline Target target(const std::string& name, const std::string& channel = "ludiars", std::vector<std::string> keywords = {}) {
	Target t;
	t.name = name;
	t.url = "http://" + name + ".example.test/integrations/line/webhook";
	t.enabled = true;
	t.channel = channel;
	t.keywords = std::move(keywords);
	return t;
}

struct Fixture {
	std::vector<Target> targets = {target("mf", "ludiars", {"おてつだい"}), target("mm", "ludiars", {"メモリア"})};
	ChannelSecrets secrets{kChannelSecret, kAccessToken};
	std::map<std::string, std::optional<std::string>> relay_tokens = {{"mf", kRelayTokens.at("mf")}, {"mm", kRelayTokens.at("mm")}};
	std::optional<std::string> relay_failure;
	MemoryTalkLinkStore links;
	std::map<std::string, Upstream> upstreams;
	std::vector<ReplyRequest> reply_calls;
	std::function<ApiOutcome()> reply_outcome = [] { return ApiOutcome{true, std::nullopt}; };
	std::vector<std::string> logged;
	//push
	std::optional<std::string> push_hash = hash_push_token(kPushToken);
	bool push_enabled = true;
	std::vector<PushRequest> push_calls;
	std::function<ApiOutcome(const PushRequest&)> push_outcome = [](const PushRequest&) { return ApiOutcome{true, std::nullopt}; };
	std::shared_ptr<PushLedger> ledger = std::make_shared<PushLedger>();
	std::mutex mutex;

	Fixture() {
		for (const auto& name : {"mf", "mm"}) upstreams[name].url = "http://" + std::string(name) + ".example.test/integrations/line/webhook";
	}

	LineHub hub() {
		HubDeps deps;
		deps.targets = [this] { return targets; };
		deps.secrets = [this](const std::string&) { return secrets; };
		deps.relay_token = [this](const std::string& service) {
			const auto it = relay_tokens.find(service);
			return it == relay_tokens.end() ? std::nullopt : it->second;
		};
		deps.talk_links = &links;
		deps.relay = [this](const RelayInput& input) {
			RelayOutcome outcome;
			if (relay_failure) {
				outcome.reason = *relay_failure;
				return outcome;
			}
			std::lock_guard lock(mutex);
			for (auto& [name, upstream] : upstreams) {
				if (upstream.url != input.url) continue;
				upstream.received.push_back(input);
				const auto [status, body] = upstream.answer();
				outcome.responded = true;
				outcome.status = status;
				outcome.body = lapilli::json::stringify(body);
				return outcome;
			}
			throw std::runtime_error("unexpected relay destination");
		};
		deps.send_reply = [this](const ReplyRequest& request) {
			std::lock_guard lock(mutex);
			reply_calls.push_back(request);
			return reply_outcome();
		};
		deps.push_token_hash = [this](const std::string&) { return push_hash; };
		deps.push_enabled = [this](const std::string&) { return push_enabled; };
		deps.send_push = [this](const PushRequest& request) {
			std::lock_guard lock(mutex);
			push_calls.push_back(request);
			return push_outcome(request);
		};
		deps.ledger = ledger;
		deps.log = [this](const std::string& line) {
			std::lock_guard lock(mutex);
			logged.push_back(line);
		};
		deps.now = [] { return std::int64_t{1000}; };
		return LineHub(std::move(deps));
	}

	std::vector<RelayInput>& received(const std::string& name) { return upstreams[name].received; }
};

inline ServerRequest post(const std::string& path, std::string body, lapilli::http::Headers headers = {}) {
	ServerRequest r;
	r.method = "POST";
	r.target = path;
	r.path = path;
	r.body = std::move(body);
	r.headers = std::move(headers);
	r.remote_address = "127.0.0.1";
	return r;
}

inline Json text_event(const std::string& text, const std::string& reply_token = "reply-token-1", const std::string& group = kGroup) {
	Json event = Json::object();
	event["type"] = "message";
	event["replyToken"] = reply_token;
	event["source"] = {{"type", "group"}, {"groupId", group}, {"userId", "U0"}};
	event["message"] = {{"type", "text"}, {"id", "1"}, {"text", text}};
	return event;
}

inline std::string events_body(const Json& events) {
	Json body = Json::object();
	body["destination"] = "U-bot";
	body["events"] = events;
	return lapilli::json::stringify(body);
}

//正しい署名付きで LINE からの webhook を送り、返信まで済ませる
inline ServerResponse deliver(Fixture& f, const Json& events, const std::string& channel = "ludiars", std::optional<std::string> signature = std::nullopt) {
	const auto body = events.is_string() ? events.get<std::string>() : events_body(events);
	lapilli::http::Headers headers = {
		{"cf-ray", "8f00000000000000-NRT"}, {"x-forwarded-for", "198.51.100.7"}, {"cookie", "__Host-cc-sso=t"},
		{"content-type", "application/json; charset=utf-8"}, {"x-line-signature", signature.value_or(sign(body))},
	};
	auto result = f.hub().handle(post("/hooks/line/" + channel, body, std::move(headers)));
	if (result.after) result.after();
	return std::move(result.response);
}

inline Json body_of(const ServerResponse& response) { return lapilli::json::parse(response.body); }

inline std::optional<std::string> header(const ServerResponse& response, const char* name) {
	return lapilli::http::header_value(response.headers, name);
}

inline std::optional<std::string> header(const RelayInput& input, const char* name) { return lapilli::http::header_value(input.headers, name); }

inline bool any_log(const Fixture& f, const std::string& part) {
	return std::any_of(f.logged.begin(), f.logged.end(), [&part](const std::string& line) { return line.find(part) != std::string::npos; });
}

inline std::vector<TalkLink> links_of(Fixture& f, const std::string& talk = kGroup) { return f.links.for_talk("ludiars", talk); }

inline lapilli::sqlite::Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return lapilli::sqlite::Database::open(":memory:", options);
}

inline const std::vector<std::string> kAdminEntries = {
	R"({"name":"mf","url":"http://192.0.2.10:8080/integrations/line/webhook","enabled":true,"channel":"ludiars","keywords":["おてつだい"]})",
	R"({"name":"mm","url":"http://192.0.2.11/hook","enabled":false,"channel":"ludiars"})",
};

} // namespace concordia::test::line_hub_kit
