#include "ana/connect/money_message.hpp"
#include "ana/contract/cbor.hpp"

namespace concordia::ana::connect {
std::optional<Amount> confirmed_amount(const Json& summary) {
	ObjectReader r(summary, "summary", {"event", "committed", "ocr", "kind", "currency", "purpose", "total"});
	Amount result{r.id("event"), r.integer("total", 1, kMaxSafeInteger)};
	r.one_of("ocr", {"done", "manual"});
	r.one_of("kind", {"receipt"});
	r.one_of("currency", {"JPY"});
	r.one_of("purpose", {"personal"});
	if (!r.ok() || !summary.contains("committed") || summary.at("committed") != true) return std::nullopt;
	return result;
}

std::string format_yen(const Amount& amount) {
	std::string digits = std::to_string(amount.yen);
	for (auto end = digits.size(); end > 3; end -= 3) digits.insert(end - 3, ",");
	return digits + "円";
}

std::optional<Message> money_message(const ExecuteRequest& r, const Amount& approved,
	const Json& fresh_summary, const std::string& allowed_route, bool authorized) {
	if (!authorized || !r.approval_id || !is_id(*r.approval_id) || !is_name(allowed_route) ||
		r.target.pin.subject != "conexus.message.send" || r.target.pin.service != "conexus" ||
		r.target.pin.version != Version{1, 0, 0} || !is_id(r.idem) ||
		r.args != Json{{"rendered", approved.event}, {"route", allowed_route}} ||
		confirmed_amount(fresh_summary) != approved) return std::nullopt;
	// One immutable event per approved version. Reissues of the same logical effect use the same key.
	const auto key = cbor::digest(Json::array({r.ctx.tenant, r.ctx.project, r.origin.flow, r.origin.flow_rev,
		approved.event, allowed_route, 1})).value();
	return Message{key, {{"route", allowed_route}, {"operation", "send"}, {"text", format_yen(approved)}}};
}

namespace {
std::optional<std::string> message_id(const Json& value) {
	if (!value.is_string()) return std::nullopt;
	const auto& id = value.get_ref<const std::string&>();
	if (id.size() != 36) return std::nullopt;
	for (std::size_t i = 0; i < id.size(); ++i) {
		const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
		if (dash ? id[i] != '-' : std::string_view("0123456789abcdef").find(id[i]) == std::string_view::npos) return std::nullopt;
	}
	return id;
}
} // namespace

std::optional<std::string> accepted_message(int code, const Json& response) {
	if ((code != 202 && code != 200) || !response.is_object() || response.size() != 2 ||
		!response.contains("duplicate") || response.at("duplicate") != (code == 200) ||
		!response.contains("id")) return std::nullopt;
	return message_id(response.at("id"));
}

ReceiptState message_status(const std::string& message, int code, const Json& response) {
	if (code != 200 || !response.is_object() || response.value("id", Json()) != message) return ReceiptState::uncertain;
	const auto state = response.value("state", Json());
	if (state == "sent" && response.value("reason", Json()) == "provider_accepted") return ReceiptState::sent;
	if (state == "pending" || state == "sending") return ReceiptState::pending;
	if (state == "failed") return ReceiptState::rejected;
	return ReceiptState::uncertain;
}
SkillAnswer MoneyCapabilities::apply(const ExecuteRequest& r, const std::string& event, const std::string& route,
	bool authorized, const MoneyPorts& ports) {
	const SkillAnswer denied{"", Json::object(), Effect::none, "refused"};
	const auto& subject = r.target.pin.subject;
	const auto empty = [](std::string outcome) { return SkillAnswer{std::move(outcome), Json::object(), Effect::none, {}}; };
	const auto ref = [&](std::string outcome, const char* key) {
		return SkillAnswer{std::move(outcome), {{key, event}}, Effect::none, {}};
	};
	if (!authorized || !is_id(event) || r.target.pin.version != Version{1, 0, 0}) return denied;
	if (subject == "qs.receipt.summary.read" && r.args == Json{{"event", event}}) {
		approved.reset();
		preview.reset();
		const auto summary = ports.read(event);
		if (summary) approved = confirmed_amount(*summary);
		if (!approved || approved->event != event) return empty("excluded");
		return ref("ready", "summary");
	}
	if (subject == "cc.predicate.check" && r.args == Json{{"summary", event}})
		return approved && approved->event == event ? ref("eligible", "approved") : empty("excluded");
	if (subject == "cc.format.money" && approved && approved->event == event && r.args == Json{{"approved", event}}) {
		preview = format_yen(*approved);
		return ref("formatted", "rendered");
	}
	if (subject == "conexus.message.send" && approved && approved->event == event && preview) {
		const auto fresh = ports.read(event);
		if (!fresh) return denied;
		const auto command = money_message(r, *approved, *fresh, route, authorized);
		if (!command || command->body.at("text") != *preview) return denied;
		preview.reset();
		approved.reset();
		const auto response = ports.submit(*command);
		if (response.code == 401 || response.code == 403 || response.code == 429) return denied;
		const auto id = accepted_message(response.code, response.body);
		if (!id) return {"", Json::object(), Effect::unknown, "effect-uncertain"};
		return {"accepted", {{"message", *id}}, Effect::committed, {}};
	}
	if (subject == "conexus.message.status" && r.args.size() == 1 && r.args.contains("message")) {
		const auto id = message_id(r.args.at("message"));
		if (!id) return denied;
		const auto response = ports.status(*id);
		switch (message_status(*id, response.code, response.body)) {
		case ReceiptState::sent: return empty("sent");
		case ReceiptState::pending: return empty("pending");
		case ReceiptState::rejected: return empty("rejected");
		case ReceiptState::uncertain: return empty("uncertain");
		}
	}
	return denied;
}
} // namespace concordia::ana::connect
