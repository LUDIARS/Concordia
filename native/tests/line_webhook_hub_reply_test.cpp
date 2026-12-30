// Domain: line-webhook-relay
// LINE の webhook の hub: 返信・合流・失敗・秘密の扱い・断り方 (line_webhook_hub の続き)
#include "line_webhook_hub_kit.hpp"

using namespace concordia::test::line_hub_kit;
using namespace concordia;
using namespace concordia::line_webhook;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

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
