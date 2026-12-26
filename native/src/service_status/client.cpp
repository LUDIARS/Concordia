// Domain: service-status
#include "service_status/client.hpp"

#include "service_status/mesh.hpp"

#include <stdexcept>

namespace concordia::service_status {

using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::json::Json;

StatusClient::StatusClient(std::function<Json()> read, std::function<std::int64_t()> now)
	: read_(std::move(read)), now_(std::move(now)) {}

StatusSnapshot StatusClient::get() {
	const std::lock_guard lock(mutex_);
	const auto now = now_();
	if (cached_ && now - cached_->first < kStatusCacheMs) return cached_->second;
	auto snapshot = parse_mesh(read_());
	cached_ = std::make_pair(now_(), snapshot);
	return snapshot;
}

Json read_excubitor_mesh(const std::string& base_url, const StatusFetch& fetch) {
	const auto get = [&](const std::string& path) {
		ClientRequest request;
		request.method = "GET";
		request.url = base_url + path;
		request.redirect = lapilli::http::RedirectMode::error;
		request.connect_timeout = std::chrono::milliseconds(8000);
		request.timeout = std::chrono::milliseconds(8000);
		request.max_body = 8u << 20;
		ClientResponse response;
		try {
			response = fetch(request);
		} catch (const lapilli::http::FetchError&) {
			throw std::runtime_error("service_status_unavailable");
		}
		if (!response.ok()) throw std::runtime_error("service_status_unavailable");
		auto parsed = lapilli::json::try_parse(response.body);
		if (!parsed || !parsed->is_object()) throw MeshError("invalid_mesh");
		return std::move(*parsed);
	};
	Json mesh = get("/api/v1/federation/mesh");
	Json peers = get("/api/v1/peers");
	const auto list = peers.find("peers");
	if (list == peers.end() || !list->is_array()) throw MeshError("invalid_mesh");
	mesh["registered_peers"] = *list;
	return mesh;
}

} // namespace concordia::service_status
