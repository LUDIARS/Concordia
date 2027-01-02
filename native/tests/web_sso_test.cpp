// Domain: web-access
// 公開ホストの SSO (TS 版 src/web-sso/{policy,config,gate,enterprise-session-client}.test.ts と同じ場合)、
// 管理トークン (admin-actor.test.ts)、要求ごとの見る人 (http/access)
#include "http/access.hpp"
#include "web_sso/admin_actor.hpp"
#include "web_sso/config.hpp"
#include "web_sso/gate.hpp"
#include "web_sso/policy.hpp"
#include "web_sso/session.hpp"

#include <lapilli/test/check.hpp>

#include <functional>
#include <map>
#include <vector>

using namespace concordia;
using namespace concordia::web_sso;
using lapilli::Json;

namespace {

constexpr std::int64_t kNow = 1800000000;

HeaderReader headers(std::map<std::string, std::string> values) {
	return [values = std::move(values)](std::string_view name) -> std::optional<std::string> {
		const auto it = values.find(std::string(name));
		if (it == values.end()) return std::nullopt;
		return it->second;
	};
}

EnterpriseSession session(std::string role = "admin", std::string project_key = "concordia") {
	return EnterpriseSession{"u1", std::move(project_key), "org", std::move(role), static_cast<double>(kNow + 600)};
}

struct FakeClient final : SessionClient {
	std::function<LoginResult(const std::string&)> on_login;
	std::function<EnterpriseSession(const std::string&)> on_verify;
	std::vector<std::string> logins;
	std::vector<std::string> verifies;
	LoginResult login(const std::string& assertion) override {
		logins.push_back(assertion);
		if (!on_login) throw std::runtime_error("login not expected");
		return on_login(assertion);
	}
	EnterpriseSession verify(const std::string& token) override {
		verifies.push_back(token);
		if (!on_verify) throw std::runtime_error("verify not expected");
		return on_verify(token);
	}
};

GateOptions options(FakeClient& client, bool allow_login = true) {
	GateOptions o;
	o.public_host = "cc.example.com";
	o.project_key = "concordia";
	o.client = &client;
	o.allow_login = allow_login;
	o.now = [] { return kNow; };
	return o;
}

const std::string kCookie(kSsoCookie);

struct FakeChannel final : ModuleChannel {
	std::vector<std::tuple<std::string, std::string, Json>> calls;
	Json answer;
	Json request(const std::string& module, const std::string& action, const Json& payload) override {
		calls.emplace_back(module, action, payload);
		return answer;
	}
};

} // namespace

LAPILLI_TEST("host_without_port: ポートを外して小文字にする") {
	LAPILLI_CHECK_EQ(host_without_port(std::string("CC.example.com:443")), std::string("cc.example.com"));
	LAPILLI_CHECK_EQ(host_without_port(std::string("100.84.1.2:11111")), std::string("100.84.1.2"));
	LAPILLI_CHECK_EQ(host_without_port(std::string("[::1]:11111")), std::string("[::1]"));
	LAPILLI_CHECK_EQ(host_without_port(std::nullopt), std::string(""));
}

LAPILLI_TEST("is_public_request: Host が公開ホストなら公開側、loopback / Tailscale は今の境界、トンネル由来のヘッダーがあれば公開側 (CC-SSO-INV-03)") {
	LAPILLI_CHECK(is_public_request("cc.example.com", headers({{"host", "cc.example.com"}})));
	LAPILLI_CHECK(!is_public_request("cc.example.com", headers({{"host", "127.0.0.1:11111"}})));
	LAPILLI_CHECK(!is_public_request("cc.example.com", headers({{"host", "100.84.1.2:11111"}})));
	for (const char* name : {"cf-ray", "cf-connecting-ip", "cf-access-jwt-assertion"}) {
		LAPILLI_CHECK(is_public_request("cc.example.com", headers({{"host", "127.0.0.1:11111"}, {name, "x"}})));
	}
	LAPILLI_CHECK(!is_public_request("cc.example.com", headers({{"host", "127.0.0.1:11111"}, {"cf-ray", "   "}})));
}

LAPILLI_TEST("role_allowed: owner / admin だけ (CC-SSO-INV-04)") {
	LAPILLI_CHECK(role_allowed("owner"));
	LAPILLI_CHECK(role_allowed("admin"));
	LAPILLI_CHECK(!role_allowed("member"));
	LAPILLI_CHECK(!role_allowed(""));
}

LAPILLI_TEST("SSO Cookie: __Host- の条件と HttpOnly・SameSite=Lax で置き、自分の名前だけを読む") {
	LAPILLI_CHECK_EQ(sso_cookie("tok en", 120.7), kCookie + "=tok%20en; Path=/; Max-Age=120; Secure; HttpOnly; SameSite=Lax");
	LAPILLI_CHECK(sso_cookie("t", -5).find("Max-Age=0;") != std::string::npos);
	LAPILLI_CHECK(sso_cookie("t", 5).find("Domain=") == std::string::npos);
	LAPILLI_CHECK(clear_sso_cookie().rfind("__Host-cc-sso=; Path=/; Max-Age=0;", 0) == 0);
	LAPILLI_CHECK_EQ(read_sso_cookie("a=1; " + kCookie + "=tok%20en; b=2"), std::string("tok en"));
	LAPILLI_CHECK_EQ(read_sso_cookie(std::string("cc-sso=other")), std::string(""));
	LAPILLI_CHECK_EQ(read_sso_cookie(std::nullopt), std::string(""));
	LAPILLI_CHECK_EQ(read_sso_cookie(kCookie + "=%E0%A4%A"), std::string(""));
}

LAPILLI_TEST("設定: 公開ホストが無ければ無効、揃っていれば小文字と末尾 / を落とす、欠け・ポート・http(s) 以外は起動を止める") {
	config::MapEnv empty;
	LAPILLI_CHECK(!read_web_sso_config(empty));
	config::MapEnv env({{"CONCORDIA_WEB_PUBLIC_HOST", " CC.Example.com "}, {"CERNERE_URL", "https://cernere.example.com//"},
		{"CONCORDIA_CERNERE_PROJECT_KEY", "concordia"}, {"CONCORDIA_CERNERE_CLIENT_ID", "id"}, {"CONCORDIA_CERNERE_CLIENT_SECRET", "secret"}});
	const auto config = read_web_sso_config(env);
	LAPILLI_CHECK(config.has_value());
	LAPILLI_CHECK_EQ(config->public_host, std::string("cc.example.com"));
	LAPILLI_CHECK_EQ(config->cernere_url, std::string("https://cernere.example.com"));
	LAPILLI_CHECK_EQ(config->client_secret, std::string("secret"));

	config::MapEnv missing({{"CONCORDIA_WEB_PUBLIC_HOST", "cc.example.com"}, {"CERNERE_URL", "https://cernere.example.com"}, {"CONCORDIA_CERNERE_CLIENT_ID", "id"}});
	bool threw = false;
	try {
		read_web_sso_config(missing);
	} catch (const WebSsoConfigError& error) {
		threw = std::string(error.what()).find("CONCORDIA_CERNERE_PROJECT_KEY, CONCORDIA_CERNERE_CLIENT_SECRET") != std::string::npos;
	}
	LAPILLI_CHECK(threw);
	config::MapEnv with_port = env;
	with_port.set("CONCORDIA_WEB_PUBLIC_HOST", "https://cc.example.com:443");
	LAPILLI_CHECK_THROWS_AS(read_web_sso_config(with_port), WebSsoConfigError);
	config::MapEnv ftp = env;
	ftp.set("CERNERE_URL", "ftp://cernere.example.com");
	LAPILLI_CHECK_THROWS_AS(read_web_sso_config(ftp), WebSsoConfigError);
	config::MapEnv broken = env;
	broken.set("CERNERE_URL", "not a url");
	LAPILLI_CHECK_THROWS_AS(read_web_sso_config(broken), WebSsoConfigError);
}

LAPILLI_TEST("設定: 資格情報を 1 つも書かなければ、管理者のログインでつなぐ (CC-LINK-INV-06)") {
	config::MapEnv env({{"CONCORDIA_WEB_PUBLIC_HOST", "cc.example.com"}, {"CERNERE_URL", "https://cernere.example.com"}});
	const auto config = read_web_sso_config(env);
	LAPILLI_CHECK(config && config->auto_link && config->client_id.empty());
	//鍵の通り道なので、ほかの PC へは https だけ
	env.set("CERNERE_URL", "http://cernere.example.com");
	LAPILLI_CHECK_THROWS_AS(read_web_sso_config(env), WebSsoConfigError);
	for (const auto* near : {"http://127.0.0.1:8080", "http://localhost:8080", "http://[::1]:8080"}) {
		env.set("CERNERE_URL", near);
		LAPILLI_CHECK(read_web_sso_config(env)->auto_link);
	}
	config::MapEnv no_url({{"CONCORDIA_WEB_PUBLIC_HOST", "cc.example.com"}});
	LAPILLI_CHECK_THROWS_AS(read_web_sso_config(no_url), WebSsoConfigError);
}

LAPILLI_TEST("入口: 公開側でなければ Cernere に問い合わせず今の境界のまま (CC-SSO-INV-03)") {
	FakeClient client;
	const auto decision = decide_access(headers({{"host", "127.0.0.1:11111"}, {"cookie", kCookie + "=t"}}), options(client));
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Local);
	LAPILLI_CHECK(client.verifies.empty());
}

LAPILLI_TEST("入口: Cookie の企業セッションを verify して通す") {
	FakeClient client;
	client.on_verify = [](const std::string&) { return session("owner"); };
	const auto decision = decide_access(headers({{"host", "cc.example.com"}, {"cookie", kCookie + "=tok"}}), options(client));
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Allow);
	LAPILLI_CHECK_EQ(decision.session->user_id, std::string("u1"));
	LAPILLI_CHECK(!decision.set_cookie);
	LAPILLI_CHECK(client.verifies == std::vector<std::string>{"tok"});
}

LAPILLI_TEST("入口: Cookie が無ければ Access JWT で login し、期限までの Cookie を置く (CC-SSO-INV-02)") {
	FakeClient client;
	client.on_login = [](const std::string&) { return LoginResult{"new-token", session()}; };
	const auto decision = decide_access(headers({{"host", "cc.example.com"}, {"cf-access-jwt-assertion", " jwt "}}), options(client));
	LAPILLI_CHECK(client.logins == std::vector<std::string>{"jwt"});
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Allow);
	LAPILLI_CHECK(decision.set_cookie && decision.set_cookie->rfind(kCookie + "=new-token; Path=/; Max-Age=600;", 0) == 0);
}

LAPILLI_TEST("入口: 失効した Cookie は消して、JWT があれば login し直す") {
	FakeClient client;
	client.on_verify = [](const std::string&) -> EnterpriseSession { throw CernereRejected("expired"); };
	client.on_login = [](const std::string&) { return LoginResult{"again", session()}; };
	const auto decision = decide_access(
		headers({{"host", "cc.example.com"}, {"cookie", kCookie + "=old"}, {"cf-access-jwt-assertion", "jwt"}}), options(client));
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Allow);
	LAPILLI_CHECK(client.logins == std::vector<std::string>{"jwt"});

	FakeClient no_jwt;
	no_jwt.on_verify = client.on_verify;
	const auto denied = decide_access(headers({{"host", "cc.example.com"}, {"cookie", kCookie + "=old"}}), options(no_jwt));
	LAPILLI_CHECK(denied.kind == GateDecision::Kind::Deny && denied.status == 401);
	LAPILLI_CHECK(denied.set_cookie == clear_sso_cookie());
}

LAPILLI_TEST("入口: Cookie も JWT も無ければ 401、文言は TS 版と同じ") {
	FakeClient client;
	const auto decision = decide_access(headers({{"host", "cc.example.com"}}), options(client));
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Deny && decision.status == 401);
	LAPILLI_CHECK_EQ(decision.reason, std::string("Cloudflare でログインしてから開いてください"));
	LAPILLI_CHECK(!decision.set_cookie);
}

LAPILLI_TEST("入口: owner / admin 以外と、別アプリ向けの企業セッションは 403 (CC-SSO-INV-04)") {
	FakeClient member;
	member.on_verify = [](const std::string&) { return session("member"); };
	const auto a = decide_access(headers({{"host", "cc.example.com"}, {"cookie", kCookie + "=tok"}}), options(member));
	LAPILLI_CHECK(a.kind == GateDecision::Kind::Deny && a.status == 403);
	LAPILLI_CHECK_EQ(a.reason, std::string("公開ホストは組織の owner / admin だけが使えます"));
	FakeClient other;
	other.on_verify = [](const std::string&) { return session("owner", "other"); };
	const auto b = decide_access(headers({{"host", "cc.example.com"}, {"cookie", kCookie + "=tok"}}), options(other));
	LAPILLI_CHECK(b.kind == GateDecision::Kind::Deny && b.status == 403);
	LAPILLI_CHECK_EQ(b.reason, std::string("別のアプリ向けの企業セッションです"));
}

LAPILLI_TEST("入口: Cernere が login を拒否したら 403 で Cookie は置かない") {
	FakeClient client;
	client.on_login = [](const std::string&) -> LoginResult { throw CernereRejected("not assigned"); };
	const auto decision = decide_access(headers({{"host", "cc.example.com"}, {"cf-access-jwt-assertion", "jwt"}}), options(client));
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Deny && decision.status == 403);
	LAPILLI_CHECK_EQ(decision.reason, std::string("Cernere がこのログインを認めませんでした"));
	LAPILLI_CHECK(!decision.set_cookie);
}

LAPILLI_TEST("入口: Cernere に届かなければ 503 で拒否し、ローカル判定へ落とさない (CC-SSO-INV-01)") {
	FakeClient client;
	client.on_verify = [](const std::string&) -> EnterpriseSession { throw CernereUnavailable("down"); };
	client.on_login = [](const std::string&) { return LoginResult{"x", session()}; };
	const auto decision = decide_access(
		headers({{"host", "cc.example.com"}, {"cookie", kCookie + "=tok"}, {"cf-access-jwt-assertion", "jwt"}}), options(client));
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Deny && decision.status == 503);
	LAPILLI_CHECK_EQ(decision.reason, std::string("Cernere に確認できないため公開ホストからは開けません"));
	LAPILLI_CHECK(client.logins.empty());
}

LAPILLI_TEST("入口: WS の upgrade (allow_login=false) では login せず 401") {
	FakeClient client;
	const auto decision =
		decide_access(headers({{"host", "cc.example.com"}, {"cf-access-jwt-assertion", "jwt"}}), options(client, false));
	LAPILLI_CHECK(decision.kind == GateDecision::Kind::Deny && decision.status == 401);
	LAPILLI_CHECK(client.logins.empty());
}

LAPILLI_TEST("企業セッションの口: login は JWT をそのまま渡し、verify / logout は token を渡し、欠けた応答は拒否") {
	FakeChannel channel;
	EnterpriseSessionClient client(channel);
	channel.answer = Json{{"enterpriseToken", "et"},
		{"session", {{"userId", "u1"}, {"projectKey", "concordia"}, {"organizationId", "o"}, {"organizationRole", "owner"}, {"expiresAt", 1800000600}}}};
	const auto login = client.login("jwt");
	LAPILLI_CHECK_EQ(login.enterprise_token, std::string("et"));
	LAPILLI_CHECK_EQ(login.session.organization_role, std::string("owner"));
	LAPILLI_CHECK(std::get<0>(channel.calls[0]) == "enterprise" && std::get<1>(channel.calls[0]) == "login");
	LAPILLI_CHECK(std::get<2>(channel.calls[0]) == Json({{"assertion", "jwt"}}));

	channel.answer = channel.answer["session"];
	client.verify("et");
	client.logout("et");
	LAPILLI_CHECK(std::get<1>(channel.calls[1]) == "verify" && std::get<2>(channel.calls[1]) == Json({{"enterpriseToken", "et"}}));
	LAPILLI_CHECK(std::get<1>(channel.calls[2]) == "logout");

	channel.answer = Json{{"userId", "u1"}, {"projectKey", "concordia"}};
	LAPILLI_CHECK_THROWS_AS(client.verify("et"), CernereRejected);
	channel.answer = Json{{"session", {}}};
	LAPILLI_CHECK_THROWS_AS(client.login("jwt"), CernereRejected);
	channel.answer = nullptr;
	LAPILLI_CHECK_THROWS_AS(client.verify("et"), CernereRejected);
}

LAPILLI_TEST("管理トークン: 未設定は断る、無い・違うも断る、一致だけ通す (TS 版 admin-actor)") {
	LAPILLI_CHECK(decide_admin_actor(std::string("t"), std::nullopt) == AdminActor::NotConfigured);
	LAPILLI_CHECK(decide_admin_actor(std::nullopt, std::string("t")) == AdminActor::Missing);
	LAPILLI_CHECK(decide_admin_actor(std::string(""), std::string("t")) == AdminActor::Missing);
	LAPILLI_CHECK(decide_admin_actor(std::string("x"), std::string("t")) == AdminActor::Mismatch);
	LAPILLI_CHECK(decide_admin_actor(std::string("t"), std::string("t")) == AdminActor::Allowed);
}

namespace {
lapilli::http::ServerRequest request_with(std::vector<std::pair<std::string, std::string>> h) {
	lapilli::http::ServerRequest r;
	r.method = "GET";
	r.target = r.path = "/v1/hub/services";
	r.remote_address = "127.0.0.1";
	r.headers = std::move(h);
	return r;
}
WebSsoConfig sso() { return WebSsoConfig{.public_host = "cc.example.com", .cernere_url = "https://cernere.example.com", .project_key = "concordia", .client_id = "id", .client_secret = "secret"}; }
} // namespace

LAPILLI_TEST("見る人: 公開ホストで通った人は Cernere の利用者 ID と管理者、Cookie を応答に付ける") {
	FakeClient client;
	client.on_login = [](const std::string&) { return LoginResult{"tok", session("owner")}; };
	http::AccessOptions o;
	o.sso = sso();
	o.client = &client;
	o.now = [] { return kNow; };
	const http::Access access(std::move(o));
	const auto req = request_with({{"host", "cc.example.com"}, {"cf-access-jwt-assertion", "jwt"}});
	LAPILLI_CHECK(access.needs_lane(req));
	const auto response = http::answer(access,
		[](const lapilli::http::ServerRequest&, const http::RequestContext& context) {
			LAPILLI_CHECK(context.public_side);
			LAPILLI_CHECK(context.viewer.user_id == std::optional<std::string>("u1") && context.viewer.is_admin);
			return lapilli::http::ServerResponse::json(200, "{}");
		},
		req);
	LAPILLI_CHECK_EQ(response.status, 200);
	LAPILLI_CHECK(response.headers.back().first == "set-cookie" && response.headers.back().second.rfind(kCookie + "=tok;", 0) == 0);
}

LAPILLI_TEST("公開ホスト: GitHub の知らせは SSO を通さず、署名を確かめる口へ渡す。ほかの口と読む要求は今までどおり") {
	FakeClient client;
	http::AccessOptions o;
	o.sso = sso();
	o.client = &client;
	o.now = [] { return kNow; };
	const http::Access access(std::move(o));
	auto hook = request_with({{"host", "cc.example.com"}});
	hook.method = "POST";
	hook.target = hook.path = "/v1/github/webhook";
	const auto passed = access.resolve(hook);
	LAPILLI_CHECK(!passed.denied && passed.context.public_side);
	LAPILLI_CHECK(!passed.context.viewer.is_admin && !passed.context.viewer.user_id && passed.context.admin_actor != web_sso::AdminActor::Allowed);
	hook.method = "GET";
	LAPILLI_CHECK(access.resolve(hook).denied.has_value());
	hook.method = "POST";
	hook.target = hook.path = "/v1/github/webhook/x";
	LAPILLI_CHECK(access.resolve(hook).denied.has_value());
}

LAPILLI_TEST("見る人: 拒否はハンドラを呼ばず status と文言を返し、キャッシュさせない") {
	FakeClient client;
	http::AccessOptions o;
	o.sso = sso();
	o.client = &client;
	const http::Access access(std::move(o));
	bool called = false;
	const auto response = http::answer(access,
		[&called](const lapilli::http::ServerRequest&, const http::RequestContext&) {
			called = true;
			return lapilli::http::ServerResponse::json(200, "{}");
		},
		request_with({{"host", "cc.example.com"}}));
	LAPILLI_CHECK(!called);
	LAPILLI_CHECK_EQ(response.status, 401);
	LAPILLI_CHECK_EQ(response.body, std::string("Cloudflare でログインしてから開いてください"));
	LAPILLI_CHECK(lapilli::http::header_value(response.headers, "cache-control") == std::optional<std::string>("no-store"));
}

LAPILLI_TEST("見る人: 公開側でない要求は誰でもない人、管理トークンが一致したときだけ管理者。公開ホスト無しでもトンネル由来は公開側") {
	http::AccessOptions o;
	o.admin_token = "secret-token";
	const http::Access access(std::move(o));
	const auto plain = access.resolve(request_with({{"host", "127.0.0.1:11111"}}));
	LAPILLI_CHECK(!plain.denied && !plain.context.public_side && !plain.context.viewer.is_admin && !plain.context.viewer.user_id);
	const auto wrong = access.resolve(request_with({{"x-concordia-admin-token", "nope"}}));
	LAPILLI_CHECK(!wrong.context.viewer.is_admin);
	const auto admin = access.resolve(request_with({{"x-concordia-admin-token", " secret-token "}}));
	LAPILLI_CHECK(admin.context.viewer.is_admin);
	const auto tunneled = access.resolve(request_with({{"cf-ray", "abc"}}));
	LAPILLI_CHECK(tunneled.context.public_side && !tunneled.denied);
	LAPILLI_CHECK(!access.needs_lane(request_with({{"cf-ray", "abc"}})));

	http::AccessOptions none;
	const http::Access unset(std::move(none));
	LAPILLI_CHECK(!unset.resolve(request_with({{"x-concordia-admin-token", "anything"}})).context.viewer.is_admin);
}
