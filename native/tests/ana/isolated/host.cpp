// Isolated U16 acceptance only. Private pipes connect this process to its
// authenticated Celeritas endpoint. The loopback gateway owns the fake LINE sink.
#include "ana/skills_bench.hpp"
#include <lapilli/http/client.hpp>
#include <iostream>

namespace {
using namespace concordia::ana;
Json receive() {
	std::string line;
	if (!std::getline(std::cin, line) || line.size() > 65536) throw std::runtime_error("missing frame");
	return lapilli::json::parse(line);
}

Json gateway(const Json& request, int port, const std::string& token) {
	const auto path = request.at("path").get<std::string>();
	lapilli::http::ClientRequest http;
	http.method = request.at("method").get<std::string>();
	http.headers = {{"Authorization", "Bearer " + token}};
	if (http.method == "POST" && path == "/v1/messages") {
		http.headers.emplace_back("Idempotency-Key", request.at("key").get<std::string>());
		http.headers.emplace_back("Content-Type", "application/json");
		http.body = request.at("body").dump();
	} else if (http.method != "GET" || !path.starts_with("/v1/messages/") || path.size() != 49 ||
		path.find_first_not_of("0123456789abcdef-", 13) != std::string::npos) throw std::runtime_error("unknown endpoint");
	http.url = "http://127.0.0.1:" + std::to_string(port) + path;
	http.pinned_addresses = {{"127.0.0.1"}};
	http.redirect = lapilli::http::RedirectMode::error;
	http.timeout = std::chrono::seconds(3);
	http.max_body = 8192;
	try {
		const auto res = lapilli::http::fetch(http);
		return {{"code", res.status}, {"body", res.json()}};
	} catch (...) {
		// Even a transport error may mean an accepted POST.
		return {{"code", 0}, {"body", Json::object()}};
	}
}

Json run(const Json& input, const std::string& file, int port, const std::string& token) {
	const bool start = input.at("operation") == "trigger";
	const auto& request = input.at("request");
	const auto event = (start ? request.at("ctx") : request).at("chain").get<std::string>();
	const auto sample = start ? request.at("sample") : Json{{"event", event}};
	if (sample.at("event") != event || !is_id(event)) return {{"error", 0x0403}};
	test::SkillsBench b("receipt-total", sample, file);
	b.exchange = [&](const Json& operation) {
		if (!start && operation.at("method") != "GET") throw std::runtime_error("read-only recovery");
		return gateway(operation, port, token);
	};
	if (start) {
		const auto amount = connect::confirmed_amount(sample);
		if (!amount || amount->yen != 1280) return {{"error", 0x0403}}; // synthetic fixture only
		if (!b.start().existing) {
			b.drive();
			if (b.money.preview) {
				std::cout << Json{{"recheck", event}}.dump() << std::endl;
				const auto fresh = receive();
				b.summary = fresh;
				b.decide(connect::confirmed_amount(fresh) == amount ? DecisionChoice::allow : DecisionChoice::deny);
				b.drive();
			}
		}
	}
	if (!start) {
		// Allow the existing scheduler one deterministic read-only turn before
		// projecting a chain. No polling until an approved POST was observed.
		const auto previous = connect::read_chain(*b.store, b.caller);
		if (previous && previous->at("chainState") == "pending") {
			const auto& trace = previous->at("trace");
			if (!trace.empty() && trace.back().value("result", Json::object()).value("outcome", "") == "pending") {
				b.clock += 2000 * previous->at("seq").get<std::int64_t>();
				b.drive();
			}
		}
	}
	const auto result = connect::read_chain(*b.store, b.caller, start ? 0 : request.at("afterSeq").get<std::int64_t>());
	if (!result) return {{"error", result.error() == "CHAIN_NOT_FOUND" ? 0x0407 : 0x0403}};
	return *result;
}
} // namespace

// NOLINTNEXTLINE(cpp-rules-C3.2): テストが起動する相手役のプログラムで、テストの部品は使わない (§C3)
int main(int argc, char** argv) {
	if (argc != 2) return 2;
	try {
		const auto config = receive();
		const auto port = config.at("port").get<int>();
		const auto token = config.at("token").get<std::string>();
		if (port < 1024 || port > 65535 || token.size() != 43 || !is_id("t" + token)) return 2;
		while (std::cin.peek() != EOF) {
			const auto answer = run(receive(), argv[1], port, token);
			std::cout << answer.dump() << std::endl;
		}
		return 0;
	} catch (...) {
		std::cerr << "synthetic ANA host stopped" << std::endl;
		return 1;
	}
}
