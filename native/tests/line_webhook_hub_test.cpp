// Domain: line-webhook-relay
// P6c: LINE の中継の受け口・push の口・管理の口・保存 (TS 版 src/line-webhook/route.test.ts・push-route.test.ts・
// hub.test.ts (管理 API)・talk-links.test.ts・relay.test.ts の場合を写す)
#include "line_webhook_hub_kit.hpp"

using namespace concordia::test::line_hub_kit;
using namespace concordia;
using namespace concordia::line_webhook;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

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
