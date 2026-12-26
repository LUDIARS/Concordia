// Domain: service-chain
#include "chain/service_token.hpp"

#include <lapilli/json.hpp>

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

namespace concordia::chain {

using lapilli::Json;

namespace {

constexpr std::chrono::milliseconds kTimeout{10000};
constexpr std::int64_t kRenewBeforeMs = 60000;
constexpr std::int64_t kLongestSeconds = 3600;	//これより長く使えると言われても、1 時間で取り直す
constexpr std::size_t kMaxBody = 64u * 1024;
constexpr std::size_t kMaxToken = 16u * 1024;

struct TokenAnswer {
	std::string token;
	std::int64_t seconds = 0;
};
std::optional<TokenAnswer> read_answer(const Json& body) {
	const auto token = body.find("accessToken");
	const auto seconds = body.find("expiresIn");
	if (token == body.end() || !token->is_string() || seconds == body.end() || !seconds->is_number_integer()) return std::nullopt;
	TokenAnswer out{token->get<std::string>(), seconds->get<std::int64_t>()};
	if (out.token.empty() || out.token.size() > kMaxToken) return std::nullopt;
	return out;
}

} // namespace

ServiceToken::ServiceToken(ServiceTokenConfig config, Fetch fetch, std::function<std::int64_t()> now_ms)
	: config_(std::move(config)), fetch_(std::move(fetch)), now_ms_(std::move(now_ms)) {}

std::string ServiceToken::get() {
	const std::lock_guard lock(mutex_);
	const auto now = now_ms_();
	if (!token_.empty() && now < usable_until_) return token_;
	return renew(now) ? token_ : std::string();
}

void ServiceToken::drop() {
	const std::lock_guard lock(mutex_);
	token_.clear();
}

std::string ServiceToken::reason() const {
	const std::lock_guard lock(mutex_);
	return reason_;
}

bool ServiceToken::renew(std::int64_t now) {
	token_.clear();
	lapilli::http::ClientRequest request;
	request.method = "POST";
	request.url = config_.cernere_url + "/api/auth/service-token";
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = kTimeout;
	request.timeout = kTimeout;
	request.max_body = kMaxBody;
	request.user_agent = "concordia";
	request.headers.emplace_back("content-type", "application/json");
	request.body = lapilli::json::stringify(
		Json{{"client_id", config_.client_id}, {"client_secret", config_.client_secret}, {"target_project_key", config_.audience}});
	lapilli::http::ClientResponse response;
	try {
		response = fetch_(request);
	} catch (const lapilli::http::FetchError&) {
		//例外の文言 (接続先) は載せない
		reason_ = "Cernere に届かない";
		return false;
	}
	if (response.status != 200) {
		reason_ = "Cernere が資格を出さない (HTTP " + std::to_string(response.status) + ")";
		return false;
	}
	const auto body = lapilli::json::try_parse(response.body);
	const auto answer = body && body->is_object() ? read_answer(*body) : std::nullopt;
	if (!answer) {
		reason_ = "Cernere の答えを読めない";
		return false;
	}
	token_ = answer->token;
	usable_until_ = now + std::clamp<std::int64_t>(answer->seconds, 0, kLongestSeconds) * 1000 - kRenewBeforeMs;
	reason_.clear();
	return true;
}

} // namespace concordia::chain
