// Domain: http-interface
// 手元の口が答える名前 (http/local_names)。
#include "http/local_names.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/http/server.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace concordia;
using http::LocalNames;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

using Headers = std::vector<std::pair<std::string, std::string>>;

ServerRequest with_host(const std::optional<std::string>& host) {
	ServerRequest request;
	request.method = "GET";
	request.path = "/v1/health";
	if (host) request.headers.emplace_back("host", *host);
	return request;
}

LocalNames read(const std::string& text) { return LocalNames::read(config::MapEnv({{"CONCORDIA_LOCAL_HOST_NAMES", text}})); }

//門の後ろで 418 を返す待ち受け。門が通したかどうかを status で見る
struct Gated {
	std::atomic<int> passed{0};
	std::atomic<int> notices{0};
	std::unique_ptr<lapilli::http::Server> server;
	std::uint16_t port = 0;

	explicit Gated(LocalNames names, std::vector<std::string> public_hosts = {}) {
		http::NameGateOptions gate;
		gate.names = std::move(names);
		gate.public_hosts = std::move(public_hosts);
		gate.log = [this](const std::string&) { ++notices; };
		lapilli::http::ServerOptions options;
		options.threads = 1;
		server = std::make_unique<lapilli::http::Server>(options, http::name_gate(std::move(gate), [this](ServerRequest&&, lapilli::http::Responder responder) {
			++passed;
			responder.send(ServerResponse::text(418, "next"));
		}));
		port = server->listen();
		server->start();
	}
	~Gated() {
		server->stop();
		server->wait();
	}
	Gated(const Gated&) = delete;
	Gated& operator=(const Gated&) = delete;

	std::optional<lapilli::http::ClientResponse> call(const std::string& method, const std::string& path, Headers headers) const {
		lapilli::http::ClientRequest request;
		request.method = method;
		request.url = "http://127.0.0.1:" + std::to_string(port) + path;
		request.headers = std::move(headers);
		request.timeout = std::chrono::milliseconds(5000);
		auto got = lapilli::http::try_fetch(request);
		return got ? std::optional(std::move(*got)) : std::nullopt;
	}
	int status(const std::string& host, Headers more = {}) const {
		more.emplace_back("host", host);
		const auto got = call("GET", "/v1/hub/services", std::move(more));
		return got ? got->status : 0;
	}
};

} // namespace

LAPILLI_TEST("手元の名前: 番地・1 語の名前・決まった終わりの名前と、Host の無い要求に答える") {
	const LocalNames names;
	LAPILLI_CHECK(names.contains(with_host(std::nullopt)));
	for (const auto* host : {"127.0.0.1:11111", "127.0.0.1", "100.64.0.1:11111", "[::1]:11111", "[::1]", "localhost:11111", "LOCALHOST", "localhost.", "honsha", "cc.localhost", "honsha.local", "Honsha.Example.ts.net:443"}) {
		LAPILLI_CHECK(names.contains(with_host(host)));
	}
}

LAPILLI_TEST("手元の名前: 知らない名前と、名前に見えない値には答えない") {
	const LocalNames names;
	for (const auto* host : {"example.com", "example.com:11111", "localhost.example.com", "127.0.0.1.example.com", "ts.net", "example.ts.net.example.com", "examplets.net", "", ".", "..", ":11111", "a b", "local/host", "user@localhost", "[::1", "[::1].example.com:80"}) {
		LAPILLI_CHECK(!names.contains(with_host(host)));
	}
}

LAPILLI_TEST("手元の名前: 設定に足した名前に、大文字と小文字とポートを区別せずに答える") {
	const auto names = read(" Cc.Example.com , tools.example.net,");
	LAPILLI_CHECK(names.contains(with_host("cc.example.com:11111")));
	LAPILLI_CHECK(names.contains(with_host("TOOLS.example.net")));
	LAPILLI_CHECK(!names.contains(with_host("example.com")));
	LAPILLI_CHECK(!names.contains(with_host("a.cc.example.com")));
	LAPILLI_CHECK(!read("").contains(with_host("cc.example.com")));
}

LAPILLI_TEST("手元の名前: ホスト名でない設定は受け付けない") {
	for (const auto* text : {"https://cc.example.com", "cc.example.com:11111", "cc.example.com/x", "*.example.com", ".example.com", "a..b", "cc.example.com other"}) {
		bool refused = false;
		try {
			(void)read(text);
		} catch (const std::invalid_argument&) {
			refused = true;
		}
		LAPILLI_CHECK(refused);
	}
}

LAPILLI_TEST("名前の門: 知らない名前は、どの method と道でも、次の口に渡さずに断る。知らせは 1 度だけ") {
	const Gated gate{LocalNames()};
	for (const auto& [method, path] : std::vector<std::pair<std::string, std::string>>{{"GET", "/"}, {"POST", "/v1/instructions"}, {"POST", "/v1/events/service-deployed"}, {"DELETE", "/x"}, {"OPTIONS", "/v1/hub/notify"}}) {
		const auto got = gate.call(method, path, {{"host", "example.com"}});
		LAPILLI_CHECK(got && got->status == 403);
		LAPILLI_CHECK(got && got->body == R"({"error":"host_not_allowed"})");
		LAPILLI_CHECK(got && got->header("cache-control") == std::optional<std::string>("no-store"));
	}
	LAPILLI_CHECK_EQ(gate.passed.load(), 0);
	LAPILLI_CHECK_EQ(gate.notices.load(), 1);
	LAPILLI_CHECK_EQ(gate.status("127.0.0.1:" + std::to_string(gate.port)), 418);
	LAPILLI_CHECK_EQ(gate.passed.load(), 1);
}

LAPILLI_TEST("名前の門: 公開ホスト宛てと、トンネル由来の要求は、公開側の判定に任せて通す") {
	const Gated gate{LocalNames(), {"cc.example.com"}};
	LAPILLI_CHECK_EQ(gate.status("CC.example.com:443"), 418);
	LAPILLI_CHECK_EQ(gate.status("other.example.com"), 403);
	LAPILLI_CHECK_EQ(gate.status("hooks.example.com", {{"cf-ray", "x"}}), 418);
	LAPILLI_CHECK_EQ(gate.status("hooks.example.com", {{"cf-ray", "  "}}), 403);
	LAPILLI_CHECK_EQ(gate.status("hooks.example.com", {{"x-forwarded-for", "1.2.3.4"}}), 403);
}
