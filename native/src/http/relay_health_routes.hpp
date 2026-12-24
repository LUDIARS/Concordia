// Domain: http-interface
// GET /v1/discord/relay-health — Cc 自身の Discord への配達の状態 (TS 版 src/api/relay-health.ts。計画の P9-16)。読むだけ。
// Thread-safety: thread-safe
#pragma once
#include "http/access.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <optional>

namespace concordia::http {

struct RelayHealthRouteDeps {
	std::function<lapilli::Json()> snapshot;
};

std::optional<lapilli::http::ServerResponse> handle_relay_health(const RelayHealthRouteDeps& deps, const lapilli::http::ServerRequest& request, const RequestContext& context);

} // namespace concordia::http
