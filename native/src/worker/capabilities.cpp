// Domain: execution-worker
// @implements SPEC-CC-WORKER-CAPABILITIES
#include "worker/capabilities.hpp"

#include "nexus/report_body.hpp"
#include "state_mirror/envelope.hpp"

#include <lapilli/crypto.hpp>

#include <set>

namespace concordia::worker {

using lapilli::Json;
namespace body = nexus::body;

namespace {

constexpr std::size_t kMaxBody = std::size_t{128} * 1024;
constexpr std::size_t kMaxCapabilities = 200;
constexpr std::int64_t kLongest = 60LL * 60 * 1000;	//これより長い期限は受けない。申告が止まっても、古い能力が残り続けないように
constexpr std::int64_t kClockSlack = 60'000;

} // namespace

std::string Capabilities::declare(const std::string& text) {
	const auto now = now_ms_();
	std::vector<Json> items;
	std::int64_t observed_at = 0;
	std::int64_t expires_at = 0;
	try {
		const auto root = body::parse(text, kMaxBody);
		const std::string top = "body";
		body::strict(root, top, {"schemaVersion", "observedAt", "expiresAt", "settingsVersion", "capabilities"});
		body::schema_version(root, top);
		const auto observed = body::iso_time(root, top, "observedAt", &observed_at);
		const auto expires = body::iso_time(root, top, "expiresAt", &expires_at);
		if (observed_at > now + kClockSlack) body::fail("body.observedAt: is in the future");
		if (expires_at <= observed_at || expires_at > now + kLongest) body::fail("body.expiresAt: must be within an hour");
		std::set<std::string> known;
		for (const auto& one : body::array(root, top, "capabilities", kMaxCapabilities)) {
			const auto path = "body.capabilities[" + std::to_string(items.size()) + "]";
			body::strict(one, path, {"provider", "model", "version", "operations", "efforts", "available", "reason"});
			Json value = one;
			value["observedAt"] = observed;
			value["expiresAt"] = expires;
			value["settingsVersion"] = root.contains("settingsVersion") ? root.at("settingsVersion") : Json(nullptr);
			//組が同じ物は 1 件。番号は組から作るので、申告し直しても変わらない
			const auto number = lapilli::crypto::sha256_hex(Json::array({value.value("provider", Json()), value.value("model", Json()), value.value("version", Json())}).dump()).substr(0, 24);
			Json item{{"subject", "capability/" + number}, {"revision", observed}, {"body", std::move(value)}};
			if (const auto error = state_mirror::item_error(item, state_mirror::kWorkerSource); !error.empty()) body::fail(path + ": " + error);
			if (!known.insert(number).second) body::fail(path + ": the same provider, model and version appear twice");
			items.push_back(std::move(item));
		}
	} catch (const body::Invalid& invalid) {
		return invalid.message;
	}
	const std::lock_guard lock(mutex_);
	//遅れて届いた前の申告で、新しい物を戻さない。期限が切れた後は比べないので、Nexus の時計が戻っても 1 時間で受けられる
	if (now < expires_at_ && observed_at < observed_at_) return "body.observedAt: is older than the declaration in force";
	items_ = std::move(items);
	observed_at_ = observed_at;
	expires_at_ = expires_at;
	return {};
}

std::vector<Json> Capabilities::items() {
	const auto now = now_ms_();
	const std::lock_guard lock(mutex_);
	if (now >= expires_at_) items_.clear();
	return items_;
}

std::optional<std::int64_t> Capabilities::until() {
	const auto now = now_ms_();
	const std::lock_guard lock(mutex_);
	return now < expires_at_ ? std::optional(expires_at_) : std::nullopt;
}

} // namespace concordia::worker
