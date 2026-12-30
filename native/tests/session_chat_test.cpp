// Domain: nexus-intake
// 動いているセッションとの会話の中継と口 (計画の決定 83、nexus-cc-intake.md 第 9 章)。偽の時計と偽の送り先で見る。
#include "app/session_chat_runtime.hpp"
#include "http/session_chat_routes.hpp"
#include "nexus/session_chat.hpp"
#include "session_chat_support.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <atomic>
#include <thread>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Bench {
	std::int64_t clock = 1000;	//中継の時計 (進むだけ)
	std::int64_t wall = 1'798'765'432'000;
	bool reachable = true;
	int ids = 0;
	std::vector<std::pair<std::string, Json>> sent;
	std::vector<std::string> logs;
	nexus::ObservationStore observations;
	nexus::SessionChatRelay relay;
	http::SessionChatRouteDeps deps;

	explicit Bench(nexus::SessionChatLimits limits = {})
		: relay({[this](const std::string& site, const federation::Frame& frame) {
					if (!reachable) return false;
					sent.emplace_back(site, Json::parse(federation::serialize_frame(frame)));
					return true;
				},
				[this] { return clock; }, [this] { return "n" + std::to_string(++ids); }, [this](const std::string& line) { logs.push_back(line); }},
			  limits) {
		deps.relay = &relay;
		deps.observations = &observations;
		deps.owners = {{"site-a", "user-a"}, {"site-b", "user-b"}};
		deps.now_ms = [this] { return wall; };
		observations.apply("site-a", observed({{"run-1", "active"}, {"run/2", "waiting"}, {"run-old", "ended"}}), wall);
		observations.apply("site-b", observed({{"run-b", "active"}}), wall);
		observations.apply("site-c", observed({{"run-c", "active"}}), wall);
		relay.site_connected("site-a");
	}
	Answer call(const lapilli::http::ServerRequest& request, const http::RequestContext& context = InboundSites::user("user-a")) {
		return answer_of(http::handle_session_chat(deps, request, context));
	}
	Answer get(const std::string& target, const http::RequestContext& context = InboundSites::user("user-a")) { return call(InboundSites::request("GET", target), context); }
	Answer read(const std::string& after = {}) { return get("/v1/chat/sessions/site-a/run-1" + (after.empty() ? "" : "?after=" + after)); }
	Answer post(const std::string& tail, const Json& body, const http::RequestContext& context = InboundSites::user("user-a")) {
		return call(web_post("/v1/chat/sessions/site-a/run-1/" + tail, body), context);
	}
	void receive(const std::string& site, const Json& frame) {
		const auto parsed = federation::parse_frame(frame.dump());
		if (!parsed.frame) throw std::runtime_error("bad test frame: " + parsed.detail);
		relay.receive(site, *parsed.frame);
	}
	int count(const std::string& type) const {
		int n = 0;
		for (const auto& [site, frame] : sent) n += frame.at("type") == Json(type) ? 1 : 0;
		return n;
	}
	const Json& last() const { return sent.back().second; }
};

std::string text(const Json& value) { return value.get<std::string>(); }

Json texts(const Answer& answer) {
	Json out = Json::array();
	for (const auto& message : answer.body.at("messages")) out.push_back(message.at("text"));
	return out;
}

} // namespace

LAPILLI_TEST("口: 旗が切なら 503。拠点の持ち主本人のほかは、誰も使えない") {
	http::SessionChatRouteDeps off;
	const auto off_answer = answer_of(http::handle_session_chat(off, InboundSites::request("GET", "/v1/chat/sessions"), InboundSites::user("user-a")));
	LAPILLI_CHECK_EQ(off_answer.status, 503);
	LAPILLI_CHECK_EQ(off_answer.error(), std::string("session_chat_disabled"));
	LAPILLI_CHECK(!http::handle_session_chat(off, InboundSites::request("GET", "/v1/chat"), {}));
	LAPILLI_CHECK(!http::handle_session_chat(off, InboundSites::request("GET", "/v1/chat/sessionsx"), {}));

	Bench t;
	http::RequestContext client = InboundSites::user("user-a");
	client.client = "client-1";
	//管理トークン・手元の loopback・クライアントの鍵・持ち主でない人
	for (const auto& context : {InboundSites::admin(), http::RequestContext{}, client, InboundSites::user("user-x"), InboundSites::user("")}) {
		for (const char* target : {"/v1/chat/sessions", "/v1/chat/sessions/site-a/run-1", "/v1/chat/requests/cs-1"}) {
			const auto answer = t.get(target, context);
			LAPILLI_CHECK_EQ(answer.status, 403);
			LAPILLI_CHECK_EQ(answer.error(), std::string("owner_only"));
		}
		LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "cs-1"}, {"text", "x"}}, context).status, 403);
	}
	//ほかの人の走行は、有っても無くても同じ 404 (管理者の役を持つ持ち主でも)
	auto boss = InboundSites::user("user-b");
	boss.viewer.is_admin = true;
	boss.admin_actor = web_sso::AdminActor::Allowed;
	const auto theirs = t.get("/v1/chat/sessions/site-a/run-1", boss);
	const auto none = t.get("/v1/chat/sessions/site-a/no-such", boss);
	LAPILLI_CHECK(theirs.status == 404 && none.status == 404 && theirs.body == none.body);
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "cs-1"}, {"text", "x"}}, boss).status, 404);
	const auto list = t.get("/v1/chat/sessions", boss);
	LAPILLI_CHECK(list.body.at("items").size() == 1 && list.body.at("items")[0].at("site_id") == Json("site-b"));
	LAPILLI_CHECK_EQ(t.sent.size(), std::size_t{0});
}

LAPILLI_TEST("口: 走行の一覧は、自分の終わっていない物だけ") {
	Bench t;
	t.deps.titles = [] { return std::map<std::pair<std::string, std::string>, std::string>{{{"site-a", "run-1"}, "受け口のテストを足す"}}; };
	auto list = t.get("/v1/chat/sessions");
	LAPILLI_CHECK_EQ(list.status, 200);
	LAPILLI_CHECK_EQ(list.body.at("items").dump(),
		std::string(R"([{"site_id":"site-a","run_id":"run-1","title":"受け口のテストを足す","project":"Concordia","provider":"claude","state":"active","connected":true,"observed_at":"2026-12-24T00:00:00.000Z","assistant":false},)")
			+ R"({"site_id":"site-a","run_id":"run/2","title":null,"project":"Concordia","provider":"claude","state":"waiting","connected":true,"observed_at":"2026-12-24T00:00:00.000Z","assistant":false}])");
	t.relay.site_disconnected("site-a");
	t.wall += nexus::kStaleAfterMs + 1;
	list = t.get("/v1/chat/sessions");
	LAPILLI_CHECK(list.body.at("items")[0].at("connected") == Json(false) && list.body.at("items")[0].at("state") == Json("unknown"));
}

LAPILLI_TEST("読む: 見始めると chat-watch を 1 度だけ出し、印の後に変わった文だけを順に返す") {
	Bench t;
	auto first = t.read();
	LAPILLI_CHECK_EQ(first.status, 200);
	LAPILLI_CHECK(first.body.at("status") == Json("connecting") && first.body.at("messages").empty() && first.body.at("closed_reason").is_null());
	LAPILLI_CHECK(first.body.at("reset") == Json(false) && first.body.at("state") == Json("active"));
	LAPILLI_CHECK_EQ(t.sent.size(), std::size_t{1});
	LAPILLI_CHECK(t.last().at("type") == Json("chat-watch") && t.last().at("user_id") == Json("user-a") && t.last().at("limit") == Json(100) && t.last().at("run_id") == Json("run-1"));
	t.receive("site-a", snapshot_frame("run-1", {chat_message("m1", 0, 1, "一"), chat_message("m2", 0, 2, "二")}, true, true));
	t.receive("site-a", snapshot_frame("run-1", {chat_message("m3", 0, 3, "三")}, false, false));
	auto second = t.read(text(first.body.at("cursor")));
	LAPILLI_CHECK(second.body.at("status") == Json("live") && second.body.at("truncated") == Json(true));
	LAPILLI_CHECK_EQ(texts(second).dump(), std::string(R"(["一","二","三"])"));
	LAPILLI_CHECK_EQ(second.body.at("messages")[0].dump(), chat_message("m1", 0, 1, "一").dump());
	//直した文は、順はそのままで戻ってくる。古い rev と同じ rev は捨てる
	t.receive("site-a", messages_frame("run-1", {chat_message("m4", 0, 4, "四"), chat_message("m2", 2, 2, "二・直した")}, "waiting"));
	t.receive("site-a", messages_frame("run-1", {chat_message("m2", 1, 2, "古い"), chat_message("m2", 2, 2, "同じ")}, "waiting"));
	auto third = t.read(text(second.body.at("cursor")));
	LAPILLI_CHECK_EQ(texts(third).dump(), std::string(R"(["二・直した","四"])"));
	LAPILLI_CHECK(third.body.at("state") == Json("waiting") && third.body.at("reset") == Json(false));
	LAPILLI_CHECK(t.read(text(third.body.at("cursor"))).body.at("messages").empty());
	//知らない印なら、全部を返す
	for (const char* cursor : {"nonsense", "n1.999", "x.1"}) {
		const auto all = t.read(cursor);
		LAPILLI_CHECK(all.body.at("reset") == Json(true) && all.body.at("messages").size() == 4);
	}
	LAPILLI_CHECK_EQ(t.count("chat-watch"), 1);
	//百分率の符号の付いた走行 ID
	LAPILLI_CHECK_EQ(t.get("/v1/chat/sessions/site-a/run%2F2").status, 200);
	LAPILLI_CHECK(t.last().at("run_id") == Json("run/2"));
}

LAPILLI_TEST("読む: 10 秒答えが無ければ unsupported、30 秒読まれなければ止めて文を捨てる") {
	Bench t;
	t.read();
	t.clock += 9'999;
	t.relay.tick();
	LAPILLI_CHECK(t.read().body.at("status") == Json("connecting"));
	t.clock += 1;
	LAPILLI_CHECK(t.read().body.at("status") == Json("unsupported"));
	//遅れて答えが来たら、会話に対応していると分かる
	t.receive("site-a", snapshot_frame("run-1", {chat_message("m1", 0, 1, "一")}));
	const auto live = t.read();
	LAPILLI_CHECK(live.body.at("status") == Json("live"));
	t.clock += 29'999;
	t.relay.tick();
	LAPILLI_CHECK(t.relay.watching("site-a", "run-1"));
	LAPILLI_CHECK_EQ(t.count("chat-unwatch"), 0);
	t.clock += 1;
	t.relay.tick();
	LAPILLI_CHECK(!t.relay.watching("site-a", "run-1"));
	LAPILLI_CHECK_EQ(t.last().dump(), std::string(R"({"v":1,"type":"chat-unwatch","run_id":"run-1"})"));
	//行き違いで届いた文は持たない。次に読めば、また始めから
	t.receive("site-a", messages_frame("run-1", {chat_message("m2", 0, 2, "二")}));
	const auto again = t.read(text(live.body.at("cursor")));
	LAPILLI_CHECK(again.body.at("status") == Json("connecting") && again.body.at("reset") == Json(true) && again.body.at("messages").empty());
	LAPILLI_CHECK_EQ(t.count("chat-watch"), 2);
}

LAPILLI_TEST("切断: つながり直したら chat-watch を送り直し、重なりを除いて続ける。間が抜けたら始めから見せる") {
	Bench t;
	t.read();
	t.receive("site-a", snapshot_frame("run-1", {chat_message("m1", 0, 1, "一"), chat_message("m2", 1, 2, "二")}));
	const auto before = t.read();
	t.relay.site_disconnected("site-a");
	LAPILLI_CHECK_EQ(t.read().error(), std::string("site_offline"));
	LAPILLI_CHECK_EQ(t.read().status, 503);
	LAPILLI_CHECK_EQ(t.count("chat-watch"), 1);
	t.clock += 20'000;
	t.relay.tick();
	t.read();	//切れていても、読みに来ている間は残す
	t.clock += 20'000;
	t.relay.site_connected("site-a");
	LAPILLI_CHECK_EQ(t.count("chat-watch"), 2);
	LAPILLI_CHECK(t.read().body.at("status") == Json("connecting"));
	t.receive("site-a", snapshot_frame("run-1", {chat_message("m1", 0, 1, "一"), chat_message("m2", 2, 2, "二の続き"), chat_message("m3", 0, 3, "三")}));
	auto after = t.read(text(before.body.at("cursor")));
	LAPILLI_CHECK(after.body.at("reset") == Json(false) && after.body.at("truncated") == Json(false));
	LAPILLI_CHECK_EQ(texts(after).dump(), std::string(R"(["二の続き","三"])"));
	//新しい接続への置き換え (切断の知らせ無し) でも送り直す
	t.relay.site_connected("site-a");
	LAPILLI_CHECK_EQ(t.count("chat-watch"), 3);
	t.receive("site-a", snapshot_frame("run-1", {chat_message("m90", 0, 90, "九十")}, false, true));
	after = t.read(text(after.body.at("cursor")));
	LAPILLI_CHECK(after.body.at("reset") == Json(true) && after.body.at("truncated") == Json(true));
	LAPILLI_CHECK_EQ(texts(after).dump(), std::string(R"(["九十"])"));
	//見始めていない走行は、切れている拠点では始めない
	t.relay.site_disconnected("site-a");
	LAPILLI_CHECK_EQ(t.get("/v1/chat/sessions/site-a/run%2F2").error(), std::string("site_offline"));
	LAPILLI_CHECK(!t.relay.watching("site-a", "run/2"));
	//失効した拠点の会話は捨てる
	t.relay.forget_site("site-a");
	LAPILLI_CHECK(!t.relay.watching("site-a", "run-1"));
}

LAPILLI_TEST("終わり: chat-closed で閉じる。終わったと知っている走行は見始めず、書けば 409") {
	Bench t;
	t.read();
	t.receive("site-a", snapshot_frame("run-1", {chat_message("m1", 0, 1, "一")}));
	t.receive("site-a", Json{{"type", "chat-closed"}, {"run_id", "run-1"}, {"reason", "ended"}});
	auto closed = t.read();
	LAPILLI_CHECK(closed.body.at("status") == Json("closed") && closed.body.at("closed_reason") == Json("ended") && closed.body.at("messages").size() == 1);
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "cs-1"}, {"text", "x"}}).error(), std::string("session_ended"));
	//観測の一覧から外れても、見ている間は閉じた会話を読める。つながり直しても見直さない
	t.observations.apply("site-a", observed({{"run-old", "ended"}}), t.wall);
	t.relay.site_connected("site-a");
	LAPILLI_CHECK_EQ(t.count("chat-watch"), 1);
	LAPILLI_CHECK(t.read().body.at("status") == Json("closed"));
	t.clock += 30'000;
	t.relay.tick();
	LAPILLI_CHECK_EQ(t.read().status, 404);
	LAPILLI_CHECK_EQ(t.count("chat-unwatch"), 0);
	const auto old = t.get("/v1/chat/sessions/site-a/run-old");
	LAPILLI_CHECK(old.status == 200 && old.body.at("status") == Json("closed") && old.body.at("closed_reason") == Json("ended"));
	const auto refused = t.call(web_post("/v1/chat/sessions/site-a/run-old/control", {{"request_id", "cc-1"}, {"action", "end"}}));
	LAPILLI_CHECK(refused.status == 409 && refused.error() == "session_ended");
	LAPILLI_CHECK_EQ(t.sent.size(), std::size_t{1});
}

LAPILLI_TEST("鍵の形: 文・道具の欄・選択肢を伏せる。長すぎる文は、調べてから切る") {
	Bench t;
	t.read();
	const std::string key = std::string("sk-") + "abcdefghijklmnop1234567890";
	auto tool = chat_message("m1", 0, 1, "使う値は " + key + " です", "tool");
	tool["tool"] = Json{{"name", key}, {"ok", nullptr}, {"summary", "export TOKEN=" + key}, {"error", key}};
	auto question = chat_message("m2", 0, 2, "どれを使いますか", "question");
	question["prompt"] = Json{{"id", "q-1"}, {"options", {"そのまま", key}}, {"multiple", false}, {"answered", false}};
	std::string kana;
	for (int i = 0; i < 16'000; ++i) kana += "あ";
	t.receive("site-a", snapshot_frame("run-1", {tool, question, chat_message("m3", 0, 3, kana + "いう"), chat_message("m4", 0, 4, std::string(15'990, 'x') + " " + key)}, true));
	auto big_tool = chat_message("m5", 0, 5, "", "tool");
	big_tool["tool"] = Json{{"name", std::string(80, 'n')}, {"ok", true}, {"summary", std::string(300, 's')}, {"error", std::string(1200, 'e')}};
	t.receive("site-a", snapshot_frame("run-1", {big_tool}));
	const auto got = t.read();
	const auto& m = got.body.at("messages");
	const std::string hidden = "(鍵の形があるので隠しました)";
	LAPILLI_CHECK(got.body.dump().find("abcdefghijklmnop") == std::string::npos);
	LAPILLI_CHECK(m[0].at("text") == Json(hidden));
	LAPILLI_CHECK_EQ(m[0].at("tool").dump(), Json({{"name", hidden}, {"ok", nullptr}, {"summary", hidden}, {"error", hidden}}).dump());
	LAPILLI_CHECK_EQ(m[1].at("prompt").at("options").dump(), Json({"そのまま", hidden}).dump());
	LAPILLI_CHECK(m[2].at("text") == Json(kana + "…(省略)"));
	LAPILLI_CHECK(m[3].at("text") == Json(hidden));
	LAPILLI_CHECK_EQ(lapilli::text::js_length(text(m[4].at("tool").at("name"))), std::size_t{64 + 5});
	LAPILLI_CHECK_EQ(lapilli::text::js_length(text(m[4].at("tool").at("summary"))), std::size_t{200 + 5});
	LAPILLI_CHECK_EQ(lapilli::text::js_length(text(m[4].at("tool").at("error"))), std::size_t{1000 + 5});
	//送る側が印を付けて切った文は、もう 1 度は切らない
	LAPILLI_CHECK_EQ(nexus::sanitize_text(std::string(200, 'a') + "…(省略)", 200), std::string(200, 'a') + "…(省略)");
}

LAPILLI_TEST("送る: 同じ request_id は 1 度だけ。結果を自分だけが見られる") {
	Bench t;
	auto done = t.post("messages", {{"request_id", "cs-1"}, {"text", " テストも足して "}});
	LAPILLI_CHECK_EQ(done.status, 202);
	LAPILLI_CHECK_EQ(done.body.dump(), std::string(R"({"request_id":"cs-1","result":"pending"})"));
	LAPILLI_CHECK_EQ(t.last().dump(),
		std::string(R"({"v":1,"type":"chat-send","request_id":"cs-1","run_id":"run-1","user_id":"user-a","text":" テストも足して ","sent_at":1798765432000})"));
	t.wall += 500;
	const auto again = t.post("messages", {{"request_id", "cs-1"}, {"text", " テストも足して "}});
	LAPILLI_CHECK(again.status == 200 && again.body.at("result") == Json("pending"));
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "cs-1"}, {"text", "違う文"}}).error(), std::string("request_id_reused"));
	LAPILLI_CHECK_EQ(t.count("chat-send"), 1);
	t.receive("site-b", ack_frame("cs-1", "rejected", "busy"));	//ほかの拠点の答えは効かない
	LAPILLI_CHECK_EQ(t.get("/v1/chat/requests/cs-1").body.dump(), std::string(R"({"request_id":"cs-1","kind":"send","result":"pending","reason":null})"));
	t.receive("site-a", ack_frame("cs-1", "accepted"));
	t.receive("site-a", ack_frame("cs-1", "rejected", "busy"));	//決まった結果は変わらない
	LAPILLI_CHECK(t.get("/v1/chat/requests/cs-1").body.at("result") == Json("accepted"));
	LAPILLI_CHECK_EQ(t.get("/v1/chat/requests/cs-1", InboundSites::user("user-b")).status, 404);
	LAPILLI_CHECK_EQ(t.get("/v1/chat/requests/none").error(), std::string("not_found"));
	//答えと操作
	LAPILLI_CHECK_EQ(t.post("replies", {{"request_id", "cr-1"}, {"prompt_id", "q-1"}, {"choices", {1}}, {"text", nullptr}}).status, 202);
	LAPILLI_CHECK_EQ(t.last().at("choices").dump(), std::string("[1]"));
	LAPILLI_CHECK_EQ(t.post("replies", {{"request_id", "cr-2"}, {"prompt_id", "q-1"}, {"text", "自由な答え"}}).status, 202);
	LAPILLI_CHECK(t.last().at("choices").empty() && t.last().at("text") == Json("自由な答え"));
	LAPILLI_CHECK_EQ(t.post("control", {{"request_id", "cc-1"}, {"action", "interrupt"}}).status, 202);
	t.receive("site-a", ack_frame("cc-1", "rejected", "not_supported"));
	LAPILLI_CHECK_EQ(t.get("/v1/chat/requests/cc-1").body.dump(), std::string(R"({"request_id":"cc-1","kind":"control","result":"rejected","reason":"not_supported"})"));
	//10 分で忘れる
	t.clock += 599'999;
	LAPILLI_CHECK_EQ(t.get("/v1/chat/requests/cs-1").status, 200);
	t.clock += 1;
	LAPILLI_CHECK_EQ(t.get("/v1/chat/requests/cs-1").status, 404);
}

LAPILLI_TEST("送る: 切断と 30 秒の無応答は unknown。勝手には送り直さない") {
	Bench t;
	t.post("messages", {{"request_id", "cs-1"}, {"text", "x"}});
	t.relay.site_disconnected("site-a");
	auto lost = t.get("/v1/chat/requests/cs-1");
	LAPILLI_CHECK(lost.body.at("result") == Json("unknown") && lost.body.at("reason") == Json("disconnected"));
	//切れていても、出した物の二度目は今の結果
	LAPILLI_CHECK(t.post("messages", {{"request_id", "cs-1"}, {"text", "x"}}).body.at("result") == Json("unknown"));
	const auto offline = t.post("messages", {{"request_id", "cs-2"}, {"text", "x"}});
	LAPILLI_CHECK(offline.status == 503 && offline.error() == "site_offline");
	t.relay.site_connected("site-a");
	LAPILLI_CHECK_EQ(t.count("chat-send"), 1);
	//出せなかった物は、同じ番号でもう一度出せる
	t.reachable = false;
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "cs-3"}, {"text", "x"}}).error(), std::string("site_offline"));
	t.reachable = true;
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "cs-3"}, {"text", "x"}}).status, 202);
	t.clock += 29'999;
	LAPILLI_CHECK(t.get("/v1/chat/requests/cs-3").body.at("result") == Json("pending"));
	t.clock += 1;
	t.relay.tick();
	lost = t.get("/v1/chat/requests/cs-3");
	LAPILLI_CHECK(lost.body.at("result") == Json("unknown") && lost.body.at("reason") == Json("no_answer"));
	LAPILLI_CHECK_EQ(t.count("chat-send"), 2);
	t.receive("site-a", ack_frame("cs-3", "accepted"));	//遅れて届いた答えで直す
	LAPILLI_CHECK(t.get("/v1/chat/requests/cs-3").body.at("result") == Json("accepted"));
}

LAPILLI_TEST("書く口: 同じオリジンの JSON だけ。形の違う本文は 400 で、送った文は返さない") {
	Bench t;
	const Json body{{"request_id", "cs-1"}, {"text", "ひみつの話"}};
	const std::string target = "/v1/chat/sessions/site-a/run-1/messages";
	auto cross = web_post(target, body);
	for (auto& [name, value] : cross.headers) {
		if (name == "sec-fetch-site") value = "cross-site";
	}
	LAPILLI_CHECK_EQ(t.call(cross).status, 403);
	auto other = web_post(target, body);
	for (auto& [name, value] : other.headers) {
		if (name == "origin") value = "https://evil.example";
	}
	LAPILLI_CHECK_EQ(t.call(other).status, 403);
	LAPILLI_CHECK_EQ(t.call(InboundSites::request("POST", target, body.dump())).status, 403);
	auto form = web_post(target, body);
	for (auto& [name, value] : form.headers) {
		if (name == "content-type") value = "text/plain";
	}
	LAPILLI_CHECK_EQ(t.call(form).status, 415);
	const std::string long_text(8001, 'x');
	for (const auto& [tail, bad] : std::vector<std::pair<std::string, Json>>{
			 {"messages", {{"text", "ひみつの話"}}}, {"messages", {{"request_id", "a b"}, {"text", "ひみつの話"}}}, {"messages", {{"request_id", "c"}, {"text", "  "}}},
			 {"messages", {{"request_id", "c"}, {"text", long_text}}}, {"messages", {{"request_id", "c"}, {"text", 5}}}, {"messages", {{"request_id", "c"}, {"text", "x"}, {"ひみつの話", 1}}},
			 {"messages", Json::array()}, {"replies", {{"request_id", "c"}, {"prompt_id", "q"}}}, {"replies", {{"request_id", "c"}, {"choices", {0}}}},
			 {"replies", {{"request_id", "c"}, {"prompt_id", "q"}, {"choices", {0, 0}}}}, {"replies", {{"request_id", "c"}, {"prompt_id", "q"}, {"choices", {12}}}},
			 {"replies", {{"request_id", "c"}, {"prompt_id", "q"}, {"choices", {-1}}}}, {"control", {{"request_id", "c"}, {"action", "delete"}}}}) {
		const auto answer = t.post(tail, bad);
		LAPILLI_CHECK_EQ(answer.status, 400);
		LAPILLI_CHECK_EQ(answer.error(), std::string("invalid_request"));
		LAPILLI_CHECK(answer.detail().find("ひみつ") == std::string::npos);
	}
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "c"}, {"text", std::string(8000, 'x')}}).status, 202);
	LAPILLI_CHECK_EQ(t.post("delete", body).status, 404);
	LAPILLI_CHECK_EQ(t.get(target).status, 405);
	LAPILLI_CHECK_EQ(t.call(web_post("/v1/chat/sessions", body)).status, 405);
	LAPILLI_CHECK_EQ(t.sent.size(), std::size_t{1});
}

LAPILLI_TEST("上限: 文の数・量・同時に見る走行・待っている物の数") {
	nexus::SessionChatLimits limits;
	limits.messages_per_run = 3;
	limits.bytes_per_run = 4000;
	limits.bytes_total = 5000;
	limits.watches_per_user = 2;
	limits.requests.pending_per_user = 2;
	limits.requests.remembered_per_user = 3;
	Bench t(limits);
	t.observations.apply("site-a", observed({{"run-1", "active"}, {"run-2", "active"}, {"run-3", "active"}}), t.wall);
	t.read();
	std::vector<Json> five;
	for (int i = 1; i <= 5; ++i) five.push_back(chat_message("m" + std::to_string(i), 0, i, std::to_string(i)));
	t.receive("site-a", snapshot_frame("run-1", five));
	auto got = t.read();
	LAPILLI_CHECK(got.body.at("truncated") == Json(true));
	LAPILLI_CHECK_EQ(texts(got).dump(), std::string(R"(["3","4","5"])"));
	t.receive("site-a", messages_frame("run-1", {chat_message("m6", 0, 6, std::string(3500, 'a'))}));
	got = t.read();
	LAPILLI_CHECK_EQ(got.body.at("messages").size(), std::size_t{1});
	//全体の量は、いちばん大きい走行の古い文から捨てる
	t.get("/v1/chat/sessions/site-a/run-2");
	t.receive("site-a", snapshot_frame("run-2", {chat_message("n1", 0, 1, std::string(1500, 'b'))}));
	LAPILLI_CHECK(t.read().body.at("messages").empty());
	LAPILLI_CHECK_EQ(t.get("/v1/chat/sessions/site-a/run-2").body.at("messages").size(), std::size_t{1});
	const auto many = t.get("/v1/chat/sessions/site-a/run-3");
	LAPILLI_CHECK(many.status == 429 && many.error() == "too_many_sessions");
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "a"}, {"text", "x"}}).status, 202);
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "b"}, {"text", "x"}}).status, 202);
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "c"}, {"text", "x"}}).error(), std::string("too_many_requests"));
	t.receive("site-a", ack_frame("a", "accepted"));
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "c"}, {"text", "x"}}).status, 202);
	t.receive("site-a", ack_frame("b", "accepted"));
	LAPILLI_CHECK_EQ(t.post("messages", {{"request_id", "d"}, {"text", "x"}}).status, 429);
}

LAPILLI_TEST("本文は記録に出ない。形の違う文は、拠点の名前だけを 1 度書く") {
	Bench t;
	t.read();
	Json broken = chat_message("m1", 0, 1, "ひみつの話");
	broken.erase("seq");
	t.receive("site-a", snapshot_frame("run-1", {broken, chat_message("m2", 0, 2, "ひみつの話")}));
	t.receive("site-a", messages_frame("run-1", {broken}));
	t.post("messages", {{"request_id", "cs-1"}, {"text", "ひみつの話"}});
	LAPILLI_CHECK_EQ(t.logs.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(t.logs.front(), std::string("session chat: skipped messages with an unexpected shape (site site-a)"));
}

LAPILLI_TEST("糸: 口の糸と画面の糸が同時に触っても、順と数が崩れない") {
	std::atomic<int> watches{0};
	std::atomic<int> sends{0};
	std::atomic<std::int64_t> clock{0};
	std::atomic<int> ids{0};
	nexus::SessionChatRelay relay({[&](const std::string&, const federation::Frame& frame) {
									   if (std::holds_alternative<federation::ChatWatchFrame>(frame)) ++watches;
									   if (std::holds_alternative<federation::ChatSendFrame>(frame)) ++sends;
									   return true;
								   },
								   [&] { return clock.load(); }, [&] { return std::to_string(++ids); }, {}},
		{});
	relay.site_connected("site-a");
	std::vector<std::thread> threads;
	for (int n = 0; n < 4; ++n) {
		threads.emplace_back([&, n] {
			for (int i = 0; i < 200; ++i) {
				(void)relay.read("site-a", "run-1", "user-a", std::nullopt);
				(void)relay.submit("site-a", federation::ChatSendFrame{"r-" + std::to_string(i % 10), "run-1", "user-a", "x", n * 1000 + i}, false);
				relay.tick();
			}
		});
	}
	threads.emplace_back([&] {
		for (int i = 0; i < 400; ++i) {
			federation::ChatMessagesFrame frame;
			frame.run_id = "run-1";
			frame.messages.push_back({"m" + std::to_string(i % 50), i, i % 50, "assistant", "x", 0, {}, {}});
			relay.receive("site-a", frame);
			relay.receive("site-a", federation::ChatAckFrame{"r-" + std::to_string(i % 10), "accepted", std::nullopt});
		}
	});
	for (auto& thread : threads) thread.join();
	LAPILLI_CHECK_EQ(watches.load(), 1);
	LAPILLI_CHECK_EQ(sends.load(), 10);	//同じ番号は 1 度だけ
}

LAPILLI_TEST("組み立て: 連合の口か持ち主の対応が無ければ断る。切なら何もつながない") {
	http::RouteDeps deps;
	config::MapEnv env;
	app::SessionChatRuntime off(env, {});
	off.connect(deps, nullptr, false);
	LAPILLI_CHECK(deps.session_chat.relay == nullptr);
	env.set("CONCORDIA_SESSION_CHAT", "1");
	app::SessionChatRuntime on(env, {});
	std::string error;
	try {
		on.connect(deps, nullptr, true);
	} catch (const std::runtime_error& thrown) {
		error = thrown.what();
	}
	LAPILLI_CHECK_EQ(error, std::string("CONCORDIA_SESSION_CHAT=1 needs CONCORDIA_FEDERATION_LISTEN=1"));
	env.set("CONCORDIA_SESSION_CHAT", "yes");
	bool threw = false;
	try {
		app::SessionChatRuntime bad(env, {});
	} catch (const std::invalid_argument&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}
