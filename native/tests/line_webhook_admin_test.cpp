// Domain: line-webhook-relay
// LINE の webhook の hub: サービスからの push と管理の口 (line_webhook_hub の続き)
#include "line_webhook_hub_kit.hpp"

using namespace concordia::test::line_hub_kit;
using namespace concordia;
using namespace concordia::line_webhook;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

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
