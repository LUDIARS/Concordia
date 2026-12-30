// Two native test endpoints, one on each side of the Qs / Cc boundary.
// No network listener, real identity, general-purpose operation or URL.
// 0x7fXX are fixture-only slots like the Celeritas consumer samples. There is
// no assigned Qs -> Cc trigger. Never misuse Execute or retired ReportEvent.
#include <celeritas/node.hpp>
#include <portus/cbor.hpp>
#include <portus/chain_message.hpp>

#include <chrono>
#include <iostream>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>

namespace {
using portus::Json;
using namespace std::chrono_literals;
constexpr std::uint16_t trigger = 0x7f01, fresh = 0x7f02, read_chain = 0x0401;
constexpr celeritas::ContractErrors errors{0x0401, 0x0402, 0x040a, 0x040b};

Json receive() {
	std::string line;
	if (!std::getline(std::cin, line) || line.size() > 65536) throw std::runtime_error("pipe closed");
	return Json::parse(line, 18);
}
Json exchange(const Json& request) {
	std::cout << request.dump() << std::endl;
	return receive();
}
std::string encode(const Json& value) { return portus::cbor_encode(value).bytes.value(); }

class Endpoint {
	Json config;
	std::string peer;
	std::mutex pipe;
	std::unique_ptr<celeritas::Node> node;
public:
	explicit Endpoint(Json input) : config(std::move(input)), peer(config.at("serve").as_bool() ? "qs" : "cc") {}
	void open() {
		celeritas::NodeOptions options;
		options.service = peer == "qs" ? "cc" : "qs";
		options.local = peer == "qs";
		options.local_name = config.at("name").as_string();
		options.identity = {config.at("cert").as_string(), config.at("key").as_string()};
		if (config.at("in").as_string().size() != 64 || config.at("subject").as_string().size() != 64 ||
			config.at("peerKey").as_string().size() != 64 || options.local_name.empty()) throw std::runtime_error("bad fixture");
		options.peer_check = [this](const celeritas::PeerKey& key) -> std::optional<std::string> {
			if (key.sha256 != config.at("peerKey").as_string()) return {};
			return peer;
		};
		options.verify = [this](const celeritas::Credentials& c) -> std::optional<celeritas::Caller> {
			if (c.route != celeritas::Route::Local || c.connected_service != peer ||
				c.connected_key != config.at("peerKey").as_string() ||
				c.service_auth != config.at("in").as_string() || c.subject_auth != config.at("subject").as_string()) return {};
			return celeritas::Caller{peer, "owner"};
		};
		const auto handler = [this](celeritas::Request&& request, celeritas::Reply reply) {
			std::lock_guard lock(pipe);
			handle(request, reply);
		};
		if (peer == "qs") {
			options.operations.push_back({trigger, {1}, errors, handler});
			options.operations.push_back({read_chain, {1}, errors, handler});
		} else options.operations.push_back({fresh, {1}, errors, handler});
		auto started = celeritas::Node::start(std::move(options));
		if (!started.node) throw std::runtime_error("endpoint unavailable");
		node = std::move(started.node);
	}
	celeritas::Answer call(std::uint16_t operation, const Json& params) {
		auto destination = node->peer({.service = peer, .local_name = config.at("name").as_string()});
		return destination.call({operation, 1, config.at("out").as_string(), config.at("subject").as_string(), encode(params)}, 8s);
	}
	void handle(const celeritas::Request& r, celeritas::Reply& reply) {
		const auto& params = r.params;
		const auto deny = [&] { reply.refuse({0x0403, false, "invalid fixture"}); };
		if (r.operation == fresh) {
			if (params.members().size() != 1 || params.at("recheck").as_string() != config.at("event").as_string()) return deny();
			reply.finish(encode(exchange(params)));
			return;
		}
		const bool start = r.operation == trigger;
		if (start) {
			if (params.members().size() != 2 || !portus::parse_chain_context(params.at("ctx")).value ||
				params.at("ctx").at("call").as_string() != "1" || params.at("ctx").members().size() != 3 ||
				params.at("ctx").at("unitLimit").as_number() != 256 || !params.at("sample").is_object()) return deny();
		} else if (!portus::parse_read_chain(params).value || params.at("call").as_string() != "1") return deny();
		auto result = exchange(Json::object({{"operation", start ? "trigger" : "read"}, {"request", params}}));
		if (start && result.find("recheck")) {
			const auto proof = call(fresh, result);
			result = exchange(proof.body.value_or(Json::object()));
		}
		if (result.at("error").as_number() == 0x0407) {
			reply.refuse({0x0407, false, "no chain"});
			return;
		}
		if (!portus::parse_chain_envelope(result).value) return deny();
		// Inject a real connection loss after durable completion, before the response.
		if (start && config.at("loseReply").as_bool()) std::_Exit(75);
		if (result.at("chainState").as_string() == "pending") {
			// One-shot client disconnects after its first envelope. Never re-submit.
			reply.pending(encode(result), [] { return std::optional<celeritas::Push>{}; });
		} else reply.finish(encode(result));
	}
	void serve() {
		// Only a ready marker on stderr. stdout is exclusively the ANA pipe.
		std::cerr << "ready" << std::endl;
		std::FILE* control = fdopen(3, "r");
		if (!control) throw std::runtime_error("missing control");
		(void)std::fgetc(control);
		std::fclose(control);
		node->stop();
	}
	void invoke() {
		const auto& event = config.at("event").as_string();
		const bool start = config.at("method").as_string() == "trigger";
		const auto request = start ?
			Json::object({{"ctx", Json::object({{"chain", event}, {"call", "1"}, {"unitLimit", 256}})}, {"sample", config.at("sample")}}) :
			Json::object({{"chain", event}, {"call", "1"}, {"afterSeq", 0}});
		const auto response = call(start ? trigger : read_chain, request);
		std::string state = "review";
		if (response.body) {
			const auto& envelope = *response.body;
			if (!portus::parse_chain_envelope(envelope).value || envelope.at("chain").as_string() != event ||
				envelope.at("call").as_string() != "1") throw std::runtime_error("unexpected response");
			const auto& root = envelope.at("chainState").as_string();
			for (const auto& unit : envelope.at("trace").items()) {
				const auto& outcome = unit.at("result").at("outcome").as_string();
				if (root == "succeeded" && outcome == "sent") state = "sent";
				if (root == "pending" && outcome == "accepted") state = "accepted";
			}
			if (root == "cancelled") state = "cancelled";
		}
		std::cout << Json::object({{"event", event}, {"state", state}, {"observed", response.body.has_value()},
			{"code", response.refused ? response.refused->code : 0}}).dump() << std::endl;
		node->stop();
	}
};
} // namespace

// NOLINTNEXTLINE(cpp-rules-C3.2): テストが起動する相手役のプログラムで、テストの部品は使わない (§C3)
int main() {
	try {
		const auto config = receive();
		Endpoint endpoint(config);
		endpoint.open();
		if (config.at("serve").as_bool()) endpoint.serve();
		else endpoint.invoke();
		return 0;
	} catch (...) {
		std::cerr << "isolated link unavailable" << std::endl;
		return 1;
	}
}
