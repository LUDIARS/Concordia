// Domain: session-message-webui
#include "web_push/subscription_check.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <vector>

namespace concordia::web_push {

using lapilli::Json;

namespace {

constexpr const char* kEndpointMessage = "subscription endpoint must be a public HTTPS origin on the default port";
constexpr const char* kKeyMessage = "subscription key must be base64url";

std::string zod_type(const Json& value) {
	if (value.is_null()) return "null";
	if (value.is_boolean()) return "boolean";
	if (value.is_number()) return "number";
	if (value.is_string()) return "string";
	if (value.is_array()) return "array";
	return "object";
}

bool ends_with(std::string_view text, std::string_view tail) {
	return text.size() >= tail.size() && text.substr(text.size() - tail.size()) == tail;
}

//zod v3 の issue を、ZodError と同じキーの順で集める
class Issues {
public:
	void invalid_type(const Json& path, std::string_view expected, const Json* received) {
		Json issue = Json::object();
		issue["code"] = "invalid_type";
		issue["expected"] = std::string(expected);
		issue["received"] = received ? zod_type(*received) : "undefined";
		issue["path"] = path;
		issue["message"] = received ? "Expected " + std::string(expected) + ", received " + zod_type(*received) : std::string("Required");
		list_.push_back(std::move(issue));
	}
	void too_small(const Json& path, std::size_t minimum) {
		Json issue = Json::object();
		issue["code"] = "too_small";
		issue["minimum"] = minimum;
		issue["type"] = "string";
		issue["inclusive"] = true;
		issue["exact"] = false;
		issue["message"] = "String must contain at least " + std::to_string(minimum) + " character(s)";
		issue["path"] = path;
		list_.push_back(std::move(issue));
	}
	void too_big(const Json& path, std::size_t maximum) {
		Json issue = Json::object();
		issue["code"] = "too_big";
		issue["maximum"] = maximum;
		issue["type"] = "string";
		issue["inclusive"] = true;
		issue["exact"] = false;
		issue["message"] = "String must contain at most " + std::to_string(maximum) + " character(s)";
		issue["path"] = path;
		list_.push_back(std::move(issue));
	}
	void invalid_string(const Json& path, std::string_view validation, std::string_view message) {
		Json issue = Json::object();
		issue["validation"] = std::string(validation);
		issue["code"] = "invalid_string";
		issue["message"] = std::string(message);
		issue["path"] = path;
		list_.push_back(std::move(issue));
	}
	void custom(const Json& path, std::string_view message) {
		Json issue = Json::object();
		issue["code"] = "custom";
		issue["message"] = std::string(message);
		issue["path"] = path;
		list_.push_back(std::move(issue));
	}
	[[nodiscard]] bool empty() const { return list_.empty(); }
	//ZodError#message
	[[nodiscard]] std::string message() const { return lapilli::json::stringify(list_, 2); }

private:
	Json list_ = Json::array();
};

Json path_of(std::initializer_list<const char*> parts) {
	Json path = Json::array();
	for (const char* part : parts) path.push_back(part);
	return path;
}

//z.object の 1 つの値。無ければ Required、型が違えば invalid_type
const Json* member(const Json& object, const char* name, const Json& path, std::string_view expected, Issues& issues) {
	const auto it = object.find(name);
	if (it == object.end()) {
		issues.invalid_type(path, expected, nullptr);
		return nullptr;
	}
	const bool ok = expected == "object" ? it->is_object() : it->is_string();
	if (!ok) {
		issues.invalid_type(path, expected, &*it);
		return nullptr;
	}
	return &*it;
}

//z.string().min(min).max(max) (min が 0 なら min は見ない)。dirty でも値を返す (後の検査も回す zod と同じ)
std::optional<std::string> check_length(const Json* value, const Json& path, std::size_t min, std::size_t max, Issues& issues) {
	if (!value) return std::nullopt;
	std::string text = value->get<std::string>();
	const std::size_t length = lapilli::text::js_length(text);
	if (min > 0 && length < min) issues.too_small(path, min);
	if (length > max) issues.too_big(path, max);
	return text;
}

std::optional<std::string> check_client_id(const Json& body, Issues& issues) {
	const auto path = path_of({"client_id"});
	return check_length(member(body, "client_id", path, "string", issues), path, 1, 128, issues);
}

std::optional<std::string> check_endpoint(const Json* value, const Json& path, const EndpointPolicy& policy, Issues& issues) {
	auto text = check_length(value, path, 0, 2048, issues);
	if (!text) return std::nullopt;
	if (!lapilli::url::parse(*text)) issues.invalid_string(path, "url", "Invalid url");
	//refine は dirty でも回る (zod v3 の ZodEffects と同じ)
	if (!is_allowed_endpoint(*text, policy)) issues.custom(path, kEndpointMessage);
	return text;
}

bool is_key_text(std::string_view text) {
	std::size_t i = 0;
	while (i < text.size()) {
		const char c = text[i];
		const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
		if (!ok) break;
		++i;
	}
	if (i == 0) return false;
	std::size_t pad = 0;
	while (i < text.size() && text[i] == '=') {
		++pad;
		++i;
	}
	return i == text.size() && pad <= 2;
}

std::optional<std::string> check_key(const Json& keys, const char* name, Issues& issues) {
	const auto path = path_of({"subscription", "keys", name});
	auto text = check_length(member(keys, name, path, "string", issues), path, 8, 512, issues);
	if (text && !is_key_text(*text)) issues.invalid_string(path, "regex", kKeyMessage);
	return text;
}

} // namespace

bool is_valid_test_base(std::string_view base) {
	constexpr std::string_view head = "http://127.0.0.1:";
	if (base.substr(0, head.size()) != head) return false;
	const auto port = base.substr(head.size());
	if (port.empty() || port.size() > 5 || port[0] == '0') return false;
	unsigned value = 0;
	for (const char c : port) {
		if (c < '0' || c > '9') return false;
		value = value * 10 + static_cast<unsigned>(c - '0');
	}
	return value >= 1 && value <= 65535;
}

bool is_allowed_endpoint(std::string_view endpoint, const EndpointPolicy& policy) {
	if (policy.test_base && endpoint.size() > policy.test_base->size() + 1 &&
		endpoint.substr(0, policy.test_base->size()) == *policy.test_base && endpoint[policy.test_base->size()] == '/') {
		return true;
	}
	const auto url = lapilli::url::parse(endpoint);
	if (!url) return false;
	std::string host = url->hostname;
	if (host.size() >= 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
	//isIP(hostname) === 0。WHATWG の解析で IPv4 は正規の形になる
	const bool is_ip = lapilli::url::parse_ipv4(host).has_value() || lapilli::url::parse_ipv6_host(host).has_value();
	return url->protocol == "https:" && url->username.empty() && url->password.empty() && url->port.empty() && url->hash.empty() &&
		host.find('.') != std::string::npos && !is_ip && host != "localhost" && !ends_with(host, ".localhost") && !ends_with(host, ".local") &&
		!ends_with(host, ".internal") && !ends_with(host, ".home.arpa");
}

SubscribeParse parse_subscribe(const Json& body, const EndpointPolicy& policy) {
	Issues issues;
	SubscribeParse out;
	if (!body.is_object()) {
		issues.invalid_type(Json::array(), "object", &body);
		out.error = issues.message();
		return out;
	}
	auto client_id = check_client_id(body, issues);
	std::optional<std::string> endpoint;
	std::optional<std::string> p256dh;
	std::optional<std::string> auth;
	if (const Json* subscription = member(body, "subscription", path_of({"subscription"}), "object", issues)) {
		endpoint = check_endpoint(member(*subscription, "endpoint", path_of({"subscription", "endpoint"}), "string", issues),
			path_of({"subscription", "endpoint"}), policy, issues);
		if (const Json* keys = member(*subscription, "keys", path_of({"subscription", "keys"}), "object", issues)) {
			p256dh = check_key(*keys, "p256dh", issues);
			auth = check_key(*keys, "auth", issues);
		}
	}
	if (!issues.empty()) {
		out.error = issues.message();
		return out;
	}
	out.input = SubscriptionInput{std::move(*client_id), std::move(*endpoint), std::move(*p256dh), std::move(*auth)};
	return out;
}

UnsubscribeParse parse_unsubscribe(const Json& body, const EndpointPolicy& policy) {
	Issues issues;
	UnsubscribeParse out;
	if (!body.is_object()) {
		issues.invalid_type(Json::array(), "object", &body);
		out.error = issues.message();
		return out;
	}
	auto client_id = check_client_id(body, issues);
	auto endpoint = check_endpoint(member(body, "endpoint", path_of({"endpoint"}), "string", issues), path_of({"endpoint"}), policy, issues);
	if (!issues.empty()) {
		out.error = issues.message();
		return out;
	}
	out.input = UnsubscribeInput{std::move(*client_id), std::move(*endpoint)};
	return out;
}

} // namespace concordia::web_push
