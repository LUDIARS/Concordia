// Domain: execution-worker
// @implements SPEC-CC-WORKER-STATE
#include "worker/revisor_reader.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/url.hpp>

#include <chrono>
#include <expected>
#include <utility>

namespace concordia::worker {

using lapilli::Json;

namespace {

constexpr std::chrono::milliseconds kConnectWithin{3'000};
constexpr std::chrono::milliseconds kWithin{15'000};	//待つ口が 10 秒待つ分より長く
constexpr std::size_t kMostBytes = std::size_t{8} * 1024 * 1024;	//1 ページは約 256 KiB。1 件だけで大きい PR の分

const char* path_of(std::uint16_t operation) {
	if (operation == state_mirror::kRevisorStateWait) return "/v1/state/wait";
	if (operation == state_mirror::kRevisorLocalPrList) return "/v1/state/local-prs";
	return nullptr;
}

} // namespace

std::optional<std::string> parse_revisor_url(std::string_view text) {
	const auto url = lapilli::url::parse(text);
	if (!url || url->protocol != "http:" || !url->username.empty() || !url->password.empty() || url->pathname != "/" || !url->search.empty() || !url->hash.empty()) return std::nullopt;
	if (url->hostname != "127.0.0.1" && url->hostname != "localhost" && url->hostname != "[::1]") return std::nullopt;
	return "http://" + url->hostname + (url->port.empty() ? "" : ":" + url->port);
}

AskRevisor revisor_reader(std::string base, std::shared_ptr<const std::atomic<bool>> stopping) {
	return [base = std::move(base), stopping = std::move(stopping)](std::uint16_t operation, const Json& params) -> std::expected<Json, std::string> {
		const auto* path = path_of(operation);
		if (path == nullptr) return std::unexpected("this is not a read of revisor");
		lapilli::url::QueryList query;
		if (params.is_object()) {
			for (const auto& [name, value] : params.items()) query.emplace_back(name, value.is_string() ? value.get<std::string>() : value.dump());
		}
		lapilli::http::ClientRequest request;
		request.url = base + path + (query.empty() ? "" : "?" + lapilli::url::serialize_query(query));
		request.connect_timeout = kConnectWithin;
		request.timeout = kWithin;
		request.max_body = kMostBytes;
		request.user_agent = "concordia-worker";
		request.cancel = stopping.get();
		const auto response = lapilli::http::try_fetch(request);
		if (!response) return std::unexpected("revisor is not reachable");
		if (response->status != 200) return std::unexpected("revisor refused (" + std::to_string(response->status) + ")");
		auto body = lapilli::json::try_parse(response->body);
		if (!body || !body->is_object()) return std::unexpected("revisor's answer cannot be read");
		return std::move(*body);
	};
}

} // namespace concordia::worker
