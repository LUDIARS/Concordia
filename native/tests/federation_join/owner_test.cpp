// Domain: federation-join
#include "federation_join/owner_view.hpp"
#include "federation_join/screens.hpp"
#include "settings_support.hpp"
#include <lapilli/test/check.hpp>
#include <utility>

using namespace concordia;
using namespace concordia::federation_join;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {
constexpr const char* kWho = "11111111-1111-4111-8111-111111111111";
constexpr const char* kOrg = "22222222-2222-4222-8222-222222222222";
struct Identity : web_sso::SessionClient {
	web_sso::EnterpriseSession person{kWho, "cc", kOrg, "cc:screen:fronts", 5000};
	bool online = true;
	web_sso::LoginResult login(const std::string&) override { throw std::runtime_error("unused"); }
	web_sso::EnterpriseSession verify(const std::string& cookie) override {
		if (!online) throw std::runtime_error("offline");
		if (cookie != "fixture") throw web_sso::CernereRejected("expired");
		return person;
	}
};
const Json screen{{"issuer", "https://cr.example"}, {"host", "cc.example"}, {"tenantKind", "organization"},
	{"userId", kWho}, {"tenantId", kOrg}, {"scope", "cc:screen:fronts"}, {"expiresAt", 5000}};
Json permit() {
	auto view = screen;
	view["scope"] = "cc:screen:joins";
	view["expiresAt"] = 4900;
	return view;
}

struct World {
	test::TempDb data;
	std::int64_t now = 1000;
	federation::SitesRepo sites{data.open(), shared::SecretBox(std::string(32, 'x')), [this] { return now; }};
	Book book{data.open(), sites, {[this] { return now * 1000; }, [] { return "sample"; }}};
	Identity client;
	bool linked = true, duplicate_origin = false;
	JoinCheck step;
	std::string body, origin = "https://cc.example";
	std::string view = permit().dump();
	ServerResponse get(std::string path = "/joins", std::string method = "GET", std::string cookie = "fixture", bool upgrade = false) {
		http::AccessOptions options;
		options.sso.emplace();
		options.sso->public_host = "cc.example";
		options.sso->auto_link = true;
		options.client = &client;
		options.join_view = [&](const auto& who) { return owner_view(screen.dump(), view, "cc.example", kWho, who, now); };
		http::Access gate(std::move(options));
		Screens::Options settings;
		settings.check_join = step;
		settings.is_owner = [&](const auto& who) { return linked && who == kWho; };
		settings.now_ms = [&] { return now * 1000; };
		Screens ui(std::move(settings), book);
		ServerRequest req;
		req.target = req.path = path;
		req.method = method;
		req.upgrade = upgrade;
		req.headers = {{"host", "cc.example"}, {"cookie", "__Host-cc-sso=" + cookie}};
		if (!body.empty()) {
			req.body = body;
			req.headers.emplace_back("origin", origin);
			if (duplicate_origin) req.headers.emplace_back("Origin", "https://other.example");
			req.headers.emplace_back("sec-fetch-site", "same-origin");
			req.headers.emplace_back("content-type", "application/json");
		}
		return http::answer(gate, [&](const auto& r, const auto& who) {
			LAPILLI_CHECK(!who.viewer.is_admin && !who.client && !who.assistant);
			return ui.handle(r, who);
		}, req);
	}
};
} // namespace

LAPILLI_TEST("申請の個別表示は別の保護設定を要し、本人の確認番号や資格を読まない") {
	World w;
	const auto join = w.book.apply({"sample-site", "<script>sample</script>", "linux", "1.0",
		lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw("sample-one")),
		lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw("sample-two"))}).value();
	const auto out = w.get();
	LAPILLI_CHECK_EQ(out.status, 200);
	LAPILLI_CHECK(out.body.contains("sample-site") && out.body.contains("&lt;script&gt;sample&lt;/script&gt;"));
	LAPILLI_CHECK(!out.body.contains(join.id) && !out.body.contains(join.code));
	for (auto name : {"<script", "<form", "<input", "/v1/", kWho, kOrg}) LAPILLI_CHECK(!out.body.contains(name));
	for (auto verb : {"approve", "deny", "revoke"})
		LAPILLI_CHECK_EQ(w.get("/v1/admin/federation-joins/" + join.id + "/" + verb, "POST").status, 403);
	LAPILLI_CHECK(w.book.find(join.id)->state == State::pending);
	w.now += kPendingMs / 1000;
	LAPILLI_CHECK(w.get().body.contains("期限内の接続申請はありません"));
}

LAPILLI_TEST("本人・組織・発行元・Host・期限の不一致と管理 API を拒否") {
	World w;
	for (const auto* field : {"issuer", "host", "userId", "tenantId", "tenantKind", "scope", "expiresAt", "extra"}) {
		auto view = permit();
		view[field] = "other";
		w.view = view.dump();
		LAPILLI_CHECK_EQ(w.get().status, 403);
	}
	for (const auto& invalid : {std::string(), screen.dump(), std::string("{}")}) {
		w.view = invalid;
		LAPILLI_CHECK_EQ(w.get().status, 403);
	}
	w.view = permit().dump();
	for (const auto* path : {"/joins/", "/joins?x=1", "/v1/admin/federation-joins", "/v1/admin/fronts", "/fronts/authorize", "/v1/health"})
		LAPILLI_CHECK_EQ(w.get(path).status, 403);
	LAPILLI_CHECK_EQ(w.get("/joins", "POST").status, 403);
	LAPILLI_CHECK_EQ(w.get("/joins", "GET", "fixture", true).status, 403);
	LAPILLI_CHECK_EQ(w.get("/joins", "GET", "").status, 401);
	w.linked = false;
	LAPILLI_CHECK_EQ(w.get().status, 403);
	w.linked = true;
	w.client.person.user_id = kOrg;
	LAPILLI_CHECK_EQ(w.get().status, 403);
	w.client.person.user_id = kWho;
	w.client.person.organization_id = kWho;
	LAPILLI_CHECK_EQ(w.get().status, 403);
	w.client.person.organization_id = kOrg;
	w.now = 4900;
	LAPILLI_CHECK_EQ(w.get().status, 403);
	w.client.online = false;
	LAPILLI_CHECK_EQ(w.get().status, 503);
}

LAPILLI_TEST("既存の本人承認は同一組織、本人、確認番号を要求し、同じ申請を二度承認しない") {
	World w;
	const auto join = w.book.apply({"sample-site", "Sample", "linux", "1.0",
		lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw("sample-three")),
		lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw("sample-four"))}).value();
	Screens::Options settings;
	settings.organization = kOrg;
	settings.is_owner = [](const auto& who) { return who == kWho; };
	settings.now_ms = [&] { return w.now * 1000; };
	Screens ui(std::move(settings), w.book);
	http::RequestContext who;
	who.public_side = true;
	who.web_identity = w.client.person;
	who.viewer.user_id = kWho;
	ServerRequest post;
	post.method = "POST";
	post.target = post.path = "/v1/admin/federation-joins/" + join.id + "/approve";
	post.body = Json{{"code", join.code}}.dump();
	post.headers = {{"host", "cc.example"}, {"origin", "https://cc.example"}, {"sec-fetch-site", "same-origin"}};
	for (const auto* scope : {"cc:screen:fronts", "cc:screen:joins"}) {
		who.web_identity->organization_role = scope;
		LAPILLI_CHECK_EQ(ui.handle(post, who).status, 403);
	}
	who.web_identity->organization_role = "owner";
	who.web_identity->organization_id = kWho;
	LAPILLI_CHECK_EQ(ui.handle(post, who).status, 403);
	who.web_identity->organization_id = kOrg;
	who.web_identity->user_id = kOrg;
	LAPILLI_CHECK_EQ(ui.handle(post, who).status, 403);
	who.web_identity->user_id = kWho;
	auto foreign = post;
	foreign.headers[1].second = "https://site.example";
	LAPILLI_CHECK_EQ(ui.handle(foreign, who).status, 403);
	auto incorrect = post;
	incorrect.body = R"({"code":"incorrect"})";
	LAPILLI_CHECK_EQ(ui.handle(incorrect, who).status, 400);
	LAPILLI_CHECK(w.book.find(join.id)->state == State::pending);
	LAPILLI_CHECK_EQ(ui.handle(post, who).status, 200);
	LAPILLI_CHECK_EQ(ui.handle(post, who).status, 404);
	LAPILLI_CHECK(w.book.find(join.id)->state == State::approved);
	LAPILLI_CHECK(!w.sites.find(join.site_id));
}

LAPILLI_TEST("個別の本人確認は同じ発行元、組織、本人、対象、操作、期限、消費結果を要求する") {
	const auto id = "join_abcdefghijklmnopqrstuv";
	const std::string ref(64, 'a');
	const Json who{{"issuer","https://cr.example"},{"tenantKind","organization"},{"tenantId",kOrg},{"userId",kWho},
		{"projectKey","cc"},{"membershipRole","owner"},{"expiresAt",4000},{"revocationGeneration","g1"}};
	const auto url = "https://cr.example/connect/join?approvalId=" + ref;
	const Json begin{{"operatorToken","fixture"},{"requestId",id}};
	LAPILLI_CHECK(web_sso::join_payload("fixture",id,"") == begin);
	auto consume = begin;
	consume["approvalId"] = ref;
	LAPILLI_CHECK(web_sso::join_payload("fixture",id,ref) == consume);
	const Json pending{{"approvalId",ref},{"approvalUrl",url},{"expiresAt",1300}};
	const Json answer{{"issuer","https://cr.example"},{"tenantKind","organization"},{"tenantId",kOrg},{"userId",kWho},
		{"projectKey","cc"},{"requestId",id},{"approved",true},{"aud","cc"},{"scope","cc:join:approve"},{"expiresAt",1060}};
	const auto accept = [&](const Json& data, bool start = false) {
		try {
			const auto result = web_sso::join_decision(data, who, id, start, 1000);
			return start ? result.confirmation_url == url && !result.until_ms
						 : result.until_ms == 1060000 && result.confirmation_url.empty();
		} catch (...) { return false; }
	};
	LAPILLI_CHECK(accept(answer) && !accept(answer,true));
	LAPILLI_CHECK(accept(pending,true) && !accept(pending));
	LAPILLI_CHECK(!accept(Json{{"approved",false}}));
	for (const auto* key : {"userId","issuer","projectKey","tenantId","tenantKind","requestId","approved","scope","aud"}) {
		auto other = answer;
		other[key] = "other";
		LAPILLI_CHECK(!accept(other));
	}
	for (const auto* key : {"approvalId","approvalUrl"}) {
		auto other = pending;
		other[key] = "https://other.example";
		LAPILLI_CHECK(!accept(other,true));
	}
	for (const auto when : {1000,1061}) {
		auto other = answer;
		other["expiresAt"] = when;
		LAPILLI_CHECK(!accept(other));
	}
}

LAPILLI_TEST("本人画面からの個別承認だけを一回反映し、未確認・取消・別 Origin・障害時は保留する") {
	World w;
	const auto join = w.book.apply({"sample-site", "Sample", "linux", "1.0",
		lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw("sample-five")),
		lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw("sample-six"))}).value();
	const std::string ref(64, 'b');
	Json body{{"action","begin"},{"id",join.id}};
	auto post = [&] { w.body = body.dump(); return w.get("/joins","POST"); };
	LAPILLI_CHECK_EQ(post().status,403);
	int calls = 0;
	bool confirmed = false, available = true;
	w.step = [&](const std::string& cookie, const std::string& id, const std::string& request) -> web_sso::JoinStep {
		++calls;
		if (!available) throw web_sso::CernereUnavailable("offline");
		if (id != join.id || cookie != "fixture") throw web_sso::CernereRejected("owner");
		if (request.empty()) return {"https://cr.example/connect/join?approvalId=" + ref,0};
		if (request != ref || !std::exchange(confirmed,false)) throw web_sso::CernereRejected("unconfirmed");
		return {"", w.now * 1000 + 20000};
	};
	const auto page = w.get();
	LAPILLI_CHECK(page.body.contains("data-start") && page.body.contains(join.id) && !page.body.contains(join.code));
	w.origin = "https://other.example";
	LAPILLI_CHECK_EQ(post().status,403);
	LAPILLI_CHECK_EQ(calls,0);
	w.origin = "https://cc.example";
	w.duplicate_origin = true;
	LAPILLI_CHECK_EQ(post().status,403);
	w.duplicate_origin = false;
	LAPILLI_CHECK_EQ(post().status,200);
	body = Json{{"action","approve"},{"id",join.id},{"approvalId",ref},{"code",join.code}};
	body["owner"] = true;
	LAPILLI_CHECK_EQ(post().status,400);
	body.erase("owner");
	LAPILLI_CHECK_EQ(post().status,403);
	available = false;
	LAPILLI_CHECK_EQ(post().status,503);
	available = confirmed = true;
	body["code"] = "wrong";
	LAPILLI_CHECK_EQ(post().status,400);
	body["code"] = join.code;
	LAPILLI_CHECK_EQ(post().status,403);
	LAPILLI_CHECK(!w.book.approve(join.id,join.code,kWho,w.now*1000));
	LAPILLI_CHECK(w.book.find(join.id)->state == State::pending);
	confirmed = true;
	LAPILLI_CHECK_EQ(post().status,200);
	LAPILLI_CHECK_EQ(post().status,409);
	LAPILLI_CHECK(w.book.find(join.id)->state == State::approved && !w.sites.find(join.site_id));
}
