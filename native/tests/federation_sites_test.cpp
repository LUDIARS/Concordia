// Domain: federation
// P4d: 拠点の登録簿の口 /v1/federation (TS 版 src/api/federation.test.ts の登録・失効・一覧の場合を写す)
#include "federation/sites_repo.hpp"
#include "http/federation_routes.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <algorithm>

using namespace concordia;
using concordia::federation::SitesRepo;
using lapilli::http::ServerRequest;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	return Database::open(":memory:", options);
}

struct Fixture {
	std::int64_t now = 1700000000;
	SitesRepo sites{memory_db(), shared::SecretBox(std::string(32, '\x07')), [this] { return now; }};
	std::vector<std::string> online;
	std::vector<std::string> disconnected;
	http::FederationSiteRouteDeps deps() {
		http::FederationSiteRouteDeps d;
		d.sites = &sites;
		d.connected_sites = [this] { return online; };
		d.disconnect_site = [this](const std::string& id) { disconnected.push_back(id); };
		return d;
	}
};

ServerRequest request(std::string method, std::string path, std::string body = {}, std::string remote = "127.0.0.1") {
	ServerRequest r;
	r.method = std::move(method);
	r.target = path;
	r.path = std::move(path);
	r.body = std::move(body);
	r.remote_address = std::move(remote);
	return r;
}

http::RequestContext context(web_sso::AdminActor actor = web_sso::AdminActor::Allowed) {
	http::RequestContext c;
	c.admin_actor = actor;
	return c;
}

Json body_of(const lapilli::http::ServerResponse& response) { return lapilli::json::parse(response.body); }

} // namespace

LAPILLI_TEST("登録するとトークンを一度だけ返し、そのトークンで照合が通る") {
	Fixture f;
	const auto deps = f.deps();
	const auto created = http::handle_federation_sites(deps, request("POST", "/v1/federation/sites", R"({"site_id":"site-a","name":"大阪"})"), context());
	LAPILLI_CHECK(created.has_value());
	LAPILLI_CHECK_EQ(created->status, 201);
	const auto body = body_of(*created);
	LAPILLI_CHECK_EQ(body["site_id"].get<std::string>(), std::string("site-a"));
	LAPILLI_CHECK(body["ok"].get<bool>());
	const auto token = body["token"].get<std::string>();
	LAPILLI_CHECK_EQ(token.size(), std::size_t{43});
	LAPILLI_CHECK(f.sites.verify_token("site-a", token));
	LAPILLI_CHECK(!f.sites.verify_token("site-a", token + "x"));
	//一覧にトークンは出ない
	const auto listed = http::handle_federation_sites(deps, request("GET", "/v1/federation"), context());
	LAPILLI_CHECK(listed->body.find(token) == std::string::npos);
}

LAPILLI_TEST("同じ ID の登録は 409") {
	Fixture f;
	const auto deps = f.deps();
	http::handle_federation_sites(deps, request("POST", "/v1/federation/sites", R"({"site_id":"site-a"})"), context());
	const auto again = http::handle_federation_sites(deps, request("POST", "/v1/federation/sites", R"({"site_id":"site-a"})"), context());
	LAPILLI_CHECK_EQ(again->status, 409);
	LAPILLI_CHECK_EQ(again->body, std::string(R"({"error":"site_exists","site_id":"site-a"})"));
}

LAPILLI_TEST("入力の検査は TS 版の zod と同じ文言") {
	Fixture f;
	const auto deps = f.deps();
	const auto check = [&](const std::string& body) {
		return http::handle_federation_sites(deps, request("POST", "/v1/federation/sites", body), context())->body;
	};
	const std::string kBadId = R"j({"error":"invalid_body","detail":{"formErrors":[],"fieldErrors":{"site_id":["site_id must match [a-z0-9][a-z0-9-]{1,63}"]}}})j";
	LAPILLI_CHECK_EQ(check(R"({"site_id":"Site-A"})"), kBadId);
	LAPILLI_CHECK_EQ(check(R"({"site_id":"a"})"), kBadId);
	LAPILLI_CHECK_EQ(check(R"({"site_id":"-ab"})"), kBadId);
	const std::string kMissing = R"j({"error":"invalid_body","detail":{"formErrors":[],"fieldErrors":{"site_id":["Required"],"name":["Expected string, received number"]}}})j";
	LAPILLI_CHECK_EQ(check(R"({"name":3})"), kMissing);
	const std::string kLong = R"j({"error":"invalid_body","detail":{"formErrors":[],"fieldErrors":{"name":["String must contain at most 200 character(s)"]}}})j";
	LAPILLI_CHECK_EQ(check(R"({"site_id":"ab","name":")" + std::string(201, 'n') + R"("})"), kLong);
	LAPILLI_CHECK_EQ(check("not json"), std::string(R"j({"error":"invalid_body","detail":{"formErrors":["Expected object, received null"],"fieldErrors":{}}})j"));
	//name は null でも無くてもよい
	LAPILLI_CHECK_EQ(http::handle_federation_sites(deps, request("POST", "/v1/federation/sites", R"({"site_id":"ab","name":null})"), context())->status, 201);
}

LAPILLI_TEST("登録と失効は管理トークンが一致したときだけ") {
	Fixture f;
	const auto deps = f.deps();
	const auto post = [&](web_sso::AdminActor actor) {
		return http::handle_federation_sites(deps, request("POST", "/v1/federation/sites", R"({"site_id":"site-a"})"), context(actor))->status;
	};
	LAPILLI_CHECK_EQ(post(web_sso::AdminActor::NotConfigured), 403);
	LAPILLI_CHECK_EQ(post(web_sso::AdminActor::Missing), 401);
	LAPILLI_CHECK_EQ(post(web_sso::AdminActor::Mismatch), 403);
	LAPILLI_CHECK(f.sites.list().empty());
	const auto revoke = http::handle_federation_sites(deps, request("POST", "/v1/federation/sites/site-a/revoke"), context(web_sso::AdminActor::Missing));
	LAPILLI_CHECK_EQ(revoke->status, 401);
}

LAPILLI_TEST("失効すると照合が通らなくなり、つながっていれば切る。二度目は 404") {
	Fixture f;
	const auto deps = f.deps();
	const auto token = *f.sites.create("site-a", std::nullopt);
	f.now = 1700000100;
	const auto revoked = http::handle_federation_sites(deps, request("POST", "/v1/federation/sites/site-a/revoke"), context());
	LAPILLI_CHECK_EQ(revoked->status, 200);
	LAPILLI_CHECK_EQ(revoked->body, std::string(R"({"ok":true,"site_id":"site-a"})"));
	LAPILLI_CHECK(!f.sites.verify_token("site-a", token));
	LAPILLI_CHECK(f.disconnected == std::vector<std::string>{"site-a"});
	const auto row = f.sites.list().at(0);
	LAPILLI_CHECK_EQ(row.status, std::string("revoked"));
	LAPILLI_CHECK(row.revoked_at == std::optional<std::int64_t>(1700000100));
	const auto again = http::handle_federation_sites(deps, request("POST", "/v1/federation/sites/site-a/revoke"), context());
	LAPILLI_CHECK_EQ(again->status, 404);
	LAPILLI_CHECK_EQ(again->body, std::string(R"({"error":"site_not_found_or_already_revoked","site_id":"site-a"})"));
	LAPILLI_CHECK(f.disconnected.size() == 1);
}

LAPILLI_TEST("一覧はつながっているかと登録の列を返す") {
	Fixture f;
	const auto deps = f.deps();
	f.sites.create("site-b", std::nullopt);
	f.now = 1700000050;
	f.sites.create("site-a", std::string("A"));
	f.sites.touch_connected("site-a", std::string("1.2.3"), std::string("win32"));
	f.online = {"site-a"};
	const auto listed = http::handle_federation_sites(deps, request("GET", "/v1/federation"), context(web_sso::AdminActor::NotConfigured));
	LAPILLI_CHECK_EQ(listed->status, 200);
	const std::string kExpect = R"j({"listener_enabled":true,"sites":[)j"
		R"j({"site_id":"site-b","name":null,"status":"active","connection":"offline","connected_at":null,"last_seen_at":null,"last_connected_at":null,"site_version":null,"departments":[],"villa_pc_id":null,"created_at":1700000000,"revoked_at":null},)j"
		R"j({"site_id":"site-a","name":"A","status":"active","connection":"online","connected_at":1700000050,"last_seen_at":1700000050,"last_connected_at":1700000050,"site_version":"1.2.3","departments":[],"villa_pc_id":null,"created_at":1700000050,"revoked_at":null}]})j";
	LAPILLI_CHECK_EQ(listed->body, kExpect);
}

LAPILLI_TEST("一覧は管理者か公開側でない loopback だけ") {
	Fixture f;
	const auto deps = f.deps();
	LAPILLI_CHECK_EQ(http::handle_federation_sites(deps, request("GET", "/v1/federation", {}, "100.64.0.5"), context())->status, 403);
	auto tunnel = context();
	tunnel.public_side = true;
	LAPILLI_CHECK_EQ(http::handle_federation_sites(deps, request("GET", "/v1/federation"), tunnel)->status, 403);
	tunnel.viewer.is_admin = true;
	LAPILLI_CHECK_EQ(http::handle_federation_sites(deps, request("GET", "/v1/federation"), tunnel)->status, 200);
}

LAPILLI_TEST("Nexus 側へ移った口と tasks 以外の道") {
	Fixture f;
	const auto deps = f.deps();
	for (const std::string path : {"/v1/federation/listener", "/v1/federation/site", "/v1/federation/inquiries", "/v1/federation/sites/site-a/departments",
			"/v1/federation/sites/site-a/villa-pc", "/v1/federation/sites/site-a/projects", "/v1/federation/sites/site-a/config"}) {
		const auto response = http::handle_federation_sites(deps, request("PUT", path, "{}"), context());
		LAPILLI_CHECK_EQ(response->status, 404);
		LAPILLI_CHECK_EQ(body_of(*response)["error"].get<std::string>(), std::string("not_found"));
	}
	LAPILLI_CHECK(!http::handle_federation_sites(deps, request("GET", "/v1/federationx"), context()).has_value());
	LAPILLI_CHECK_EQ(http::handle_federation_sites(deps, request("GET", "/v1/federation/sites"), context())->status, 404);
	http::FederationSiteRouteDeps none;
	LAPILLI_CHECK_EQ(http::handle_federation_sites(none, request("POST", "/v1/federation/sites", R"({"site_id":"ab"})"), context())->status, 503);
}
