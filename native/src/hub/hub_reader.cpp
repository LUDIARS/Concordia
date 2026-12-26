// Domain: service-hub
#include "hub/hub_reader.hpp"

#include <lapilli/http/client.hpp>

#include <chrono>
#include <map>

namespace concordia::hub {

FetchOutcome HttpStatusFetcher::fetch(const std::string& url, const std::optional<std::string>& token, std::int64_t timeout_ms) {
	lapilli::http::ClientRequest request;
	request.method = "GET";
	request.url = url;
	request.redirect = lapilli::http::RedirectMode::error;
	request.connect_timeout = std::chrono::milliseconds(timeout_ms);
	request.timeout = std::chrono::milliseconds(timeout_ms);
	request.max_body = kMaxBodyBytes;
	request.user_agent = "concordia-hub";
	request.headers.emplace_back("accept", "application/json");
	if (token) request.headers.emplace_back("x-hub-token", *token);
	lapilli::http::FetchFailure failure;
	const auto response = lapilli::http::try_fetch(request, &failure);
	if (!response) return FetchOutcome{std::nullopt, lapilli::http::kind_name(failure.kind)};
	if (response->status != 200) return FetchOutcome{std::nullopt, "http " + std::to_string(response->status)};
	return FetchOutcome{response->body, {}};
}

ReadOutcome to_read_outcome(const FetchOutcome& fetched) {
	if (!fetched.body) return ReadOutcome{std::nullopt, fetched.error.empty() ? "unreachable" : fetched.error};
	auto result = parse_hub_status(*fetched.body);
	if (auto* error = std::get_if<ValidationError>(&result)) {
		std::string where = error->path.empty() ? std::string() : error->path + " ";
		return ReadOutcome{std::nullopt, "invalid: " + where + error->reason};
	}
	return ReadOutcome{std::get<HubStatus>(std::move(result)), {}};
}

HubReader::HubReader(HubConfig config, StatusFetcher& fetcher, HubBoard& board, Clock clock)
	: config_(std::move(config)), fetcher_(fetcher), board_(board), clock_(std::move(clock)) {}

HubReader::~HubReader() {
	stop();
}

void HubReader::poll_service(const std::string& code) {
	const HubServiceConfig* service = config_.find(code);
	if (service == nullptr) return;
	const FetchOutcome fetched = fetcher_.fetch(config_.status_url(*service), service->token, config_.timeout_ms);
	board_.record(code, to_read_outcome(fetched), clock_());
}

void HubReader::poll_all() {
	for (const auto& service : config_.services) poll_service(service.code);
}

void HubReader::request_refresh(const std::string& code) {
	{
		const std::lock_guard lock(mutex_);
		pending_.insert(code);
	}
	wake_.notify_one();
}

void HubReader::start() {
	const std::lock_guard lock(mutex_);
	if (thread_.joinable()) return;
	stopping_ = false;
	thread_ = std::thread([this] { loop(); });
}

void HubReader::stop() {
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
	}
	wake_.notify_all();
	if (thread_.joinable()) thread_.join();
}

void HubReader::loop() {
	//サービスごとの次に読む時刻。最初はすぐ読む
	std::map<std::string, std::int64_t> due;
	for (const auto& service : config_.services) due[service.code] = 0;
	std::unique_lock lock(mutex_);
	while (!stopping_) {
		const std::int64_t now = clock_();
		std::set<std::string> targets;
		targets.swap(pending_);
		for (const auto& [code, at] : due) {
			if (at <= now) targets.insert(code);
		}
		if (!targets.empty()) {
			lock.unlock();
			for (const auto& code : targets) {
				poll_service(code);
				due[code] = clock_() + config_.interval_ms;
			}
			lock.lock();
			continue;
		}
		std::int64_t next = now + config_.interval_ms;
		for (const auto& [code, at] : due) next = std::min(next, at);
		wake_.wait_for(lock, std::chrono::milliseconds(std::max<std::int64_t>(next - now, 1)),
			[this] { return stopping_ || !pending_.empty(); });
	}
}

} // namespace concordia::hub
