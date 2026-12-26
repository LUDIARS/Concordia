// Domain: service-chain
// サービス間の通信の設定・鍵・資格。C++ 版だけにある。
#include "chain/link_config.hpp"
#include "chain/service_token.hpp"
#include "fake_excubitor.hpp"

using namespace concordia;
using namespace concordia::chain;
using lapilli::Json;

namespace {

const std::string kHash(64, 'a');

std::expected<std::optional<LinkConfig>, std::string> read(std::map<std::string, std::string, std::less<>> values, const std::string& key = "test-key") {
	return read_link_config(config::MapEnv(std::move(values)), [&key](std::string_view name) -> std::optional<std::string> {
		if (name != "CONCORDIA_SERVICE_LINK_KEY" || key.empty()) return std::nullopt;
		return key;
	});
}

} // namespace

LAPILLI_TEST("通信は既定で閉じていて、鍵は閉じていても環境から消す") {
	bool taken = false;
	const auto off = read_link_config(config::MapEnv(), [&taken](std::string_view) -> std::optional<std::string> {
		taken = true;
		return "secret";
	});
	LAPILLI_CHECK(off && !*off);
	LAPILLI_CHECK(taken);
	LAPILLI_CHECK(read({{"CONCORDIA_SERVICE_LINK", "0"}}) && !*read({{"CONCORDIA_SERVICE_LINK", "0"}}));
}

LAPILLI_TEST("足りない設定と合わない設定は、名前だけの理由で断る") {
	const std::map<std::string, std::string, std::less<>> good{{"CONCORDIA_SERVICE_LINK", "1"}, {"CONCORDIA_SERVICE_LINK_TENANT", "ars"},
		{"CERNERE_URL", "https://cernere.example/"}, {"CONCORDIA_CERNERE_CLIENT_ID", "id"}, {"CONCORDIA_CERNERE_CLIENT_SECRET", "secret"},
		{"CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS", kHash + " , " + std::string(64, 'b')}, {"CONCORDIA_SERVICE_LINK_EXCUBITOR_URL", "wss://host.example:7443"}};
	const auto config = read(good);
	LAPILLI_CHECK(config && *config);
	LAPILLI_CHECK_EQ((*config)->tenant, std::string("ars"));
	LAPILLI_CHECK_EQ((*config)->credentials.cernere_url, std::string("https://cernere.example"));
	LAPILLI_CHECK_EQ((*config)->project, std::string("concordia"));
	LAPILLI_CHECK_EQ((*config)->excubitor_keys.size(), std::size_t{2});
	const auto broken = [&good](const std::string& name, const std::string& value) {
		auto values = good;
		values[name] = value;
		const auto result = read(values);
		LAPILLI_CHECK(!result);
		LAPILLI_CHECK(result.error().starts_with(name));
	};
	broken("CONCORDIA_SERVICE_LINK", "yes");
	broken("CERNERE_URL", "ftp://cernere.example");
	broken("CONCORDIA_SERVICE_LINK_TENANT", "a b");
	broken("CONCORDIA_SERVICE_LINK_PROJECT", "-x");
	broken("CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS", "");
	broken("CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS", std::string(64, 'A'));
	broken("CONCORDIA_SERVICE_LINK_EXCUBITOR_KEYS", kHash + "," + std::string(64, 'b') + "," + std::string(64, 'c'));
	broken("CONCORDIA_SERVICE_LINK_EXCUBITOR_URL", "ws://host.example");
	LAPILLI_CHECK(!read(good, ""));
	for (const char* name : {"CERNERE_URL", "CONCORDIA_CERNERE_CLIENT_ID", "CONCORDIA_CERNERE_CLIENT_SECRET"}) {
		auto values = good;
		values.erase(name);
		LAPILLI_CHECK_EQ(read(values).error(), "CONCORDIA_SERVICE_LINK=1 には " + std::string(name) + " が要る");
	}
}

LAPILLI_TEST("証明書は秘密鍵からその場で作り、作り直しても指紋は変わらない") {
	for (const char* type : {"EC", "ED25519"}) {
		const auto key = test::new_key(type);
		LAPILLI_CHECK_EQ(test::fingerprint(key), test::fingerprint(key));
		LAPILLI_CHECK(test::fingerprint(key) != test::fingerprint(test::new_key(type)));
	}
	LAPILLI_CHECK(!make_identity("not a key", "concordia"));
	LAPILLI_CHECK(!make_identity("", "concordia"));
}

LAPILLI_TEST("読めない鍵では始めず、理由に値を入れない") {
	LinkConfig config;
	config.private_key_pem = "SECRET-VALUE";
	const auto link = ServiceLink::start(config, {});
	LAPILLI_CHECK(!link);
	LAPILLI_CHECK(link.error().find("SECRET-VALUE") == std::string::npos);
}

LAPILLI_TEST("サービスの資格は使い回し、切れる 60 秒前と、断られた後に取り直す") {
	std::int64_t now = 1000000;
	int asked = 0;
	int status = 200;
	std::string body = R"({"tokenType":"service","accessToken":"t1","expiresIn":900})";
	ServiceToken token({"https://cernere.example", "id", "secret", "excubitor"},
		[&](const lapilli::http::ClientRequest& request) {
			++asked;
			LAPILLI_CHECK_EQ(request.url, std::string("https://cernere.example/api/auth/service-token"));
			const auto sent = lapilli::json::parse(request.body);
			LAPILLI_CHECK(sent == Json({{"client_id", "id"}, {"client_secret", "secret"}, {"target_project_key", "excubitor"}}));
			lapilli::http::ClientResponse response;
			response.status = status;
			response.body = body;
			return response;
		},
		[&now] { return now; });
	LAPILLI_CHECK_EQ(token.get(), std::string("t1"));
	now += 839 * 1000;
	LAPILLI_CHECK_EQ(token.get(), std::string("t1"));
	LAPILLI_CHECK_EQ(asked, 1);
	now += 1000;
	body = R"({"accessToken":"t2","expiresIn":900})";
	LAPILLI_CHECK_EQ(token.get(), std::string("t2"));
	token.drop();
	status = 401;
	LAPILLI_CHECK_EQ(token.get(), std::string());
	LAPILLI_CHECK_EQ(token.reason(), std::string("Cernere が資格を出さない (HTTP 401)"));
	status = 200;
	body = R"({"accessToken":"","expiresIn":900})";
	LAPILLI_CHECK_EQ(token.get(), std::string());
	LAPILLI_CHECK_EQ(asked, 4);
}

LAPILLI_TEST("JSON の写しは往復で変わらず、整数は整数のまま") {
	const Json value{{"a", {1, -2, 9007199254740991LL}}, {"b", true}, {"c", nullptr}, {"d", {{"e", "文字"}}}};
	LAPILLI_CHECK(from_portus(to_portus(value)) == value);
	LAPILLI_CHECK(from_portus(to_portus(value))["a"][2].is_number_integer());
}
