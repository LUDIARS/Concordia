// Domain: http-interface
#include "http/instruction_entrance.hpp"

#include "cron/policy.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <stdexcept>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

constexpr std::size_t kBodyLimit = 64 * 1024;

ServerResponse refusal(int status, const char* code) {
	auto out = ServerResponse::json(status, std::string(R"({"error":{"code":")") + code + R"("}})");
	lapilli::http::set_header(out.headers, "cache-control", "no-store");
	return out;
}

std::ptrdiff_t count(const ServerRequest& request, std::string_view name) {
	return std::ranges::count_if(request.headers, [&](const auto& field) { return lapilli::text::ascii_lower(field.first) == name; });
}

} // namespace

std::expected<std::optional<EntranceConfig>, std::string> read_entrance_config(const config::Env& env) {
	const auto address = env.get("CONCORDIA_AGENT_ENTRANCE_URL");
	const auto port_text = env.get("CONCORDIA_AGENT_ENTRANCE_PORT");
	if (!address && !port_text) return std::nullopt;
	const auto text = lapilli::text::ascii_lower(address.value_or(""));
	const auto url = lapilli::url::parse(text);
	//道・問い合わせ・利用者名の付いた物は受けない
	if (!url || url->protocol != "https:" || (text != "https://" + url->host() && text != "https://" + url->host() + "/")) return std::unexpected("CONCORDIA_AGENT_ENTRANCE_URL は、道の付かない https:// の URL");
	EntranceConfig out;
	out.host = url->host();
	try {
		out.port = static_cast<std::uint16_t>(lapilli::http::resolve_port(port_text, 0, "CONCORDIA_AGENT_ENTRANCE_PORT"));
	} catch (const std::invalid_argument&) {
		out.port = 0;
	}
	if (out.port == 0) return std::unexpected("CONCORDIA_AGENT_ENTRANCE_PORT は 1 から 65535 の数");
	for (const auto& part : lapilli::text::split(env.get("CONCORDIA_AGENT_ENTRANCE_AGENTS").value_or("dots"), ',')) {
		const auto name = lapilli::text::js_trim(part);
		if (!cron::is_agent(name)) return std::unexpected("CONCORDIA_AGENT_ENTRANCE_AGENTS は、dots・duet・muse・grok・gemini をカンマで並べる");
		out.agents.insert(name);
	}
	return out;
}

InstructionEntrance::InstructionEntrance(EntranceConfig config, InstructionRouteDeps deps) : config_(std::move(config)), deps_(std::move(deps)) {
	deps_.only_agents = config_.agents;
	deps_.trust_loopback = false;	//入り口は同じ機械から渡してくる。番地では信用しない
}

std::uint16_t InstructionEntrance::start() {
	lapilli::http::ServerOptions options;
	options.port = config_.port;
	options.limits.body_bytes = kBodyLimit;
	options.threads = 2;
	server_ = std::make_unique<lapilli::http::Server>(options, lapilli::http::synchronous([this](const ServerRequest& request) { return handle(request); }));
	const auto port = server_->listen();
	server_->start();
	return port;
}

void InstructionEntrance::stop() {
	if (!server_) return;
	server_->stop();
	server_->wait();
	server_.reset();
}

ServerResponse InstructionEntrance::handle(const ServerRequest& request) const {
	//ブラウザは、別の場所からの要求に必ず Origin を付ける。この口はブラウザを相手にしない
	if (request.header("origin") || count(request, "host") != 1 || lapilli::text::ascii_lower(request.header("host").value_or("")) != config_.host) return refusal(403, "not_allowed");
	const bool poll = request.method == "GET" && request.path == "/v1/instructions";
	const bool answer = request.method == "POST" && request.path.starts_with("/v1/instructions/") && (request.path.ends_with("/ack") || request.path.ends_with("/result"));
	if (!poll && !answer) return refusal(404, "not_found");
	return handle_instructions(deps_, request).value_or(refusal(404, "not_found"));
}

} // namespace concordia::http
