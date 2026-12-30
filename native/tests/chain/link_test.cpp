// Domain: service-chain
// サービス間の通信の設定と、Cernere の一覧での相手の確かめ方。C++ 版だけにある。
#include "chain/link_config.hpp"
#include "chain/runtime.hpp"
#include "fake_cernere.hpp"
#include "fake_excubitor.hpp"

#include <chrono>
#include <functional>
#include <future>
#include <mutex>
#include <thread>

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

//Cernere と Excubitor。Excubitor も、Cernere の一覧と資格だけで相手を確かめる
struct Parties {
	test::FakeCernere cernere;
	portus::ServiceTrust excubitor_trust{kExcubitorService, {.service = kCernereService, .keys = {test::fingerprint(cernere.own_key)}}};
	test::FakeExcubitor excubitor;

	Parties() {
		cernere.enroll("concordia", excubitor.caller_key);
		cernere.enroll("excubitor", excubitor.own_key);
		excubitor.trust = &excubitor_trust;
	}
	//Excubitor が一覧を受け取った
	void trust() { LAPILLI_CHECK(excubitor_trust.replace(portus::parse_service_register(cernere.register_of(kExcubitorService)).value())); }
	void open() {
		trust();
		cernere.open();
		excubitor.open();
	}
	LinkConfig config() const {
		LinkConfig out;
		out.private_key_pem = excubitor.caller_key;
		out.client_id = "id";
		out.client_secret = "secret";
		out.tenant = "test-tenant";
		out.cernere_keys = {test::fingerprint(cernere.own_key)};
		out.cernere.local_name = cernere.local_name;
		out.excubitor.local_name = excubitor.local_name;
		return out;
	}
};

//必ず起きることを待つ
bool eventually(const std::function<bool()>& happened) {
	for (const auto until = std::chrono::steady_clock::now() + test::kUntilItComes; std::chrono::steady_clock::now() < until;) {
		if (happened()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return false;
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
		{"CONCORDIA_CERNERE_CLIENT_ID", "id"}, {"CONCORDIA_CERNERE_CLIENT_SECRET", "secret"},
		{"CONCORDIA_SERVICE_LINK_CERNERE_KEYS", kHash + " , " + std::string(64, 'b')}, {"CONCORDIA_SERVICE_LINK_CERNERE_URL", "wss://auth.example:7444"},
		{"CONCORDIA_SERVICE_LINK_EXCUBITOR_URL", "wss://host.example:7443"}};
	const auto config = read(good);
	LAPILLI_CHECK(config && *config);
	LAPILLI_CHECK_EQ((*config)->tenant, std::string("ars"));
	LAPILLI_CHECK_EQ((*config)->cernere.url, std::string("wss://auth.example:7444"));
	LAPILLI_CHECK_EQ((*config)->excubitor.url, std::string("wss://host.example:7443"));
	LAPILLI_CHECK_EQ((*config)->project, std::string("concordia"));
	LAPILLI_CHECK_EQ((*config)->cernere_keys.size(), std::size_t{2});
	const auto broken = [&good](const std::string& name, const std::string& value) {
		auto values = good;
		values[name] = value;
		const auto result = read(values);
		LAPILLI_CHECK(!result);
		LAPILLI_CHECK(result.error().starts_with(name));
	};
	broken("CONCORDIA_SERVICE_LINK", "yes");
	broken("CONCORDIA_SERVICE_LINK_CERNERE_URL", "https://auth.example");
	broken("CONCORDIA_SERVICE_LINK_TENANT", "a b");
	broken("CONCORDIA_SERVICE_LINK_PROJECT", "-x");
	broken("CONCORDIA_SERVICE_LINK_CERNERE_KEYS", "");
	broken("CONCORDIA_SERVICE_LINK_CERNERE_KEYS", std::string(64, 'A'));
	broken("CONCORDIA_SERVICE_LINK_CERNERE_KEYS", kHash + "," + std::string(64, 'b') + "," + std::string(64, 'c'));
	broken("CONCORDIA_SERVICE_LINK_EXCUBITOR_URL", "ws://host.example");
	broken("CONCORDIA_SERVICE_LINK_REVISOR", "yes");
	broken("CONCORDIA_SERVICE_LINK_REVISOR_URL", "https://host.example");
	//Revisor に頼むのは、別に入れたときだけ
	LAPILLI_CHECK(!(*config)->revisor);
	auto with_revisor = good;
	with_revisor["CONCORDIA_SERVICE_LINK_REVISOR"] = "1";
	LAPILLI_CHECK((*read(with_revisor))->revisor && (*read(with_revisor))->revisor->url.empty());
	//委託を受けるのも同じ
	broken("CONCORDIA_SERVICE_LINK_DELEGATION", "on");
	LAPILLI_CHECK(!(*config)->delegation);
	auto with_delegation = good;
	with_delegation["CONCORDIA_SERVICE_LINK_DELEGATION"] = "1";
	LAPILLI_CHECK((*read(with_delegation))->delegation);
	//Actio を呼ぶのも同じ
	broken("CONCORDIA_SERVICE_LINK_ACTIO", "true");
	LAPILLI_CHECK(!(*config)->actio);
	auto with_actio = good;
	with_actio["CONCORDIA_SERVICE_LINK_ACTIO"] = "1";
	LAPILLI_CHECK((*read(with_actio))->actio.has_value());
	//計算の仕事を頼むのも同じ。Excubitor が別の PC なら、受けてもらえないので始めない
	broken("CONCORDIA_SERVICE_LINK_COMPUTE", "yes");
	broken("CONCORDIA_SERVICE_LINK_COMPUTE", "1");
	LAPILLI_CHECK(!(*config)->compute);
	auto with_compute = good;
	with_compute["CONCORDIA_SERVICE_LINK_COMPUTE"] = "1";
	with_compute.erase("CONCORDIA_SERVICE_LINK_EXCUBITOR_URL");
	LAPILLI_CHECK((*read(with_compute))->compute);
	//Memoria を呼ぶのも同じ。別の PC の Memoria は受けない
	broken("CONCORDIA_SERVICE_LINK_MEMORIA", "on");
	LAPILLI_CHECK(!(*config)->memoria);
	auto with_memoria = good;
	with_memoria["CONCORDIA_SERVICE_LINK_MEMORIA"] = "1";
	LAPILLI_CHECK((*read(with_memoria))->memoria.has_value());
	with_memoria["CONCORDIA_MEMORIA_URL"] = "http://localhost:5180";
	LAPILLI_CHECK((*read(with_memoria))->memoria.has_value());
	with_memoria["CONCORDIA_MEMORIA_URL"] = "https://memoria.example";
	LAPILLI_CHECK(read(with_memoria).error().starts_with("CONCORDIA_SERVICE_LINK_MEMORIA"));
	LAPILLI_CHECK(!read(good, ""));
	for (const char* name : {"CONCORDIA_CERNERE_CLIENT_ID", "CONCORDIA_CERNERE_CLIENT_SECRET"}) {
		auto values = good;
		values.erase(name);
		LAPILLI_CHECK_EQ(read(values).error(), "CONCORDIA_SERVICE_LINK=1 には " + std::string(name) + " が要る");
	}
}

LAPILLI_TEST("読めない鍵と Ed25519 でない鍵では始めず、理由に値を入れない") {
	LinkConfig config;
	config.client_id = "id";
	config.client_secret = "secret";
	config.cernere_keys = {kHash};
	for (const auto& key : {std::string("SECRET-VALUE"), test::new_key("EC")}) {
		config.private_key_pem = key;
		const auto link = ServiceLink::start(config, {});
		LAPILLI_CHECK(!link);
		LAPILLI_CHECK_EQ(link.error(), std::string("CONCORDIA_SERVICE_LINK_KEY を Ed25519 の秘密鍵として読めない"));
	}
}

LAPILLI_TEST("Cernere の一覧と資格で、Excubitor に仕事を頼める") {
	Parties parties;
	parties.cernere.allow("concordia", "excubitor");
	parties.open();
	auto db = lapilli::sqlite::Database::open(":memory:", {.create = true});
	std::vector<std::string> log;
	std::mutex mutex;
	auto runtime = std::move(*Runtime::start(parties.config(), std::move(db), [&](const std::string& message) {
		const std::lock_guard lock(mutex);
		log.push_back(message);
	}, {}));
	LAPILLI_CHECK(runtime->revisor() == nullptr);
	LAPILLI_CHECK(runtime->delegations() == nullptr);
	LAPILLI_CHECK(runtime->actio() == nullptr);
	auto& work = runtime->excubitor();
	const auto run = work.open(excubitor::kCheckoutDeployWork, Json::object());
	auto result = std::async(std::launch::async,
		[&] { return work.operate(run, {.step = "restart", .code = "actio", .action = excubitor::ServiceAction::restart, .built = true}); });
	const auto order = parties.excubitor.order(0);
	LAPILLI_CHECK_EQ(order["target"]["pin"]["subject"].get<std::string>(), std::string("service.restart"));
	parties.excubitor.succeed(order, "restarted");
	LAPILLI_CHECK(result.get().end == excubitor::WorkEnd::succeeded);
	runtime->stop();
	//資格も鍵もログに出さない
	const std::lock_guard lock(mutex);
	for (const auto& line : log) LAPILLI_CHECK(line.find("v4.public") == std::string::npos && line.find("secret") == std::string::npos);
}

LAPILLI_TEST("一覧で認めていない相手とは話さず、認めたらすぐ、外したらすぐに効く") {
	Parties parties;
	parties.open();
	const auto link = std::move(*ServiceLink::start(parties.config(), {}));
	LAPILLI_CHECK(eventually([&] { return parties.cernere.opened() == 1; }));
	LAPILLI_CHECK(link->service_auth(kExcubitorService).empty());
	parties.cernere.allow("concordia", "excubitor");
	parties.trust();
	std::string auth;
	LAPILLI_CHECK(eventually([&] { return !(auth = link->service_auth(kExcubitorService)).empty(); }));
	LAPILLI_CHECK_EQ(link->service_auth(kExcubitorService), auth);
	const auto excubitor = link->peer(kExcubitorService, parties.config().excubitor);
	const auto describe = [&] {
		return excubitor.call({.operation = kDescribe,
										  .contract_version = kOperationsVersion,
										  .service_auth = auth,
										  .subject_auth = {},
										  .params = portus::cbor_encode(to_portus(describe_params("t", "p", "c", "excubitor"))).bytes.value()},
			std::chrono::seconds(5));
	};
	LAPILLI_CHECK(describe().body.has_value());
	LAPILLI_CHECK(excubitor.route().has_value());
	//相手に断られたら、取り直す
	link->forget_auth(kExcubitorService);
	LAPILLI_CHECK(link->service_auth(kExcubitorService) != auth);
	parties.cernere.allow("concordia", "excubitor", false);
	LAPILLI_CHECK(eventually([&] { return !excubitor.route().has_value(); }));
	LAPILLI_CHECK(!describe().body.has_value());
	LAPILLI_CHECK(link->service_auth(kExcubitorService).empty());
}

LAPILLI_TEST("Cernere が居なければ資格は空で、止めるのを待たせない") {
	Parties parties;
	const auto link = std::move(*ServiceLink::start(parties.config(), {}));
	LAPILLI_CHECK(link->service_auth(kExcubitorService).empty());
	const auto began = std::chrono::steady_clock::now();
	link->stop();
	LAPILLI_CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(5));
}

LAPILLI_TEST("JSON の写しは往復で変わらず、整数は整数のまま") {
	const Json value{{"a", {1, -2, 9007199254740991LL}}, {"b", true}, {"c", nullptr}, {"d", {{"e", "文字"}}}};
	LAPILLI_CHECK(from_portus(to_portus(value)) == value);
	LAPILLI_CHECK(from_portus(to_portus(value))["a"][2].is_number_integer());
}
