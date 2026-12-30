// Domain: management
// P9 の 5 段め (計画の決定 63): dots 専用の入口の設定・認証の失敗の数え方・Cloudflare Access の JWT の検証 (CC-MGMT-07・08)。
#include "http/management_remote.hpp"
#include "management/event_log.hpp"
#include "settings_support.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>

using namespace concordia;
using namespace concordia::test;

namespace {

constexpr std::int64_t kNow = 1798070400000;
const std::string kTeam = "https://team.cloudflareaccess.com";
const std::string kAud(64, 'a');

http::EnvRead env_reader(const Json& values) {
	return [values](const char* name) -> std::optional<std::string> {
		const auto it = values.find(name);
		return it == values.end() ? std::nullopt : std::optional(it->get<std::string>());
	};
}

std::string error_of(const Json& values) {
	try {
		(void)http::read_management_remote(env_reader(values), [] { return std::vector<std::string>{"10.0.0.1"}; });
		return "";
	} catch (const std::invalid_argument& error) {
		return error.what();
	}
}

struct RsaKey {
	std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{EVP_RSA_gen(2048), EVP_PKEY_free};

	std::string number(const char* name) const {
		BIGNUM* value = nullptr;
		EVP_PKEY_get_bn_param(key.get(), name, &value);
		std::string raw(static_cast<std::size_t>(BN_num_bytes(value)), '\0');
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		BN_bn2bin(value, reinterpret_cast<unsigned char*>(raw.data()));
		BN_free(value);
		return lapilli::crypto::base64url_encode(raw);
	}
	Json jwk(const std::string& kid) const { return Json{{"kid", kid}, {"kty", "RSA"}, {"n", number(OSSL_PKEY_PARAM_RSA_N)}, {"e", number(OSSL_PKEY_PARAM_RSA_E)}}; }
	std::string token(const Json& header, const Json& payload) const {
		const auto input = lapilli::crypto::base64url_encode(header.dump()) + "." + lapilli::crypto::base64url_encode(payload.dump());
		const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
		std::size_t size = 0;
		EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get());
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		const auto* data = reinterpret_cast<const unsigned char*>(input.data());
		EVP_DigestSign(ctx.get(), nullptr, &size, data, input.size());
		std::string signature(size, '\0');
		//NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): OpenSSL の口はバイトを unsigned char* で受ける (§C2.5)
		EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char*>(signature.data()), &size, data, input.size());
		signature.resize(size);
		return input + "." + lapilli::crypto::base64url_encode(signature);
	}
};

Json claims(const Json& over = Json::object()) {
	Json out{{"iss", kTeam}, {"aud", Json::array({kAud})}, {"exp", kNow / 1000 + 60}, {"nbf", kNow / 1000 - 60}, {"email", "a@example.test"}};
	out.update(over);
	return out;
}
const Json kHeader{{"alg", "RS256"}, {"kid", "k1"}};

lapilli::http::ServerRequest request_of(const std::string& target, const std::string& host = "100.64.0.1:12000", const std::string& remote = "100.64.0.9") {
	lapilli::http::ServerRequest request;
	request.method = "GET";
	request.path = target;
	request.remote_address = remote;
	request.headers.emplace_back("host", host);
	return request;
}

struct Entry {
	TempDb files;
	std::int64_t now = kNow;
	std::unique_ptr<management::Service> service;
	std::string token;

	Entry() {
		(void)management::EventLog(files.open());
		auto db = files.open();
		management::ensure_schema(db);
		management::ServicePorts ports;
		ports.now = [this] { return now; };
		ports.new_id = [] { return std::string("m1"); };
		ports.new_token = management::new_token;
		service = std::make_unique<management::Service>(std::move(db), std::move(ports));
		token = service->create_mission(Json{{"name", "n"}, {"project_codes", Json::array({"Cf"})}, {"goal", "g"}, {"allowed_kinds", Json::array({"fix"})}}).token;
	}
	http::ManagementRemoteApp app(http::ManagementRemoteConfig config, management::CfAccessVerifier::FetchKeys keys = {}) {
		return {*service, std::move(config), std::move(keys), [this] { return now; }};
	}
	lapilli::http::ServerRequest authorized(lapilli::http::ServerRequest request) const {
		request.headers.emplace_back("Authorization", "bearer " + token);
		return request;
	}
};

} // namespace

LAPILLI_TEST("入口の設定は既定で切、点けるときはポートが要る") {
	const auto none = [] { return std::vector<std::string>{}; };
	LAPILLI_CHECK(!http::read_management_remote(env_reader(Json::object()), none).has_value());
	LAPILLI_CHECK(!error_of(Json{{"CONCORDIA_MANAGEMENT_LISTEN", "1"}}).empty());
	for (const auto* port : {"0", "65536", "1.5", "x", ""}) LAPILLI_CHECK(!error_of(Json{{"CONCORDIA_MANAGEMENT_LISTEN", "1"}, {"CONCORDIA_MANAGEMENT_LISTEN_PORT", port}}).empty());
	const Json on{{"CONCORDIA_MANAGEMENT_LISTEN", "1"}, {"CONCORDIA_MANAGEMENT_LISTEN_PORT", "11222"}};
	const auto plain = http::read_management_remote(env_reader(on), none);
	LAPILLI_CHECK(plain && plain->host == "127.0.0.1" && plain->port == 11222 && !plain->public_host);
	auto tail = on;
	tail["CONCORDIA_MANAGEMENT_LISTEN_HOST"] = "Tailscale";
	LAPILLI_CHECK(error_of(tail).find("no Tailscale") != std::string::npos);
	const auto found = http::read_management_remote(env_reader(tail), [] { return std::vector<std::string>{"100.63.0.1", "100.128.0.1", "100.100.1.2"}; });
	LAPILLI_CHECK(found && found->host == "100.100.1.2");
}

LAPILLI_TEST("公開ホストの設定は専用の env を先に、無ければ Excubitor の注入から読む") {
	Json on{{"CONCORDIA_MANAGEMENT_LISTEN", "1"}, {"CONCORDIA_MANAGEMENT_LISTEN_PORT", "1"}, {"CONCORDIA_MANAGEMENT_PUBLIC_HOST", " Cdgd.Example.com "}};
	const auto read = [&] { return *http::read_management_remote(env_reader(on), [] { return std::vector<std::string>{}; }); };
	LAPILLI_CHECK(read().public_host == "cdgd.example.com" && !read().access);
	on["EXCUBITOR_SERVICE_CONFIG_JSON"] = Json{{"cloudflareAccess", Json{{"teamDomain", kTeam}, {"audience", kAud}}}}.dump();
	LAPILLI_CHECK(read().access && read().access->team_domain == kTeam);
	auto broken = on;
	broken["CONCORDIA_MANAGEMENT_CF_ACCESS_AUD"] = "zz";
	LAPILLI_CHECK(!error_of(broken).empty());
	broken["CONCORDIA_MANAGEMENT_CF_ACCESS_AUD"] = "";
	LAPILLI_CHECK(!error_of(broken).empty());	//片方だけ
	broken = on;
	broken["CONCORDIA_MANAGEMENT_CF_ACCESS_TEAM_DOMAIN"] = "https://team.example.com/path";
	LAPILLI_CHECK(!error_of(broken).empty());
	broken = on;
	broken["EXCUBITOR_SERVICE_CONFIG_JSON"] = "{";
	LAPILLI_CHECK(!error_of(broken).empty());
	broken = on;
	broken["CONCORDIA_MANAGEMENT_PUBLIC_HOST"] = "localhost";
	LAPILLI_CHECK(!error_of(broken).empty());
}

LAPILLI_TEST("専用の入口は dots の操作だけを通し、失敗が続く接続元を止める") {
	Entry entry;
	auto app = entry.app({});
	LAPILLI_CHECK_EQ(app.handle(entry.authorized(request_of("/v1/management/context"))).status, 200);
	for (const auto* target : {"/v1/admin/management/missions", "/v1/management/events", "/v1/management", "/v1/autonomous-loop/circuit-breaker", "/healthz"}) {
		LAPILLI_CHECK_EQ(app.handle(entry.authorized(request_of(target))).status, 404);
	}
	auto outcome = entry.authorized(request_of("/v1/management/requests/x/outcome"));
	outcome.method = "POST";
	LAPILLI_CHECK_EQ(app.handle(outcome).status, 404);
	auto large = entry.authorized(request_of("/v1/management/decisions"));
	large.method = "POST";
	large.body.assign(65 * 1024, 'x');
	LAPILLI_CHECK_EQ(app.handle(large).status, 413);
	for (int i = 0; i < 5; ++i) LAPILLI_CHECK_EQ(app.handle(request_of("/v1/management/context")).status, 401);
	LAPILLI_CHECK_EQ(app.handle(entry.authorized(request_of("/v1/management/context"))).status, 429);
	LAPILLI_CHECK_EQ(app.handle(entry.authorized(request_of("/v1/management/context", "h", "100.64.0.10"))).status, 200);
	entry.now += 60001;
	LAPILLI_CHECK_EQ(app.handle(entry.authorized(request_of("/v1/management/context"))).status, 200);
}

LAPILLI_TEST("公開ホスト宛ては Access の JWT を確かめられた物だけ通す") {
	Entry entry;
	http::ManagementRemoteConfig config;
	config.public_host = "cdgd.example.com";
	auto closed = entry.app(config);
	const auto outside = [&] { return entry.authorized(request_of("/v1/management/context", "CDGD.example.com:443")); };
	LAPILLI_CHECK_EQ(closed.handle(outside()).status, 403);	//Access の設定が無い間は全部断る
	LAPILLI_CHECK_EQ(closed.handle(entry.authorized(request_of("/v1/management/context"))).status, 200);
	config.access = management::CfAccessConfig{.team_domain = kTeam, .audience = kAud};
	const RsaKey key;
	auto open = entry.app(config, [&](const std::string&) { return Json{{"keys", Json::array({key.jwk("k1")})}}; });
	LAPILLI_CHECK_EQ(open.handle(outside()).status, 403);
	auto signed_request = outside();
	signed_request.headers.emplace_back("Cf-Access-Jwt-Assertion", key.token(kHeader, claims()));
	LAPILLI_CHECK_EQ(open.handle(signed_request).status, 200);
}

LAPILLI_TEST("JWT は署名・発行元・宛先・期限を確かめる") {
	const RsaKey key;
	const RsaKey other;
	std::int64_t now = kNow;
	int fetched = 0;
	Json keys = Json::array({key.jwk("k1")});
	management::CfAccessVerifier verifier({kTeam, kAud}, [&](const std::string& url) {
		LAPILLI_CHECK_EQ(url, kTeam + "/cdn-cgi/access/certs");
		++fetched;
		if (keys.is_null()) throw std::runtime_error("down");
		return Json{{"keys", keys}};
	}, [&] { return now; });
	LAPILLI_CHECK(verifier.verify(key.token(kHeader, claims())));
	LAPILLI_CHECK(verifier.verify(key.token(kHeader, claims(Json{{"aud", kAud}}))));
	const auto refused = [&](const std::string& token) { return !verifier.verify(token); };
	LAPILLI_CHECK(refused(""));
	LAPILLI_CHECK(refused("a.b.c"));
	LAPILLI_CHECK(refused(other.token(kHeader, claims())));
	LAPILLI_CHECK(refused(key.token(Json{{"alg", "none"}, {"kid", "k1"}}, claims())));
	LAPILLI_CHECK(refused(key.token(Json{{"alg", "RS256"}}, claims())));
	LAPILLI_CHECK(refused(key.token(kHeader, claims(Json{{"iss", "https://x.cloudflareaccess.com"}}))));
	LAPILLI_CHECK(refused(key.token(kHeader, claims(Json{{"aud", "b"}}))));
	LAPILLI_CHECK(refused(key.token(kHeader, claims(Json{{"exp", kNow / 1000}}))));
	LAPILLI_CHECK(refused(key.token(kHeader, claims(Json{{"exp", nullptr}}))));
	LAPILLI_CHECK(refused(key.token(kHeader, claims(Json{{"nbf", kNow / 1000 + 5}}))));
	LAPILLI_CHECK(refused(key.token(kHeader, claims()) + std::string(9000, 'A')));
	LAPILLI_CHECK_EQ(fetched, 1);
	//知らない鍵は 1 分おきに取り直す
	const Json second{{"alg", "RS256"}, {"kid", "k2"}};
	keys = Json::array({other.jwk("k2")});
	LAPILLI_CHECK(refused(other.token(second, claims())));
	now += 60001;
	const Json fresh = claims(Json{{"exp", kNow / 1000 + 6000}});
	LAPILLI_CHECK(verifier.verify(other.token(second, fresh)));
	LAPILLI_CHECK_EQ(fetched, 2);
	//取れなくても前の鍵で続ける
	keys = nullptr;
	now += 11 * 60000;
	LAPILLI_CHECK(verifier.verify(other.token(second, fresh)));
	LAPILLI_CHECK_EQ(fetched, 3);
}
