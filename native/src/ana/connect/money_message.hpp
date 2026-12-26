#pragma once
#include "ana/contract/messages.hpp"

#include <functional>

namespace concordia::ana::connect {

// Opaque references in ANA resolve to an ephemeral, owner-authorized summary in the adapter.
struct Amount {
	std::string event;
	std::int64_t yen;
	bool operator==(const Amount&) const = default;
};

std::optional<Amount> confirmed_amount(const Json& summary);
std::string format_yen(const Amount& amount);

// The host supplies a registered binding and a fresh authorization check. No URL or text input.
struct Message {
	std::string key;
	Json body;
};
std::optional<Message> money_message(const ExecuteRequest& request, const Amount& approved,
	const Json& fresh_summary, const std::string& allowed_route, bool authorized);

enum class ReceiptState { pending, sent, rejected, uncertain };
std::optional<std::string> accepted_message(int code, const Json& response);
ReceiptState message_status(const std::string& message, int code, const Json& response);

// Closed application ports. Implementations provide transport and owner authorization.
// No endpoint, request method, credential, template or post text comes from the event.
struct GatewayResponse {
	int code;
	Json body;
};
struct MoneyPorts {
	std::function<std::optional<Json>(const std::string& event)> read;
	std::function<GatewayResponse(const Message&)> submit;
	std::function<GatewayResponse(const std::string& id)> status;
};
struct SkillAnswer {
	std::string outcome;
	Json refs = Json::object();
	Effect effect = Effect::none;
	std::string failure;
};

// Per-invocation memory holds only a preview. Losing it cannot authorize a send.
class MoneyCapabilities {
public:
	std::optional<Amount> approved;
	std::optional<std::string> preview;
	SkillAnswer apply(const ExecuteRequest& request, const std::string& event, const std::string& route,
		bool authorized, const MoneyPorts& ports);
};

} // namespace concordia::ana::connect
