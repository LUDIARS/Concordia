// Domain: observability
// P7a: Excubitor の読み口 (TS 版 src/excubitor/client.ts・service-port.ts・pr/revisor-endpoint.ts の場合を写す)
// 通信は差し替えた fetch で見る (テストで port を開けない)。本物の HTTP は smoke で偽の Excubitor を立てて見る
#include "excubitor/client.hpp"
#include "excubitor/service_port.hpp"
#include "gen5/excubitor_services.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <map>

using namespace concordia;
using namespace concordia::excubitor;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::json::Json;

namespace {

struct FakeExcubitor {
	std::vector<ClientRequest> seen;
	std::map<std::string, ClientResponse> answers;	//URL ごとの答え。無ければ 404
	bool unreachable = false;

	Fetch fetch() {
		return [this](const ClientRequest& request) {
			seen.push_back(request);
			if (unreachable) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "connect ECONNREFUSED 127.0.0.1:17332");
			const auto it = answers.find(request.url);
			if (it != answers.end()) return it->second;
			ClientResponse missing;
			missing.status = 404;
			missing.body = "{\"error\":\"not_found\"}";
			return missing;
		};
	}
};

ClientResponse ok(std::string body) {
	ClientResponse r;
	r.status = 200;
	r.body = std::move(body);
	return r;
}

std::optional<std::string> header(const ClientRequest& request, const std::string& name) {
	for (const auto& [key, value] : request.headers) {
		if (key == name) return value;
	}
	return std::nullopt;
}

} // namespace

LAPILLI_TEST("parse_service: code は文字列必須・port は 1..65535 の整数だけ・catalog の port と cwd") {
	const auto s = parse_service(lapilli::json::parse(
		R"({"code":"revisor","name":"Revisor","state":"running","port":4240.0,"catalog_snapshot":{"port":"x","cwd":"E:/r"}})"));
	LAPILLI_CHECK_EQ(s.code, std::string("revisor"));
	LAPILLI_CHECK(s.name == std::optional<std::string>("Revisor"));
	LAPILLI_CHECK_EQ(s.state, std::string("running"));
	LAPILLI_CHECK(s.port == std::optional<int>(4240));
	LAPILLI_CHECK(s.has_catalog);
	LAPILLI_CHECK(s.catalog_port_declared);
	LAPILLI_CHECK(!s.catalog_port.has_value());
	LAPILLI_CHECK(s.catalog_cwd == std::optional<std::string>("E:/r"));
	LAPILLI_CHECK_THROWS_AS(parse_service(lapilli::json::parse(R"({"code":1})")), ExcubitorError);
	LAPILLI_CHECK_THROWS_AS(parse_service(lapilli::json::parse(R"("revisor")")), ExcubitorError);
	const auto bare = parse_service(lapilli::json::parse(R"({"code":"a","port":65536})"));
	LAPILLI_CHECK(!bare.port.has_value());
	LAPILLI_CHECK(!bare.has_catalog);
}

LAPILLI_TEST("parse_services: services が無い・null は空、配列でなければ失敗") {
	LAPILLI_CHECK(parse_services(std::string("{}")).empty());
	LAPILLI_CHECK(parse_services(std::string(R"({"services":null})")).empty());
	LAPILLI_CHECK_EQ(parse_services(std::string(R"({"services":[{"code":"a"},{"code":"b","state":"stopped"}]})")).size(), std::size_t{2});
	LAPILLI_CHECK_THROWS_AS(parse_services(std::string(R"({"services":{}})")), ExcubitorError);
	LAPILLI_CHECK_THROWS_AS(parse_services(std::string("[]")), ExcubitorError);
	LAPILLI_CHECK_THROWS_AS(parse_services(std::string("not json")), ExcubitorError);
	//gen5 の読み口も同じ解釈を使う
	const auto gen5 = gen5::parse_excubitor_services(R"({"services":[{"code":"cc","name":"Concordia","state":"running"}]})");
	LAPILLI_CHECK_EQ(gen5.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(gen5[0].code, std::string("cc"));
	LAPILLI_CHECK_EQ(gen5[0].state, std::string("running"));
}

LAPILLI_TEST("ExcubitorClient: 一覧・1 件 (404 は無し)・code の符号化・ヘッダー") {
	FakeExcubitor fake;
	fake.answers["http://127.0.0.1:17332/api/v1/services"] = ok(R"({"services":[{"code":"revisor","port":4240}]})");
	fake.answers["http://127.0.0.1:17332/api/v1/services/a%2Fb%20c"] = ok(R"({"code":"a/b c","catalog_snapshot":{"port":5001}})");
	const ExcubitorClient client("http://127.0.0.1:17332///", 1500, fake.fetch());
	LAPILLI_CHECK_EQ(client.base_url(), std::string("http://127.0.0.1:17332"));
	const auto services = client.list_services();
	LAPILLI_CHECK_EQ(services.size(), std::size_t{1});
	LAPILLI_CHECK(resolve_service_port(services[0]) == std::optional<int>(4240));
	const auto found = client.find_service("a/b c");
	LAPILLI_CHECK(found.has_value());
	LAPILLI_CHECK(resolve_service_port(found) == std::optional<int>(5001));
	LAPILLI_CHECK(!client.find_service("missing").has_value());
	LAPILLI_CHECK_EQ(fake.seen.size(), std::size_t{3});
	const auto& first = fake.seen[0];
	LAPILLI_CHECK_EQ(first.method, std::string("GET"));
	LAPILLI_CHECK(header(first, "content-type") == std::optional<std::string>("application/json"));
	LAPILLI_CHECK(header(first, "x-concordia-actor") == std::optional<std::string>("concordia"));
	LAPILLI_CHECK(header(first, "x-excubitor-actor") == std::optional<std::string>("concordia"));
	LAPILLI_CHECK(first.redirect == lapilli::http::RedirectMode::error);
	LAPILLI_CHECK(first.timeout == std::chrono::milliseconds(1500));
}

LAPILLI_TEST("ExcubitorClient: 2xx 以外・届かない・JSON でないは ExcubitorError (接続の詳細は載せない)") {
	FakeExcubitor fake;
	ClientResponse broken;
	broken.status = 500;
	fake.answers["http://x/api/v1/services"] = broken;
	fake.answers["http://x/api/v1/services/bad"] = ok("<html>");
	const ExcubitorClient client("http://x", 1000, fake.fetch());
	LAPILLI_CHECK_THROWS_AS(client.list_services(), ExcubitorError);
	LAPILLI_CHECK_THROWS_AS(client.find_service("bad"), ExcubitorError);
	fake.unreachable = true;
	try {
		(void)client.list_services();
		LAPILLI_CHECK(false);
	} catch (const ExcubitorError& error) {
		const std::string message = error.what();
		LAPILLI_CHECK(message.find("ECONNREFUSED") == std::string::npos);
		LAPILLI_CHECK(message.find("unreachable") != std::string::npos);
	}
}

LAPILLI_TEST("ExcubitorClient: 起動・停止の失敗は、502 と 503 でも結果として読む。読めない答えだけを投げる") {
	FakeExcubitor fake;
	const ExcubitorClient client("http://x", 1000, fake.fetch());
	const auto answer = [&fake](int status, const char* body) {
		ClientResponse response;
		response.status = status;
		response.body = body;
		fake.answers["http://x/api/v1/services/rv/control"] = response;
	};
	answer(200, R"({"ok":true,"stderr":""})");
	LAPILLI_CHECK(client.control("rv", ServiceAction::start, kConfirmEntry).ok);
	LAPILLI_CHECK(header(fake.seen.back(), "x-excubitor-actor") == std::optional<std::string>("concordia:person:confirm"));
	//ビルドの上限 (30 分) より長く待つ
	LAPILLI_CHECK(fake.seen.back().timeout > std::chrono::minutes(30));
	answer(502, R"({"ok":false,"stderr":"port in use","exit_code":-1})");
	auto result = client.control("rv", ServiceAction::start, kConfirmEntry);
	LAPILLI_CHECK(!result.ok);
	LAPILLI_CHECK_EQ(result.stderr_text.value_or(""), std::string("port in use"));
	answer(503, R"({"ok":false,"error":"local_control_unavailable","message":"no supervisor"})");
	result = client.control("rv", ServiceAction::stop, kConfirmEntry);
	LAPILLI_CHECK(!result.ok);
	LAPILLI_CHECK_EQ(result.stderr_text.value_or(""), std::string("no supervisor"));
	for (const auto& [status, body] : {std::pair{502, "<html>"}, std::pair{500, R"({"ok":false})"}, std::pair{404, "{}"}, std::pair{200, "?"}}) {
		answer(status, body);
		LAPILLI_CHECK_THROWS_AS(client.control("rv", ServiceAction::start, kConfirmEntry), ExcubitorError);
	}
}

LAPILLI_TEST("ExcubitorClient: liveness の最後の ok と topology の env") {
	FakeExcubitor fake;
	fake.answers["http://x/api/v1/services/rv/liveness?window_min=5"] = ok(R"({"series":[{"ok":0},{"ok":1}]})");
	fake.answers["http://x/api/v1/services/dead/liveness?window_min=3"] = ok(R"({"series":[{"ok":1},{"ok":0}]})");
	fake.answers["http://x/api/v1/services/none/liveness?window_min=5"] = ok(R"({"series":[]})");
	fake.answers["http://x/api/v1/topology"] = ok(R"({"env":{"REVISOR_URL":"http://h:1","N":1}})");
	const ExcubitorClient client("http://x", 1000, fake.fetch());
	LAPILLI_CHECK(client.is_alive("rv") == std::optional<bool>(true));
	LAPILLI_CHECK(client.is_alive("dead", 3) == std::optional<bool>(false));
	LAPILLI_CHECK(!client.is_alive("none").has_value());
	fake.answers["http://x/api/v1/services/at/liveness?window_min=5"] = ok(R"({"series":[{"t":1,"ok":0},{"t":1797217200000,"ok":1}]})");
	LAPILLI_CHECK_EQ(client.last_liveness("at")->at_ms, std::int64_t{1797217200000});
	LAPILLI_CHECK(client.topology_value("REVISOR_URL", 500) == std::optional<std::string>("http://h:1"));
	LAPILLI_CHECK(!client.topology_value("N", 500).has_value());
	LAPILLI_CHECK(!client.topology_value("MISSING", 500).has_value());
}

LAPILLI_TEST("excubitor_base_url: CONCORDIA_EXCUBITOR_URL → EXCUBITOR_URL → 既定") {
	std::map<std::string, std::string> env;
	const auto read = [&](const char* name) -> std::optional<std::string> {
		const auto it = env.find(name);
		if (it == env.end()) return std::nullopt;
		return it->second;
	};
	LAPILLI_CHECK_EQ(excubitor_base_url(read), std::string("http://127.0.0.1:17332"));
	env["EXCUBITOR_URL"] = " http://b:2/ ";
	LAPILLI_CHECK_EQ(excubitor_base_url(read), std::string("http://b:2"));
	env["CONCORDIA_EXCUBITOR_URL"] = "  ";
	LAPILLI_CHECK_EQ(excubitor_base_url(read), std::string("http://b:2"));
	env["CONCORDIA_EXCUBITOR_URL"] = "http://a:1";
	LAPILLI_CHECK_EQ(excubitor_base_url(read), std::string("http://a:1"));
}

LAPILLI_TEST("EndpointResolver: Excubitor の port を使い、失敗したら覚えた port・catalog の port を確かめて使う") {
	std::int64_t now = 0;
	bool lookup_fails = false;
	std::optional<int> observed = 4240;
	std::vector<int> probed;
	std::map<int, bool> answering{{5001, true}, {4240, true}};

	EndpointOptions options;
	options.service_code = "revisor";
	options.find = [&](const std::string& code) -> std::optional<Service> {
		if (lookup_fails) throw ExcubitorError("excubitor GET /api/v1/services/" + code + " failed: unreachable");
		Service s;
		s.code = code;
		s.port = observed;
		return s;
	};
	options.declared_port = [] { return std::optional<int>(4240); };
	options.answers = [&](int port) {
		probed.push_back(port);
		return answering[port];
	};
	options.now = [&] { return now; };

	//見つかれば確かめずに使う
	EndpointResolver resolver(options);
	LAPILLI_CHECK_EQ(resolver.resolve_port(), 4240);
	LAPILLI_CHECK(probed.empty());

	//見つかった port を覚え、Excubitor が落ちたらそれを確かめて使う
	observed = 5001;
	LAPILLI_CHECK_EQ(resolver.resolve_port(), 5001);
	lookup_fails = true;
	now = 1000;
	LAPILLI_CHECK_EQ(resolver.resolve_port(), 5001);
	LAPILLI_CHECK(probed == std::vector<int>{5001});

	//覚えた port が別のサービスなら catalog の port へ
	probed.clear();
	answering[5001] = false;
	LAPILLI_CHECK_EQ(resolver.resolve_port(), 4240);
	LAPILLI_CHECK((probed == std::vector<int>{5001, 4240}));

	//覚えた port は TTL を過ぎたら候補にしない
	probed.clear();
	answering[4240] = false;
	now = kRememberedPortTtlMs + 1;
	try {
		(void)resolver.resolve_port();
		LAPILLI_CHECK(false);
	} catch (const EndpointUnresolved& error) {
		const std::string message = error.what();
		LAPILLI_CHECK(message.find("revisor endpoint could not be resolved") != std::string::npos);
		LAPILLI_CHECK(message.find("The request was not sent to revisor") != std::string::npos);
		LAPILLI_CHECK(message.find("unreachable") == std::string::npos);
	}
	LAPILLI_CHECK(probed == std::vector<int>{4240});
}

LAPILLI_TEST("EndpointResolver: Excubitor が port なしで答えたときも catalog の port へ退く") {
	EndpointOptions options;
	options.service_code = "actio";
	options.find = [](const std::string& code) -> std::optional<Service> {
		Service s;
		s.code = code;
		return s;
	};
	options.declared_port = [] { return std::optional<int>(4300); };
	options.answers = [](int port) { return port == 4300; };
	EndpointResolver resolver(options);
	LAPILLI_CHECK_EQ(resolver.resolve_port(), 4300);

	EndpointOptions none = options;
	none.find = [](const std::string&) -> std::optional<Service> { return std::nullopt; };
	none.declared_port = [] { return std::optional<int>(); };
	EndpointResolver nothing(none);
	LAPILLI_CHECK_THROWS_AS(nothing.resolve_port(), EndpointUnresolved);
}
