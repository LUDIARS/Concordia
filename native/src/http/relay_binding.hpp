#pragma once
#include "http/local_operator.hpp"
#include <chrono>
#include <functional>
#include <optional>
#include <string>

namespace concordia::http {
enum class RelayOp { poll, ack, result, event };

// Trusted adapter output only. Verify issuer, audience, scope, revocation,
// assignment (including current attempt) and owner on every call. Never
// construct a binding from caller-supplied project/agent/session claims.
struct RelayBinding {
	RelayOp op;
	std::string subject, project, resource;
	std::int64_t expires_ms;
};
using RelayVerifier = std::function<std::optional<RelayBinding>(const lapilli::http::ServerRequest&)>;

inline std::optional<RelayBinding> verified_relay(const RelayVerifier& verify,
	const lapilli::http::ServerRequest& r, const RequestContext& ctx) {
	if (!verify || !direct_local(r, ctx) || r.header("x-concordia-admin-token") ||
		r.header("x-excubitor-token") || r.header("cookie") || r.header("x-concordia-owner-stamp")) return {};
	int headers = 0;
	for (const auto& field : r.headers) {
		auto name = field.first;
		for (auto& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		if (name == "authorization" || name == "x-concordia-session-id" || name == "x-concordia-session-secret") ++headers;
	}
	const auto bearer = r.header("authorization");
	const auto sid = r.header("x-concordia-session-id");
	const auto secret = r.header("x-concordia-session-secret");
	if (bearer) {
		if (headers != 1 || sid || secret || !bearer->starts_with("Bearer ") || bearer->size() <= 7) return {};
	} else if (headers != 2 || !sid || !secret || sid->empty() || secret->empty()) return {};
	try {
		auto grant = verify(r);
		const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
		if (!grant || grant->expires_ms <= now || grant->subject.empty() || grant->project.empty() ||
			grant->resource.empty() || grant->resource.find_first_not_of(
				"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_:-") != std::string::npos) return {};
		if (grant->op == RelayOp::event ? (!sid || *sid != grant->resource) : !bearer) return {};
		return grant;
	} catch (...) {
		return {};
	}
}
} // namespace concordia::http
