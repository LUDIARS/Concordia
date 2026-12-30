// P6c: LINE の中継の受け口・push の口・管理の口・保存 (TS 版 src/line-webhook/route.test.ts・push-route.test.ts・
// hub.test.ts (管理 API)・talk-links.test.ts・relay.test.ts の場合を写す)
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

using namespace concordia;
using namespace concordia::line_webhook;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

//テスト値 (実物ではない)
const std::string kChannelSecret = "example-channel-secret";
const std::string kAccessToken = "example-access-token";
const std::map<std::string, std::string> kRelayTokens = {{"mf", "example-relay-token-mf"}, {"mm", "example-relay-token-mm"}};
const std::string kGroup = "C0000000000000000000000000000000a";
const std::string kUser = "U0000000000000000000000000000000b";
const std::string kPushToken = "example-push-token";

std::string sign(const std::string& body) {
	return lapilli::crypto::base64_encode(lapilli::crypto::hmac_sha256(kChannelSecret, body));
}

Json obj(const char* text) { return lapilli::json::parse(text); }

Json say(const std::string& text) { return Json::array({{{"type", "text"}, {"text", text}}}); }

struct Upstream {
	std::string url;
	std::vector<RelayInput> received;
	std::function<std::pair<int, Json>()> answer = [] { return std::pair<int, Json>{200, obj(R"({"replies":[]})")}; };
};

Target target(const std::string& name, const std::string& channel = "ludiars", std::vector<std::string> keywords = {}) {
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

ServerRequest post(const std::string& path, std::string body, lapilli::http::Headers headers = {}) {
	ServerRequest r;
	r.method = "POST";
	r.target = path;
	r.path = path;
	r.body = std::move(body);
	r.headers = std::move(headers);
	r.remote_address = "127.0.0.1";
	return r;
}

Json text_event(const std::string& text, const std::string& reply_token = "reply-token-1", const std::string& group = kGroup) {
	Json event = Json::object();
	event["type"] = "message";
	event["replyToken"] = reply_token;
	event["source"] = {{"type", "group"}, {"groupId", group}, {"userId", "U0"}};
	event["message"] = {{"type", "text"}, {"id", "1"}, {"text", text}};
	return event;
}

std::string events_body(const Json& events) {
	Json body = Json::object();
	body["destination"] = "U-bot";
	body["events"] = events;
	return lapilli::json::stringify(body);
}

//正しい署名付きで LINE からの webhook を送り、返信まで済ませる
ServerResponse deliver(Fixture& f, const Json& events, const std::string& channel = "ludiars", std::optional<std::string> signature = std::nullopt) {
	const auto body = events.is_string() ? events.get<std::string>() : events_body(events);
	lapilli::http::Headers headers = {
		{"cf-ray", "8f00000000000000-NRT"}, {"x-forwarded-for", "198.51.100.7"}, {"cookie", "__Host-cc-sso=t"},
		{"content-type", "application/json; charset=utf-8"}, {"x-line-signature", signature.value_or(sign(body))},
	};
	auto result = f.hub().handle(post("/hooks/line/" + channel, body, std::move(headers)));
	if (result.after) result.after();
	return std::move(result.response);
}

Json body_of(const ServerResponse& response) { return lapilli::json::parse(response.body); }

std::optional<std::string> header(const ServerResponse& response, const char* name) {
	return lapilli::http::header_value(response.headers, name);
}

std::optional<std::string> header(const RelayInput& input, const char* name) { return lapilli::http::header_value(input.headers, name); }

bool any_log(const Fixture& f, const std::string& part) {
	return std::any_of(f.logged.begin(), f.logged.end(), [&part](const std::string& line) { return line.find(part) != std::string::npos; });
}

std::vector<TalkLink> links_of(Fixture& f, const std::string& talk = kGroup) { return f.links.for_talk("ludiars", talk); }

lapilli::sqlite::Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return lapilli::sqlite::Database::open(":memory:", options);
}

} // namespace

// ---- 署名の検証

LAPILLI_TEST("hub: 署名が一致すればトンネル経由でも通り、200 {} と no-store") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mf", 1);
	const auto res = deliver(f, Json::array({text_event("ただいま")}));
	LAPILLI_CHECK_EQ(res.status, 200);
	LAPILLI_CHECK(body_of(res) == Json::object());
	LAPILLI_CHECK(header(res, "cache-control") == std::optional<std::string>("no-store"));
	LAPILLI_CHECK_EQ(f.received("mf").size(), std::size_t{1});
}

LAPILLI_TEST("hub: 署名が一致しない・無いなら 401 で、サービスへ送らない") {
	Fixture f;
	const auto wrong = deliver(f, Json::array({text_event("おてつだい")}), "ludiars", sign("{}"));
	LAPILLI_CHECK_EQ(wrong.status, 401);
	LAPILLI_CHECK(body_of(wrong) == obj(R"({"error":"signature_rejected"})"));
	const auto missing = f.hub().handle(post("/hooks/line/ludiars", "{}")).response;
	LAPILLI_CHECK_EQ(missing.status, 401);
	LAPILLI_CHECK(f.received("mf").empty());
	LAPILLI_CHECK(f.reply_calls.empty());
}

LAPILLI_TEST("hub: チャネルシークレット未設定なら 503、events 配列が無ければ 400") {
	Fixture f;
	f.secrets.channel_secret.reset();
	const auto res = deliver(f, Json::array({text_event("おてつだい")}));
	LAPILLI_CHECK_EQ(res.status, 503);
	LAPILLI_CHECK(body_of(res) == obj(R"({"error":"line_channel_not_configured"})"));
	LAPILLI_CHECK(f.received("mf").empty());
	Fixture g;
	const auto invalid = deliver(g, Json(R"({"destination":"U-bot"})"));
	LAPILLI_CHECK_EQ(invalid.status, 400);
	LAPILLI_CHECK(body_of(invalid) == obj(R"({"error":"invalid_body"})"));
}

// ---- 振り分けと転送

LAPILLI_TEST("hub: 呼びかけの言葉で始まる発言はそのサービスだけへ、受けた形のまま送る") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mf", 1);
	const auto event = text_event("メモリア きょうのこと");
	deliver(f, Json::array({event}));
	LAPILLI_CHECK(f.received("mf").empty());
	LAPILLI_CHECK_EQ(f.received("mm").size(), std::size_t{1});
	Json expected = Json::object();
	expected["destination"] = "U-bot";
	expected["events"] = Json::array({event});
	LAPILLI_CHECK(lapilli::json::parse(f.received("mm")[0].body) == expected);
}

LAPILLI_TEST("hub: 中継トークン・サービス名・チャネル名を付け、LINE の署名・cf-*・x-forwarded-*・Cookie は送らない") {
	Fixture f;
	LAPILLI_CHECK_EQ(deliver(f, Json::array({text_event("おてつだい")})).status, 200);
	LAPILLI_CHECK_EQ(f.received("mf").size(), std::size_t{1});
	const auto& sent = f.received("mf")[0];
	LAPILLI_CHECK(header(sent, "content-type") == std::optional<std::string>("application/json"));
	LAPILLI_CHECK(header(sent, "authorization") == std::optional<std::string>("Bearer " + kRelayTokens.at("mf")));
	LAPILLI_CHECK(header(sent, "x-concordia-line-target") == std::optional<std::string>("mf"));
	LAPILLI_CHECK(header(sent, "x-concordia-line-channel") == std::optional<std::string>("ludiars"));
	LAPILLI_CHECK(!header(sent, "x-line-signature").has_value());
	LAPILLI_CHECK(!header(sent, "cookie").has_value());
	for (const auto& [name, value] : sent.headers) LAPILLI_CHECK(name.rfind("cf-", 0) != 0 && name.rfind("x-forwarded-", 0) != 0);
}

LAPILLI_TEST("hub: host を指定したサービスには Host をそれにして送る") {
	Fixture f;
	f.targets = {target("mf", "ludiars", {"おてつだい"})};
	f.targets[0].host = "mf-hook.example.test";
	deliver(f, Json::array({text_event("おてつだい")}));
	LAPILLI_CHECK_EQ(f.received("mf").size(), std::size_t{1});
	LAPILLI_CHECK(header(f.received("mf")[0], "host") == std::optional<std::string>("mf-hook.example.test"));
}

LAPILLI_TEST("hub: 言葉の無い発言はふだんの相手だけへ、紐付けが無ければ誰にも回さず、イベントが無ければ 200 {}") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mm", 1);
	f.links.link("ludiars", kGroup, "mf", 2);
	deliver(f, Json::array({text_event("ただいま")}));
	LAPILLI_CHECK(f.received("mf").empty());
	LAPILLI_CHECK_EQ(f.received("mm").size(), std::size_t{1});
	Fixture g;
	const auto none = deliver(g, Json::array({text_event("ただいま")}));
	LAPILLI_CHECK_EQ(none.status, 200);
	LAPILLI_CHECK(body_of(none) == Json::object());
	LAPILLI_CHECK(g.received("mf").empty() && g.received("mm").empty());
	const auto verify = deliver(g, Json::array());
	LAPILLI_CHECK_EQ(verify.status, 200);
	LAPILLI_CHECK(g.received("mf").empty());
}

LAPILLI_TEST("hub: channel の無い既存の mf 行は /hooks/line/mf で受ける") {
	Fixture f;
	f.targets = {target("mf", "mf")};
	f.links.link("mf", kGroup, "mf", 1);
	LAPILLI_CHECK_EQ(deliver(f, Json::array({text_event("ただいま")}), "mf").status, 200);
	LAPILLI_CHECK_EQ(f.received("mf").size(), std::size_t{1});
	LAPILLI_CHECK(header(f.received("mf")[0], "x-concordia-line-channel") == std::optional<std::string>("mf"));
}

// ---- つなぐ

LAPILLI_TEST("hub: つなぐ は全サービスへ回し、linked を返したサービスをつなぎ、初めてならふだんの相手にする") {
	Fixture f;
	f.upstreams["mm"].answer = [] {
		Json body = obj(R"({"linked":true})");
		body["replies"] = Json::array({{{"replyToken", "reply-token-1"}, {"messages", say("つながりました")}}});
		return std::pair<int, Json>{200, body};
	};
	LAPILLI_CHECK_EQ(deliver(f, Json::array({text_event("つなぐ １２３４")})).status, 200);
	LAPILLI_CHECK_EQ(f.received("mf").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.received("mm").size(), std::size_t{1});
	LAPILLI_CHECK(links_of(f) == (std::vector<TalkLink>{{"mm", true}}));
	LAPILLI_CHECK_EQ(f.reply_calls.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.reply_calls[0].access_token, kAccessToken);
	LAPILLI_CHECK(f.reply_calls[0].reply == (Reply{"reply-token-1", {say("つながりました")[0]}}));
}

LAPILLI_TEST("hub: 2 つ目につながったサービスはふだんの相手にならない") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mm", 1);
	f.upstreams["mf"].answer = [] { return std::pair<int, Json>{200, obj(R"({"replies":[],"linked":true})")}; };
	deliver(f, Json::array({text_event("つなぐ 99")}));
	LAPILLI_CHECK(links_of(f) == (std::vector<TalkLink>{{"mm", true}, {"mf", false}}));
}

LAPILLI_TEST("hub: つなぐ でない本文への linked は記録しない、unlinked は紐付けを消す") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mm", 1);
	f.upstreams["mf"].answer = [] { return std::pair<int, Json>{200, obj(R"({"replies":[],"linked":true})")}; };
	deliver(f, Json::array({text_event("おてつだい")}));
	LAPILLI_CHECK(links_of(f) == (std::vector<TalkLink>{{"mm", true}}));
	f.upstreams["mm"].answer = [] { return std::pair<int, Json>{200, obj(R"({"replies":[],"unlinked":true})")}; };
	deliver(f, Json::array({text_event("ただいま")}));
	LAPILLI_CHECK(links_of(f).empty());
}

// ---- postback

LAPILLI_TEST("hub: 返信の postback data を包んで送り、押されたら外してそのサービスへ回す") {
	Fixture f;
	f.upstreams["mm"].answer = [] {
		return std::pair<int, Json>{200, obj(R"({"replies":[{"replyToken":"reply-token-1","messages":[{"type":"template","altText":"x",
			"template":{"type":"buttons","text":"どれ","actions":[{"type":"postback","label":"できた","data":"done=1"}]}}]}]})")};
	};
	deliver(f, Json::array({text_event("メモリア")}));
	LAPILLI_CHECK_EQ(f.reply_calls.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.reply_calls[0].reply.messages[0]["template"]["actions"][0]["data"].get<std::string>(), std::string("cc:mm:done=1"));
	Json pressed = obj(R"({"type":"postback","replyToken":"reply-token-2","source":{"type":"group"},"postback":{"data":"cc:mm:done=1"}})");
	pressed["source"]["groupId"] = kGroup;
	deliver(f, Json::array({pressed}));
	LAPILLI_CHECK_EQ(f.received("mm").size(), std::size_t{2});
	LAPILLI_CHECK(lapilli::json::parse(f.received("mm")[1].body)["events"][0]["postback"] == obj(R"({"data":"done=1"})"));
	LAPILLI_CHECK(f.received("mf").empty());
}

LAPILLI_TEST("hub: 包みの無い postback は回さず、包むと 300 文字を超える返信は包まずに送ってログに残す") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mf", 1);
	Json pressed = obj(R"({"type":"postback","replyToken":"reply-token-2","source":{"type":"group"},"postback":{"data":"done=1"}})");
	pressed["source"]["groupId"] = kGroup;
	LAPILLI_CHECK_EQ(deliver(f, Json::array({pressed})).status, 200);
	LAPILLI_CHECK(f.received("mf").empty() && f.received("mm").empty());
	Fixture g;
	g.targets = {target("mf", "ludiars", {"おてつだい"})};
	const std::string long_data(299, 'x');
	g.upstreams["mf"].answer = [long_data] {
		Json body = Json::object();
		body["replies"] = Json::array({{{"replyToken", "reply-token-1"}, {"messages", Json::array({{{"type", "postback"}, {"data", long_data}}})}}});
		return std::pair<int, Json>{200, body};
	};
	deliver(g, Json::array({text_event("おてつだい")}));
	LAPILLI_CHECK_EQ(g.reply_calls[0].reply.messages[0]["data"].get<std::string>(), long_data);
	LAPILLI_CHECK(any_log(g, "line postback data too long"));
}

// ---- 退出と参加

LAPILLI_TEST("hub: leave はつながっていた全サービスへ回し、そのトークの記録を消す") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mf", 1);
	f.links.link("ludiars", kGroup, "mm", 2);
	Json leave = obj(R"({"type":"leave","source":{"type":"group"}})");
	leave["source"]["groupId"] = kGroup;
	deliver(f, Json::array({leave}));
	LAPILLI_CHECK_EQ(f.received("mf").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.received("mm").size(), std::size_t{1});
	LAPILLI_CHECK(f.links.list().empty());
}

LAPILLI_TEST("hub: memberJoined / memberLeft はつながっているサービスだけへ") {
	Fixture f;
	f.links.link("ludiars", kGroup, "mf", 1);
	Json joined = obj(R"({"type":"memberJoined","source":{"type":"group"}})");
	joined["source"]["groupId"] = kGroup;
	Json left = joined;
	left["type"] = "memberLeft";
	deliver(f, Json::array({joined, left}));
	LAPILLI_CHECK_EQ(f.received("mf").size(), std::size_t{1});
	LAPILLI_CHECK_EQ(lapilli::json::parse(f.received("mf")[0].body)["events"].size(), std::size_t{2});
	LAPILLI_CHECK(f.received("mm").empty());
	LAPILLI_CHECK_EQ(f.links.list().size(), std::size_t{1});
}

LAPILLI_TEST("hub: join は全サービスへ回し、同じ replyToken の返信を設定順に合流する (5 件超は捨ててログ)") {
	Fixture f;
	const auto three = [](const std::string& prefix) {
		Json messages = Json::array();
		for (int i = 1; i <= 3; ++i) messages.push_back({{"type", "text"}, {"text", prefix + "-" + std::to_string(i)}});
		Json body = Json::object();
		body["replies"] = Json::array({{{"replyToken", "reply-token-join"}, {"messages", messages}}});
		return std::pair<int, Json>{200, body};
	};
	f.upstreams["mf"].answer = [three] { return three("mf"); };
	f.upstreams["mm"].answer = [three] { return three("mm"); };
	Json join = obj(R"({"type":"join","replyToken":"reply-token-join","source":{"type":"group"}})");
	join["source"]["groupId"] = kGroup;
	LAPILLI_CHECK_EQ(deliver(f, Json::array({join})).status, 200);
	LAPILLI_CHECK_EQ(f.reply_calls.size(), std::size_t{1});
	std::vector<std::string> texts;
	for (const auto& message : f.reply_calls[0].reply.messages) texts.push_back(message["text"].get<std::string>());
	LAPILLI_CHECK(texts == (std::vector<std::string>{"mf-1", "mf-2", "mf-3", "mm-1", "mm-2"}));
	LAPILLI_CHECK(any_log(f, "over the limit") && any_log(f, "dropped=1"));
}

// ---- LINE への応答

LAPILLI_TEST("hub: 一部の回し先が失敗しても 1 つ成功すれば 200、全部失敗なら 502 で返信しない") {
	Json join = obj(R"({"type":"join","replyToken":"reply-token-join","source":{"type":"group"}})");
	join["source"]["groupId"] = kGroup;
	Fixture f;
	f.upstreams["mf"].answer = [] { return std::pair<int, Json>{503, obj(R"({"error":"integration_not_configured"})")}; };
	f.upstreams["mm"].answer = [] {
		Json body = Json::object();
		body["replies"] = Json::array({{{"replyToken", "reply-token-join"}, {"messages", say("mm です")}}});
		return std::pair<int, Json>{200, body};
	};
	LAPILLI_CHECK_EQ(deliver(f, Json::array({join})).status, 200);
	LAPILLI_CHECK_EQ(f.reply_calls.size(), std::size_t{1});
	LAPILLI_CHECK(Json(f.reply_calls[0].reply.messages) == say("mm です"));
	Fixture g;
	g.upstreams["mf"].answer = [] { return std::pair<int, Json>{401, obj(R"({"error":"relay_token_rejected"})")}; };
	g.upstreams["mm"].answer = [] { return std::pair<int, Json>{200, obj(R"({"replies":[{"replyToken":"r","messages":[]}]})")}; };
	const auto failed = deliver(g, Json::array({join}));
	LAPILLI_CHECK_EQ(failed.status, 502);
	LAPILLI_CHECK(body_of(failed) == obj(R"({"error":"upstream_failed"})"));
	LAPILLI_CHECK(g.reply_calls.empty());
}

LAPILLI_TEST("hub: タイムアウト・接続失敗・中継トークン未設定は失敗として数える") {
	for (const char* reason : {"timeout", "connect"}) {
		Fixture f;
		f.targets = {target("mf", "ludiars", {"おてつだい"})};
		f.relay_failure = reason;
		LAPILLI_CHECK_EQ(deliver(f, Json::array({text_event("おてつだい")})).status, 502);
	}
	Fixture f;
	f.targets = {target("mf", "ludiars", {"おてつだい"})};
	f.relay_tokens["mf"].reset();
	LAPILLI_CHECK_EQ(deliver(f, Json::array({text_event("おてつだい")})).status, 502);
	LAPILLI_CHECK(f.received("mf").empty());
}

LAPILLI_TEST("hub: 返信が失敗しても例外でも LINE への 200 は変えず、アクセストークン未設定なら返信しない") {
	const auto reply_answer = [] {
		Json body = Json::object();
		body["replies"] = Json::array({{{"replyToken", "reply-token-1"}, {"messages", say("おかえり")}}});
		return std::pair<int, Json>{200, body};
	};
	Fixture f;
	f.targets = {target("mf", "ludiars", {"おてつだい"})};
	f.upstreams["mf"].answer = reply_answer;
	f.reply_outcome = [] { return ApiOutcome{false, 400}; };
	LAPILLI_CHECK_EQ(deliver(f, Json::array({text_event("おてつだい")})).status, 200);
	f.reply_outcome = []() -> ApiOutcome { throw std::runtime_error("offline"); };
	LAPILLI_CHECK_EQ(deliver(f, Json::array({text_event("おてつだい")})).status, 200);
	LAPILLI_CHECK_EQ(std::count_if(f.logged.begin(), f.logged.end(), [](const std::string& line) { return line.rfind("line reply failed", 0) == 0; }), 2);
	Fixture g;
	g.targets = f.targets;
	g.upstreams["mf"].answer = reply_answer;
	g.secrets.channel_access_token.reset();
	LAPILLI_CHECK_EQ(deliver(g, Json::array({text_event("おてつだい")})).status, 200);
	LAPILLI_CHECK(g.reply_calls.empty());
}

LAPILLI_TEST("hub: ログに秘密値・本文・署名・replyToken・トーク ID を出さない") {
	const Json events = Json::array({text_event("おてつだい ひみつの合言葉", "reply-token-secret")});
	const auto body = events_body(events);
	const auto answer = [] {
		Json out = Json::object();
		out["replies"] = Json::array({{{"replyToken", "reply-token-secret"}, {"messages", say("おかえり")}}});
		return std::pair<int, Json>{200, out};
	};
	Fixture f;
	f.targets = {target("mf", "ludiars", {"おてつだい"})};
	f.upstreams["mf"].answer = answer;
	f.reply_outcome = [] { return ApiOutcome{false, 500}; };
	deliver(f, events);
	f.secrets.channel_access_token.reset();
	deliver(f, events);
	f.secrets.channel_access_token = kAccessToken;
	deliver(f, events, "ludiars", std::string("d3Jvbmc="));
	LAPILLI_CHECK(!f.logged.empty());
	std::string text;
	for (const auto& line : f.logged) text += line + "\n";
	for (const auto& secret : {kChannelSecret, kAccessToken, kRelayTokens.at("mf"), std::string("ひみつの合言葉"), sign(body), std::string("d3Jvbmc="),
			std::string("reply-token-secret"), std::string("おかえり"), kGroup}) {
		LAPILLI_CHECK(text.find(secret) == std::string::npos);
	}
}

// ---- 受け口

LAPILLI_TEST("hub: 未登録・無効のチャネル・入れ子のパス・POST 以外は 404 で、転送しない") {
	Fixture f;
	f.targets = {target("mf"), target("mm", "other")};
	f.targets[0].enabled = false;
	for (const char* path : {"/hooks/line/ludiars", "/hooks/line/unknown", "/hooks/line/other/extra", "/hooks/line", "/hooks/line/ludiars/other/mf"}) {
		LAPILLI_CHECK_EQ(f.hub().handle(post(path, "{}")).response.status, 404);
	}
	Fixture g;
	for (const char* method : {"GET", "PUT", "DELETE"}) {
		auto request = post("/hooks/line/ludiars", "");
		request.method = method;
		LAPILLI_CHECK_EQ(g.hub().handle(request).response.status, 404);
	}
	LAPILLI_CHECK(f.received("mf").empty() && g.received("mf").empty());
	LAPILLI_CHECK(is_line_hook_path("/hooks/line") && is_line_hook_path("/hooks/line/x"));
	LAPILLI_CHECK(!is_line_hook_path("/hooks/other") && !is_line_hook_path("/hooks/lines"));
}

LAPILLI_TEST("hub: 本文が 1 MB を超えたら 413 で、転送しない") {
	Fixture f;
	const auto res = f.hub().handle(post("/hooks/line/ludiars", std::string(kMaxWebhookBodyBytes + 1, ' '))).response;
	LAPILLI_CHECK_EQ(res.status, 413);
	LAPILLI_CHECK(f.received("mf").empty());
}

// ---- push の口

namespace {

ServerResponse push(Fixture& f, const std::string& body = R"({"requestId":"req-1","messages":[{"text":"おてつだいが 1 つ終わりました"}]})",
	const std::string& path = "/hooks/line/ludiars/push/mf", std::optional<std::string> token = kPushToken) {
	lapilli::http::Headers headers = {{"cf-ray", "8f00000000000000-NRT"}, {"content-type", "application/json"}};
	if (token) headers.emplace_back("authorization", "Bearer " + *token);
	return f.hub().handle(post(path, body, std::move(headers))).response;
}

void setup_push(Fixture& f) {
	f.targets = {target("mf"), target("mm")};
	f.links.link("ludiars", kGroup, "mf", 1);
	f.links.link("ludiars", kUser, "mf", 1);
}

} // namespace

LAPILLI_TEST("push: ふだんの相手にしているトーク全部へ、トークごとの Retry-Key で送る") {
	Fixture f;
	setup_push(f);
	f.links.link("ludiars", "C-mm-only", "mm", 1);
	f.links.link("ludiars", kGroup, "mm", 1);
	const auto res = push(f);
	LAPILLI_CHECK_EQ(res.status, 200);
	LAPILLI_CHECK(body_of(res) == obj(R"({"sent":2,"failed":0})"));
	LAPILLI_CHECK(header(res, "cache-control") == std::optional<std::string>("no-store"));
	std::vector<std::string> to;
	for (const auto& call : f.push_calls) {
		to.push_back(call.to);
		LAPILLI_CHECK_EQ(call.access_token, kAccessToken);
		LAPILLI_CHECK(call.texts == std::vector<std::string>{"おてつだいが 1 つ終わりました"});
		LAPILLI_CHECK_EQ(call.retry_key, derive_push_retry_key("ludiars", "mf", "req-1", call.to));
	}
	std::sort(to.begin(), to.end());
	LAPILLI_CHECK(to == (std::vector<std::string>{kGroup, kUser}));
}

LAPILLI_TEST("push: 送り先が無ければ sent 0、LINE の 429 は failed に数えてログは status と件数だけ") {
	Fixture f;
	setup_push(f);
	const auto none = push(f, R"({"requestId":"req-1","messages":[{"text":"a"}]})", "/hooks/line/ludiars/push/mm");
	LAPILLI_CHECK_EQ(none.status, 200);
	LAPILLI_CHECK(body_of(none) == obj(R"({"sent":0,"failed":0})"));
	LAPILLI_CHECK(f.push_calls.empty());
	Fixture g;
	setup_push(g);
	g.push_outcome = [](const PushRequest& request) { return request.to == kGroup ? ApiOutcome{false, 429} : ApiOutcome{true, std::nullopt}; };
	LAPILLI_CHECK(body_of(push(g)) == obj(R"({"sent":1,"failed":1})"));
	LAPILLI_CHECK_EQ(g.push_calls.size(), std::size_t{2});
	std::string text;
	for (const auto& line : g.logged) text += line + "\n";
	LAPILLI_CHECK(text.find("429") != std::string::npos);
	for (const auto& secret : {kGroup, kUser, kPushToken, kAccessToken, std::string("おてつだい"), std::string("req-1")}) {
		LAPILLI_CHECK(text.find(secret) == std::string::npos);
	}
}

LAPILLI_TEST("push: 同じ requestId は送らずに前回の結果を返し、1 分 10 件を超えると 429") {
	Fixture f;
	setup_push(f);
	LAPILLI_CHECK(body_of(push(f)) == obj(R"({"sent":2,"failed":0})"));
	const auto again = push(f);
	LAPILLI_CHECK_EQ(again.status, 200);
	LAPILLI_CHECK(body_of(again) == obj(R"({"sent":2,"failed":0})"));
	LAPILLI_CHECK_EQ(f.push_calls.size(), std::size_t{2});
	push(f, R"({"requestId":"req-2","messages":[{"text":"つぎ"}]})");
	LAPILLI_CHECK_EQ(f.push_calls.size(), std::size_t{4});
	Fixture g;
	setup_push(g);
	for (std::size_t i = 0; i < kPushRateLimit; ++i) {
		LAPILLI_CHECK_EQ(push(g, R"({"requestId":"req-)" + std::to_string(i) + R"(","messages":[{"text":"a"}]})").status, 200);
	}
	const auto over = push(g, R"({"requestId":"req-over","messages":[{"text":"a"}]})");
	LAPILLI_CHECK_EQ(over.status, 429);
	LAPILLI_CHECK(body_of(over) == obj(R"({"error":"rate_limited"})"));
	LAPILLI_CHECK_EQ(g.push_calls.size(), kPushRateLimit * 2);
}

LAPILLI_TEST("push: 未登録・無効・別チャネルのサービスと GET は 404") {
	Fixture f;
	setup_push(f);
	f.targets = {target("mf"), target("mm"), target("other", "other")};
	f.targets[1].enabled = false;
	for (const char* path : {"/hooks/line/ludiars/push/none", "/hooks/line/ludiars/push/mm", "/hooks/line/ludiars/push/other"}) {
		LAPILLI_CHECK_EQ(push(f, "{}", path).status, 404);
	}
	auto request = post("/hooks/line/ludiars/push/mf", "");
	request.method = "GET";
	LAPILLI_CHECK_EQ(f.hub().handle(request).response.status, 404);
	LAPILLI_CHECK(f.push_calls.empty());
}

LAPILLI_TEST("push: トークン未発行は 503、不一致・欠落は 401、無効は 403、形違い 400・大きすぎ 413、アクセストークン未設定 503") {
	Fixture f;
	setup_push(f);
	f.push_hash.reset();
	const auto unissued = push(f);
	LAPILLI_CHECK_EQ(unissued.status, 503);
	LAPILLI_CHECK(body_of(unissued) == obj(R"({"error":"push_token_not_configured"})"));
	Fixture g;
	setup_push(g);
	LAPILLI_CHECK_EQ(push(g, R"({"requestId":"req-1","messages":[{"text":"a"}]})", "/hooks/line/ludiars/push/mf", std::string("wrong-token")).status, 401);
	LAPILLI_CHECK_EQ(push(g, R"({"requestId":"req-1","messages":[{"text":"a"}]})", "/hooks/line/ludiars/push/mf", std::nullopt).status, 401);
	g.push_enabled = false;
	const auto disabled = push(g);
	LAPILLI_CHECK_EQ(disabled.status, 403);
	LAPILLI_CHECK(body_of(disabled) == obj(R"({"error":"push_disabled"})"));
	g.push_enabled = true;
	LAPILLI_CHECK_EQ(push(g, "{not json").status, 400);
	LAPILLI_CHECK_EQ(push(g, R"({"requestId":"req-1","messages":[]})").status, 400);
	LAPILLI_CHECK_EQ(push(g, std::string(70 * 1024, 'x')).status, 413);
	g.secrets.channel_access_token.reset();
	const auto unconfigured = push(g);
	LAPILLI_CHECK_EQ(unconfigured.status, 503);
	LAPILLI_CHECK(body_of(unconfigured) == obj(R"({"error":"line_channel_not_configured"})"));
	LAPILLI_CHECK(f.push_calls.empty() && g.push_calls.empty());
}

// ---- 管理の口

namespace {

const std::vector<std::string> kAdminEntries = {
	R"({"name":"mf","url":"http://192.0.2.10:8080/integrations/line/webhook","enabled":true,"channel":"ludiars","keywords":["おてつだい"]})",
	R"({"name":"mm","url":"http://192.0.2.11/hook","enabled":false,"channel":"ludiars"})",
};

struct Admin {
	MemorySettings store;
	MemoryTalkLinkStore links;
	std::optional<std::string> setting = lapilli::json::stringify(Json(kAdminEntries));
	http::LineWebhookAdminDeps deps() {
		http::LineWebhookAdminDeps d;
		d.settings = &store;
		d.talk_links = &links;
		d.targets = [this] { return read_targets(setting); };
		d.read_targets_setting = [this] { return setting; };
		d.write_targets_setting = [this](const std::vector<std::string>& entries) { setting = lapilli::json::stringify(Json(entries)); };
		return d;
	}
	ServerResponse call(const std::string& method, const std::string& path, std::string body = {},
		web_sso::AdminActor actor = web_sso::AdminActor::Allowed, std::string remote = "127.0.0.1") {
		ServerRequest r = post("/v1/admin/line-webhook" + path, std::move(body));
		r.method = method;
		r.remote_address = std::move(remote);
		http::RequestContext context;
		context.admin_actor = actor;
		const auto response = http::handle_line_webhook_admin(deps(), r, context);
		return response ? *response : ServerResponse::text(599, "not handled");
	}
};

} // namespace

LAPILLI_TEST("admin: チャネルの一覧は経路・サービス・設定済みかどうかだけを返し、保存した値を読み返さない") {
	Admin a;
	const auto res = a.call("PUT", "/channels/ludiars/secrets/channel_secret", R"({"value":" s-example "})");
	LAPILLI_CHECK_EQ(res.status, 200);
	LAPILLI_CHECK(res.body.find("s-example") == std::string::npos);
	LAPILLI_CHECK(body_of(res) == obj(R"({"ok":true,"channel_secret_set":true,"channel_access_token_set":false})"));
	LAPILLI_CHECK_EQ(a.store.rows.at("line_webhook.channel.ludiars.channel_secret"), std::string("s-example"));
	const auto listed = a.call("GET", "/channels");
	LAPILLI_CHECK(listed.body.find("s-example") == std::string::npos);
	LAPILLI_CHECK(body_of(listed) == obj(R"({"channels":[{"name":"ludiars","webhook_path":"/hooks/line/ludiars","services":["mf","mm"],
		"channel_secret_set":true,"channel_access_token_set":false}]})"));
	LAPILLI_CHECK_EQ(a.call("DELETE", "/channels/ludiars/secrets/channel_secret").status, 200);
	LAPILLI_CHECK(a.store.rows.empty());
}

LAPILLI_TEST("admin: 中継トークンを入力・消去でき、一覧は呼びかけの言葉と設定済みかどうかを返す") {
	Admin a;
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/mf/relay-token", R"({"value":"t-example"})").status, 200);
	LAPILLI_CHECK_EQ(a.store.rows.at("line_webhook.service.mf.relay_token"), std::string("t-example"));
	const auto listed = a.call("GET", "/services");
	LAPILLI_CHECK(listed.body.find("t-example") == std::string::npos);
	LAPILLI_CHECK(body_of(listed) == obj(R"({"services":[
		{"name":"mf","channel":"ludiars","enabled":true,"keywords":["おてつだい"],"relay_token_set":true,"push_token_set":false,"push_enabled":false},
		{"name":"mm","channel":"ludiars","enabled":false,"keywords":[],"relay_token_set":false,"push_token_set":false,"push_enabled":false}]})"));
	LAPILLI_CHECK(body_of(a.call("DELETE", "/services/mf/relay-token")) == obj(R"({"ok":true,"relay_token_set":false})"));
	LAPILLI_CHECK(a.store.rows.empty());
}

LAPILLI_TEST("admin: 呼びかけの言葉はそのサービスの行の keywords だけを書き換え、設定が読めなければ 409") {
	Admin a;
	const auto res = a.call("PUT", "/services/mm/keywords", R"({"keywords":[" メモリア ","きろく"]})");
	LAPILLI_CHECK(body_of(res) == obj(R"({"ok":true,"keywords":["メモリア","きろく"]})"));
	const auto saved = lapilli::json::parse(*a.setting);
	LAPILLI_CHECK_EQ(saved[0].get<std::string>(), kAdminEntries[0]);
	auto expected = lapilli::json::parse(kAdminEntries[1]);
	expected["keywords"] = Json::array({"メモリア", "きろく"});
	LAPILLI_CHECK(lapilli::json::parse(saved[1].get<std::string>()) == expected);
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/mm/keywords", R"({"keywords":"メモリア"})").status, 400);
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/unknown/keywords", R"({"keywords":[]})").status, 404);
	//一覧には出るが設定の生値が壊れている (登録が読めない形)
	Admin b;
	const auto targets = read_targets(b.setting);
	b.setting = std::string("not json");
	auto deps = b.deps();
	deps.targets = [targets] { return targets; };
	ServerRequest r = post("/v1/admin/line-webhook/services/mf/keywords", R"({"keywords":[]})");
	r.method = "PUT";
	http::RequestContext context;
	context.admin_actor = web_sso::AdminActor::Allowed;
	const auto conflict = http::handle_line_webhook_admin(deps, r, context);
	LAPILLI_CHECK(conflict && conflict->status == 409);
	LAPILLI_CHECK(b.setting == std::optional<std::string>("not json"));
}

LAPILLI_TEST("admin: 紐付けはトーク ID の先頭 5 文字だけを返し、ふだんの相手の変更と解除ができる") {
	Admin a;
	const std::string group = "C0123456789abcdef0123456789abcdef";
	a.links.link("ludiars", group, "mf", 10);
	a.links.link("ludiars", group, "mm", 20);
	const auto listed = a.call("GET", "/links");
	LAPILLI_CHECK(listed.body.find(group) == std::string::npos);
	const auto links = body_of(listed)["links"];
	LAPILLI_CHECK_EQ(links.size(), std::size_t{2});
	const auto mm_id = links[1]["id"].get<std::int64_t>();
	auto first = links[0];
	first.erase("id");
	LAPILLI_CHECK(first == obj(R"({"channel":"ludiars","talk_kind":"group","talk_id_prefix":"C0123","service":"mf","is_default":true,"linked_at":10})"));
	LAPILLI_CHECK_EQ(a.call("PUT", "/links/" + std::to_string(mm_id) + "/default").status, 200);
	LAPILLI_CHECK(a.links.for_talk("ludiars", group) == (std::vector<TalkLink>{{"mf", false}, {"mm", true}}));
	LAPILLI_CHECK_EQ(a.call("DELETE", "/links/" + std::to_string(mm_id)).status, 200);
	LAPILLI_CHECK(a.links.for_talk("ludiars", group) == (std::vector<TalkLink>{{"mf", false}}));
	LAPILLI_CHECK_EQ(a.call("DELETE", "/links/" + std::to_string(mm_id)).status, 404);
	LAPILLI_CHECK_EQ(a.call("PUT", "/links/abc/default").status, 404);
}

LAPILLI_TEST("admin: 未登録のチャネル / サービス・未知の項目・空の値は拒否して保存しない") {
	Admin a;
	LAPILLI_CHECK_EQ(a.call("PUT", "/channels/unknown/secrets/channel_secret", R"({"value":"x"})").status, 404);
	LAPILLI_CHECK_EQ(a.call("PUT", "/channels/ludiars/secrets/relay_token", R"({"value":"x"})").status, 404);
	const auto blank = a.call("PUT", "/channels/ludiars/secrets/channel_secret", R"({"value":"  "})");
	LAPILLI_CHECK_EQ(blank.status, 400);
	LAPILLI_CHECK(body_of(blank) == obj(R"({"error":"invalid_value","detail":"1〜4096 文字で入力します"})"));
	LAPILLI_CHECK_EQ(a.call("PUT", "/channels/ludiars/secrets/channel_secret", R"({"value":42})").status, 400);
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/unknown/relay-token", R"({"value":"x"})").status, 404);
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/mf/relay-token", R"({"value":")" + std::string(4097, 'x') + R"("})").status, 400);
	LAPILLI_CHECK(a.store.rows.empty());
}

LAPILLI_TEST("admin: push トークンの発行は平文を一度だけ返し、pushEnabled の切り替えと消去ができる") {
	Admin a;
	LAPILLI_CHECK(body_of(a.call("GET", "/services"))["services"][0]["push_token_set"] == Json(false));
	const auto issued = a.call("POST", "/services/mf/push-token");
	LAPILLI_CHECK_EQ(issued.status, 200);
	LAPILLI_CHECK(header(issued, "cache-control") == std::optional<std::string>("no-store"));
	const auto token = body_of(issued)["push_token"].get<std::string>();
	LAPILLI_CHECK(read_push_token_hash(a.store, "mf") == std::optional<std::string>(hash_push_token(token)));
	for (const auto& [key, value] : a.store.rows) LAPILLI_CHECK(value != token);
	const auto listed = a.call("GET", "/services");
	LAPILLI_CHECK(listed.body.find(token) == std::string::npos);
	LAPILLI_CHECK(body_of(listed)["services"][0]["push_token_set"] == Json(true));
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/mf/push-enabled", R"({"enabled":true})").status, 200);
	LAPILLI_CHECK(read_push_enabled(a.store, "mf"));
	const auto bad = a.call("PUT", "/services/mf/push-enabled", R"({"enabled":"yes"})");
	LAPILLI_CHECK_EQ(bad.status, 400);
	LAPILLI_CHECK(body_of(bad) == obj(R"({"error":"invalid_value","detail":"enabled は true / false で送ります"})"));
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/mf/push-enabled", R"({"enabled":false})").status, 200);
	LAPILLI_CHECK(!read_push_enabled(a.store, "mf"));
	LAPILLI_CHECK_EQ(a.call("DELETE", "/services/mf/push-token").status, 200);
	LAPILLI_CHECK(!read_push_token_hash(a.store, "mf").has_value());
	LAPILLI_CHECK_EQ(a.call("POST", "/services/none/push-token").status, 404);
	LAPILLI_CHECK_EQ(a.call("PUT", "/services/none/push-enabled", "{}").status, 404);
}

LAPILLI_TEST("admin: 書くのは管理トークンが一致したときだけ、読むのは管理者か公開側でない loopback だけ。未設定なら 503") {
	Admin a;
	LAPILLI_CHECK_EQ(a.call("POST", "/services/mf/push-token", "", web_sso::AdminActor::Missing).status, 401);
	LAPILLI_CHECK_EQ(a.call("POST", "/services/mf/push-token", "", web_sso::AdminActor::NotConfigured).status / 100, 4);
	LAPILLI_CHECK(a.store.rows.empty());
	LAPILLI_CHECK_EQ(a.call("GET", "/services", "", web_sso::AdminActor::Missing, "198.51.100.7").status, 403);
	LAPILLI_CHECK_EQ(a.call("GET", "/services", "", web_sso::AdminActor::Missing, "127.0.0.1").status, 200);
	http::LineWebhookAdminDeps empty;
	ServerRequest r = post("/v1/admin/line-webhook/services", "");
	r.method = "GET";
	const auto unavailable = http::handle_line_webhook_admin(empty, r, http::RequestContext{});
	LAPILLI_CHECK(unavailable && unavailable->status == 503);
	ServerRequest other = post("/v1/admin/other", "");
	LAPILLI_CHECK(!http::handle_line_webhook_admin(empty, other, http::RequestContext{}).has_value());
}

// ---- 保存 (TS 版と同じ表・同じ鍵)

LAPILLI_TEST("talk links: 初めてつながったサービスがふだんの相手になり、変更・解除・消去を反映する (SQLite とメモリ)") {
	SqliteTalkLinkStore sqlite(memory_db());
	MemoryTalkLinkStore memory;
	for (TalkLinkStore* store : std::vector<TalkLinkStore*>{&sqlite, &memory}) {
		const std::string other = "C0000000000000000000000000000000b";
		store->link("ludiars", kGroup, "mf", 1);
		store->link("ludiars", kGroup, "mm", 2);
		store->link("ludiars", kGroup, "mf", 3);
		store->link("ludiars", other, "mf", 4);
		LAPILLI_CHECK(store->for_talk("ludiars", kGroup) == (std::vector<TalkLink>{{"mf", true}, {"mm", false}}));
		LAPILLI_CHECK(store->for_talk("other", kGroup).empty());
		const auto rows = store->list();
		const auto mm = std::find_if(rows.begin(), rows.end(), [](const TalkLinkRow& row) { return row.talk_id == kGroup && row.service == "mm"; });
		LAPILLI_CHECK(mm != rows.end() && mm->linked_at == 2);
		LAPILLI_CHECK(store->set_default(mm->id));
		LAPILLI_CHECK(store->for_talk("ludiars", kGroup) == (std::vector<TalkLink>{{"mf", false}, {"mm", true}}));
		LAPILLI_CHECK(store->for_talk("ludiars", other) == (std::vector<TalkLink>{{"mf", true}}));
		LAPILLI_CHECK(!store->set_default(9999));
		store->unlink("ludiars", kGroup, "mm");
		LAPILLI_CHECK(store->for_talk("ludiars", kGroup) == (std::vector<TalkLink>{{"mf", false}}));
		const auto other_row = store->list().back();
		LAPILLI_CHECK(store->remove(other_row.id));
		LAPILLI_CHECK(!store->remove(other_row.id));
		store->clear_talk("ludiars", kGroup);
		LAPILLI_CHECK(store->list().empty());
	}
}

LAPILLI_TEST("talk links: TS 版が作った表をそのまま使い、列が違えば断る") {
	auto db = memory_db();
	db.exec(R"(CREATE TABLE line_talk_links (
		id INTEGER PRIMARY KEY AUTOINCREMENT, channel TEXT NOT NULL, talk_id TEXT NOT NULL, service TEXT NOT NULL,
		is_default INTEGER NOT NULL DEFAULT 0 CHECK (is_default IN (0, 1)), linked_at INTEGER NOT NULL, UNIQUE(channel, talk_id, service));
		INSERT INTO line_talk_links (channel, talk_id, service, is_default, linked_at) VALUES ('ludiars', 'C1', 'mf', 1, 5);)");
	SqliteTalkLinkStore store(std::move(db));
	LAPILLI_CHECK(store.for_talk("ludiars", "C1") == (std::vector<TalkLink>{{"mf", true}}));
	auto broken = memory_db();
	broken.exec("CREATE TABLE line_talk_links (id INTEGER PRIMARY KEY, channel TEXT)");
	bool threw = false;
	try {
		SqliteTalkLinkStore bad(std::move(broken));
	} catch (const TalkLinksSchemaError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}

LAPILLI_TEST("settings: schema_meta に secret-box で暗号化して書き、TS 版が暗号化した値と平文の値を読む") {
	auto db = memory_db();
	db.exec("CREATE TABLE schema_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
	//node の aes-256-gcm で作った値 (tests/secret_box_test.cpp と同じ)
	db.exec("INSERT INTO schema_meta (key, value) VALUES ('line_webhook.service.mf.relay_token', "
		"'enc:v1:AQEBAQEBAQEBAQEB:i6wcwnvt6igwcobZQv/7PA==:zR/qSPRAUJW+yHL817w='), ('services.line_webhook_targets', '[]'), "
		"('line_webhook.service.mm.relay_token', 'enc:v1:AAAA:AAAA:AAAA')");
	SchemaMetaSettings settings(std::move(db), shared::SecretBox(std::string(32, '\x09')));
	LAPILLI_CHECK(read_relay_token(settings, "mf") == std::optional<std::string>("tok-秘密-123"));
	LAPILLI_CHECK(settings.get("services.line_webhook_targets") == std::optional<std::string>("[]"));
	//復号できない値は未設定
	LAPILLI_CHECK(!read_relay_token(settings, "mm").has_value());
	settings.set("line_webhook.channel.ludiars.channel_secret", "s-example");
	LAPILLI_CHECK(read_channel_secrets(settings, "ludiars").channel_secret == std::optional<std::string>("s-example"));
	settings.remove("line_webhook.channel.ludiars.channel_secret");
	LAPILLI_CHECK(!read_channel_secrets(settings, "ludiars").channel_secret.has_value());
}

LAPILLI_TEST("settings: 書いた値は暗号化されている (平文は表に残らない)") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	const auto path = std::filesystem::temp_directory_path() / ("cc-line-" + lapilli::crypto::random_hex(6) + ".db");
	{
		SchemaMetaSettings settings(lapilli::sqlite::Database::open(path.string(), options), shared::SecretBox(std::string(32, '\x09')));
		settings.set("line_webhook.service.mf.relay_token", "t-example");
	}
	{
		auto db = lapilli::sqlite::Database::open(path.string(), options);
		auto stmt = db.prepare("SELECT value FROM schema_meta WHERE key = 'line_webhook.service.mf.relay_token'");
		const auto stored = stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); }).value_or("");
		LAPILLI_CHECK(stored.rfind("enc:v1:", 0) == 0);
		LAPILLI_CHECK(stored.find("t-example") == std::string::npos);
	}
	std::filesystem::remove(path);
}

// ---- 起動の形

LAPILLI_TEST("runtime: CONCORDIA_LINE_WEBHOOK=1 のときだけ立て、API の場所は https か 127.0.0.1 だけ") {
	std::map<std::string, std::string> env;
	const EnvLookup lookup = [&env](const char* name) -> std::optional<std::string> {
		const auto it = env.find(name);
		return it == env.end() ? std::nullopt : std::optional<std::string>(it->second);
	};
	LAPILLI_CHECK(!read_line_webhook_env(lookup).has_value());
	env["CONCORDIA_LINE_WEBHOOK"] = "0";
	LAPILLI_CHECK(!read_line_webhook_env(lookup).has_value());
	env["CONCORDIA_LINE_WEBHOOK"] = "1";
	LAPILLI_CHECK_EQ(read_line_webhook_env(lookup)->api_base, std::string("https://api.line.me"));
	env["CONCORDIA_LINE_API_BASE"] = "http://127.0.0.1:12985/";
	LAPILLI_CHECK_EQ(read_line_webhook_env(lookup)->api_base, std::string("http://127.0.0.1:12985"));
	env["CONCORDIA_LINE_API_BASE"] = "http://api.line.me";
	bool threw = false;
	try {
		read_line_webhook_env(lookup);
	} catch (const LineConfigError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	//DB と鍵が無ければ立てない
	env.erase("CONCORDIA_LINE_API_BASE");
	threw = false;
	try {
		create_runtime(lookup, [](const std::string&) {}, "/nonexistent/concordia.secret.key");
	} catch (const LineConfigError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	env["CONCORDIA_DB_PATH"] = ":memory:";
	threw = false;
	try {
		create_runtime(lookup, [](const std::string&) {}, "/nonexistent/concordia.secret.key");
	} catch (const LineConfigError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}

LAPILLI_TEST("runtime: /hooks/line/... は作業の列で受け口が答え、それ以外は次の口へ渡す") {
	auto settings = std::make_unique<MemorySettings>();
	settings->rows[std::string(kTargetsSettingKey)] = lapilli::json::stringify(Json::array({kAdminEntries[0]}));
	Runtime runtime(std::move(settings), std::make_unique<MemoryTalkLinkStore>(), LineWebhookEnv{}, [](const std::string&) {});
	LAPILLI_CHECK_EQ(runtime.targets().size(), std::size_t{1});
	lapilli::http::ServerOptions options;
	options.threads = 1;
	lapilli::http::Server server(options, concordia::http::lapilli_handler(runtime.wrap(
		[](ServerRequest&&, concordia::http::Responder responder) { responder(ServerResponse::text(418, "next")); })));
	const auto port = server.listen();
	server.start();
	const auto call = [port](const std::string& path) {
		lapilli::http::ClientRequest request;
		request.method = "POST";
		request.url = "http://127.0.0.1:" + std::to_string(port) + path;
		request.body = "{}";
		request.timeout = std::chrono::milliseconds(5000);
		return lapilli::http::try_fetch(request);
	};
	const auto unsigned_hook = call("/hooks/line/ludiars");
	//チャネルシークレット未設定 (受け口が答えた)
	LAPILLI_CHECK(unsigned_hook && unsigned_hook->status == 503);
	LAPILLI_CHECK(unsigned_hook && unsigned_hook->header("cache-control") == std::optional<std::string>("no-store"));
	const auto unknown = call("/hooks/line/unknown");
	LAPILLI_CHECK(unknown && unknown->status == 404);
	const auto other = call("/hooks/other");
	LAPILLI_CHECK(other && other->status == 418);
	server.stop();
	server.wait();
	runtime.stop();
}

// ---- 転送の HTTP

LAPILLI_TEST("relay: 指定した Host を送り、応答本文を読む。期限を過ぎたら timeout") {
	std::promise<void> release;
	std::shared_future<void> released = release.get_future().share();
	lapilli::http::ServerOptions options;
	options.threads = 2;
	lapilli::http::Server upstream(options, [released](ServerRequest&& request, lapilli::http::Responder responder) {
		if (request.path == "/slow") {
			std::thread([released, responder] {
				released.wait_for(std::chrono::seconds(3));
				responder.send(ServerResponse::text(200, "late"));
			}).detach();
			return;
		}
		responder.send(ServerResponse::text(200, request.header("host").value_or("")));
	});
	const auto port = upstream.listen();
	upstream.start();
	const std::string base = "http://127.0.0.1:" + std::to_string(port);
	RelayInput input;
	input.url = base + "/hook";
	input.headers = {{"host", "mf-hook.example.test"}};
	input.body = "{}";
	const auto outcome = relay_http(input);
	LAPILLI_CHECK(outcome.responded);
	LAPILLI_CHECK_EQ(outcome.status, 200);
	LAPILLI_CHECK_EQ(outcome.body, std::string("mf-hook.example.test"));
	RelayInput slow;
	slow.url = base + "/slow";
	slow.body = "{}";
	slow.timeout = std::chrono::milliseconds(200);
	const auto timed_out = relay_http(slow);
	LAPILLI_CHECK(!timed_out.responded);
	LAPILLI_CHECK_EQ(timed_out.reason, std::string("timeout"));
	RelayInput refused;
	refused.url = "http://127.0.0.1:1/hook";
	refused.body = "{}";
	const auto unreachable = relay_http(refused);
	LAPILLI_CHECK(!unreachable.responded);
	release.set_value();
	upstream.stop();
	upstream.wait();
}
