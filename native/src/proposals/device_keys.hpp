// Domain: governance
// 本人のウィジェットの端末の鍵 (TS 版 src/owner-widget-entry/device-key-{domain,repo,service}.ts。計画の決定 70、P9-8)。
// 保存するのは SHA-256 だけ。鍵そのものは発行の答えで 1 回だけ返し、一覧・ログ・知らせには出さない。有効な鍵が 1 本も無ければ全部断る。
// Thread-safety: thread-safe
#pragma once
#include "proposals/domain.hpp"

#include <functional>
#include <mutex>

namespace concordia::proposals {

inline constexpr std::string_view kDeviceKeyUnavailable = "owner_device_key_unavailable";

class DeviceKeys {
public:
	//notify は、合わない鍵が 3 回続くたびに呼ぶ (鍵は渡さない)。投げても照合の答えは変えない
	DeviceKeys(org::Store& store, org::Clock clock, std::function<void(const std::string& text)> notify = {});

	struct Issued {
		Json key;
		std::string plaintext;
	};
	std::vector<Json> list() const;
	Issued issue(const Json* name);	//だめな名前は ProposalError (400)
	Json revoke(const std::string& id);	//無ければ ProposalError (404)
	//通れば nullopt、断るなら理由 (no_active_keys・missing・invalid・revoked)
	std::optional<std::string> reject(const std::optional<std::string>& presented, const std::string& endpoint);

private:
	org::Store& store_;
	org::Clock clock_;
	std::function<void(const std::string&)> notify_;
	std::mutex mutex_;
	int failures_ = 0;	//続けて合わなかった回数
};

} // namespace concordia::proposals
