// Domain: http-interface
#include "interfaces/assistant_passes.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <tuple>

namespace concordia::interfaces {

void AssistantPasses::sweep(std::int64_t now) {
	std::erase_if(passes_, [&](const auto& item) { return now - item.second.used_at_ms >= (item.second.run_id ? kKeepMs : kLifeMs); });
}

std::optional<std::string> AssistantPasses::issue(const std::string& site_id, const std::string& request_id, const AssistantScope& scope) {
	auto token = "cca_" + lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32));
	const std::lock_guard lock(mutex_);
	const auto now = now_ms_();
	sweep(now);
	const auto own = std::count_if(passes_.begin(), passes_.end(), [&](const auto& item) { return item.second.scope.user_id == scope.user_id; });
	if (passes_.size() >= kTotal || static_cast<std::size_t>(own) >= kPerUser) return std::nullopt;
	passes_.emplace(lapilli::crypto::sha256_hex(token), Pass{site_id, request_id, std::nullopt, scope, now, now, false});
	return token;
}

void AssistantPasses::settle(const std::string& site_id, const std::string& request_id, const std::optional<std::string>& run_id) {
	const std::lock_guard lock(mutex_);
	std::erase_if(passes_, [&](auto& item) {
		auto& pass = item.second;
		if (pass.site_id != site_id || pass.request_id != request_id || pass.run_id) return false;
		pass.run_id = run_id;
		pass.opened_at_ms = now_ms_();
		return !run_id;
	});
}

void AssistantPasses::revoke(const std::string& token) {
	const std::lock_guard lock(mutex_);
	passes_.erase(lapilli::crypto::sha256_hex(token));
}

void AssistantPasses::close(const std::string& site_id, const std::string& run_id) {
	const std::lock_guard lock(mutex_);
	std::erase_if(passes_, [&](const auto& item) { return item.second.site_id == site_id && item.second.run_id == run_id; });
}

void AssistantPasses::forget_site(const std::string& site_id) {
	const std::lock_guard lock(mutex_);
	std::erase_if(passes_, [&](const auto& item) { return item.second.site_id == site_id; });
}

void AssistantPasses::renew(const std::string& site_id, const std::string& run_id, const AssistantScope& scope) {
	const std::lock_guard lock(mutex_);
	for (auto& [hash, pass] : passes_) {
		if (pass.site_id != site_id || pass.run_id != run_id || pass.scope.user_id != scope.user_id) continue;
		pass.scope = scope;
		pass.used_at_ms = now_ms_();
	}
}

std::optional<AssistantScope> AssistantPasses::find(const std::string& token) {
	const auto hash = lapilli::crypto::sha256_hex(token);
	const std::lock_guard lock(mutex_);
	const auto it = passes_.find(hash);
	if (it == passes_.end() || now_ms_() - it->second.used_at_ms >= kLifeMs) return std::nullopt;
	return it->second.scope;
}

std::optional<std::string> AssistantPasses::opener(const std::string& site_id, const std::string& run_id) {
	const std::lock_guard lock(mutex_);
	sweep(now_ms_());
	for (const auto& [hash, pass] : passes_) {
		if (pass.site_id == site_id && pass.run_id == run_id) return pass.scope.user_id;
	}
	return std::nullopt;
}

std::vector<OpenedChat> AssistantPasses::opened_by(const std::string& user_id) {
	const std::lock_guard lock(mutex_);
	const auto now = now_ms_();
	sweep(now);
	std::vector<OpenedChat> out;
	for (const auto& [hash, pass] : passes_) {
		if (pass.run_id && pass.scope.user_id == user_id) out.push_back({pass.site_id, *pass.run_id, now - pass.opened_at_ms, pass.doubted});
	}
	std::sort(out.begin(), out.end(), [](const OpenedChat& a, const OpenedChat& b) { return std::tie(a.site_id, a.run_id) < std::tie(b.site_id, b.run_id); });
	return out;
}

void AssistantPasses::doubt_site(const std::string& site_id) {
	const std::lock_guard lock(mutex_);
	for (auto& [hash, pass] : passes_) {
		if (pass.site_id == site_id) pass.doubted = pass.run_id.has_value();
	}
}

void AssistantPasses::confirm(const std::string& site_id, const std::string& run_id) {
	const std::lock_guard lock(mutex_);
	for (auto& [hash, pass] : passes_) {
		if (pass.site_id == site_id && pass.run_id == run_id) pass.doubted = false;
	}
}

} // namespace concordia::interfaces
