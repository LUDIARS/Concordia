// Domain: federation-join
// 接続の申請の試験で使う組: 本物の登録簿・申請の控え・連合の口・申請の口。つなぐのは 127.0.0.1 の平文 (TLS は入り口が終わらせる)。
#pragma once
#include "federation_join/runtime.hpp"
#include "settings_support.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/http/client.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace concordia::test {

using namespace concordia::federation_join;
using lapilli::Json;

inline constexpr std::int64_t kJoinStart = 1798761600000;
inline const std::string kScreenHost = "cc.example";

inline std::uint16_t free_port() {
	lapilli::http::Server probe({}, [](lapilli::http::ServerRequest&&, const lapilli::http::Responder&) {});
	return probe.listen();
}

//申請する側が持つ物
struct Applicant {
	std::string site = "dots-cloud";
	std::string name = "dots のクラウド";
	std::string poll_key = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	std::string claim_key = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	std::string claim_id = lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(16));

	static std::string challenge(const std::string& key) { return lapilli::crypto::base64url_encode(lapilli::crypto::sha256_raw(key)); }
	[[nodiscard]] Ask ask() const { return {.site_id = site, .name = name, .platform = "linux", .version = "test", .poll_challenge = challenge(poll_key), .claim_challenge = challenge(claim_key)}; }
	[[nodiscard]] Json body() const { return {{"contract", kContract}, {"siteId", site}, {"name", name}, {"platform", "linux"}, {"version", "test"}, {"scope", "connect"}, {"pollChallenge", challenge(poll_key)}, {"claimChallenge", challenge(claim_key)}}; }
};

struct Told {
	int status = 0;
	Json body;
	lapilli::http::Headers headers;
	[[nodiscard]] std::string error() const { return body.is_object() ? body.value("error", "") : ""; }
};

struct JoinWorld {
	TempDb data;
	std::atomic<std::int64_t> now = kJoinStart;
	std::atomic<int> next_id = 1;
	std::mutex mutex;
	std::vector<std::string> logs;
	std::vector<std::string> cut;	//切った拠点
	std::uint16_t port = free_port();
	std::uint16_t ws_port = free_port();
	std::string base = "http://127.0.0.1:" + std::to_string(port);
	std::string organization;
	std::function<bool(const std::string&)> is_owner;	//本人だけに許す時
	std::unique_ptr<federation::FederationRuntime> federation;
	std::unique_ptr<Runtime> runtime;
	std::uint16_t inside_port = 0;	//tailnet の側の口

	explicit JoinWorld(std::string org = {}, std::function<bool(const std::string&)> owner = {}) : organization(std::move(org)), is_owner(std::move(owner)) { open(); }
	~JoinWorld() { close(); }
	void log(const std::string& line) {
		const std::lock_guard lock(mutex);
		logs.push_back(line);
	}
	void open() {
		federation::FederationEnv env;
		env.port = 0;
		federation = std::make_unique<federation::FederationRuntime>(env, std::make_unique<federation::SitesRepo>(data.open(), shared::SecretBox(std::string(32, '\x07')), [this] { return now.load() / 1000; }),
			[this](const std::string& line) { log(line); }, "test");
		runtime = std::make_unique<Runtime>(data.open(), JoinConfig{.url = *worker_gate::parse_gate_url(base), .port = port, .ws_port = ws_port, .organization = organization},
			Runtime::Parts{.federation = federation.get(), .public_host = kScreenHost, .is_owner = is_owner,
				.disconnect = [this](const std::string& site) {
					{
						const std::lock_guard lock(mutex);
						cut.push_back(site);
					}
					federation->disconnect_site(site);
				},
				.clock = {[this] { return now.load(); }, [this] { return std::to_string(next_id++); }}, .log = [this](const std::string& line) { log(line); }});
	}
	void start() {
		inside_port = federation->start();
		runtime->start();
	}
	void close() {
		if (runtime) runtime->stop();
		if (federation) federation->stop();
		runtime.reset();
		federation.reset();
	}
	Book& book() { return runtime->book(); }
	federation::SitesRepo& sites() { return federation->sites(); }

	//公開の口へ。Host は入り口が渡す公開の名前
	Told post(const std::string& verb, Json body, const lapilli::http::Headers& more = {}, const std::string& peer = "127.0.0.1") const {
		lapilli::http::ServerRequest request;
		request.method = "POST";
		request.path = request.target = "/federation/join" + (verb.empty() ? "" : "/" + verb);
		if (!body.contains("contract")) body["contract"] = kContract;
		request.body = lapilli::json::stringify(body);
		request.headers = {{"host", "127.0.0.1:" + std::to_string(port)}, {"content-type", "application/json"}};
		if (!lapilli::http::header_value(more, "cf-connecting-ip")) request.headers.emplace_back("cf-connecting-ip", "192.0.2.1");
		request.headers.insert(request.headers.end(), more.begin(), more.end());
		request.remote_address = peer;
		const auto response = runtime->gate().handle(request);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json()), response.headers};
	}
	Told status(const std::string& id, const std::string& key) const { return post("status", {{"join", id}, {"pollKey", key}}); }
	Told claim(const std::string& id, const std::string& key, const std::string& claim_id) const { return post("claim", {{"join", id}, {"claimKey", key}, {"claimId", claim_id}}); }

	static http::RequestContext signed_in(const std::string& user, const std::string& org = "org") {
		http::RequestContext context;
		context.public_side = true;
		context.viewer.user_id = user;
		context.viewer.is_admin = true;
		context.web_identity = web_sso::EnterpriseSession{.user_id = user, .project_key = "cc", .organization_id = org, .organization_role = "owner"};
		return context;
	}
	static lapilli::http::Headers from_screen() { return {{"origin", "https://" + kScreenHost}, {"sec-fetch-site", "same-origin"}}; }
	Told screen(const std::string& method, const std::string& path, const Json& body, const http::RequestContext& context, const lapilli::http::Headers& more = from_screen(), const std::string& remote = "203.0.113.9") const {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = request.target = path;
		if (method == "POST") request.body = lapilli::json::stringify(body);
		request.headers = {{"host", kScreenHost}};
		request.headers.insert(request.headers.end(), more.begin(), more.end());
		request.remote_address = remote;
		const auto response = runtime->screens().handle(request, context);
		return {response.status, lapilli::json::try_parse(response.body).value_or(Json(response.body)), response.headers};
	}
	Told decide(const std::string& id, const std::string& verb, const Json& body = Json::object(), const std::string& user = "owner-1") const { return screen("POST", "/v1/admin/federation-joins/" + id + "/" + verb, body, signed_in(user)); }
	Json row(const std::string& id) const {
		const auto view = screen("GET", "/v1/admin/federation-joins", {}, signed_in("owner-1")).body;
		for (const auto& join : view.at("joins")) {
			if (join.at("id") == id) return join;
		}
		return {};
	}
	//申請して、人が認め、受け取るまで
	std::string joined(const Applicant& who) {
		const auto join = book().apply(who.ask()).value();
		LAPILLI_CHECK(book().approve(join.id, join.code, "owner-1").has_value());
		return book().claim(join.id, who.claim_key, who.claim_id).value().token;
	}
};

} // namespace concordia::test
