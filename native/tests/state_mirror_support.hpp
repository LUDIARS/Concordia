// Domain: state-mirror
// 写しのテストで使う部品: 捨てる DB、送る封筒、偽の Revisor。
#pragma once
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "state_mirror/mirror.hpp"
#include "state_mirror/revisor_reporter.hpp"

#include <lapilli/test/check.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace concordia::test {

using lapilli::json::Json;

inline constexpr std::int64_t kMirrorStart = 1798600000000;
inline const state_mirror::Sender kOffice{"env-office", "concordia_worker_office", 3};

struct MirrorWorld {
	TempDb files;
	std::int64_t now = kMirrorStart;
	std::unique_ptr<state_mirror::Mirror> mirror;

	MirrorWorld() { restart(); }
	void restart() { mirror = std::make_unique<state_mirror::Mirror>(files.open(), [this] { return now; }); }
	Json send(const Json& envelope, const state_mirror::Sender& sender = kOffice) { return mirror->receive(sender, envelope.dump()); }
	Json stream() { return mirror->view().at(0); }
	//対象の ID → 中身の status
	std::map<std::string, std::string> shown() {
		std::map<std::string, std::string> out;
		const auto view = mirror->view();
		if (view.empty()) return out;
		for (const auto& item : view.at(0).at("items")) out[item.at("subject").get<std::string>()] = item.at("body").at("checkStatus").get<std::string>();
		return out;
	}
};

inline Json pr_record(const std::string& id, const std::string& check, std::int64_t updated_at) {
	return Json{{"id", id}, {"number", 7}, {"repository", "Example/Free"}, {"title", "題 " + id}, {"body", "本文"}, {"status", "open"}, {"checkStatus", check}, {"headSha", std::string(40, 'a')},
		{"baseRef", "main"}, {"reviewedHeadSha", nullptr}, {"createdAt", shared::format_iso_ms(kMirrorStart)}, {"updatedAt", shared::format_iso_ms(updated_at)}, {"reasons", Json::array({"落ちた"})},
		{"ci", Json::array({Json{{"name", "unit"}, {"status", "passed"}, {"exitCode", 0}, {"durationMs", 12}, {"output", "出力"}}, Json{{"augurLedgerPresent", false}}})},
		{"reviewStages", Json{{"tests", Json{{"completed", true}}}, {"review", Json{{"completed", false}}}}},
		{"decision", Json{{"state", "auto_ok"}, {"riskScore", "12.5"}, {"riskThreshold", 15}, {"blockers", Json::array()}}},
		{"reviewBasis", nullptr}, {"basisInForce", Json{{"reviewPolicyVersion", "p1"}, {"decisionPolicyVersion", "d1"}, {"testDefinitionVersion", "t1"}}}};
}
inline Json pr_item(const std::string& id, const std::string& check, std::int64_t updated_at = kMirrorStart) { return state_mirror::local_pr_item(pr_record(id, check, updated_at)); }

inline Json envelope(const std::string& epoch, std::int64_t sequence, const char* kind, std::int64_t observed_at, Json items = nullptr) {
	Json out{{"schemaVersion", 1}, {"environmentId", kOffice.environment_id}, {"workerId", kOffice.worker_id}, {"generation", kOffice.generation}, {"source", "revisor"}, {"epoch", epoch},
		{"sequence", sequence}, {"kind", kind}, {"observedAt", shared::format_iso_ms(observed_at)}};
	if (!items.is_null()) out["items"] = std::move(items);
	if (std::string_view(kind) == "snapshot") {
		out["part"] = 1;
		out["last"] = true;
	}
	return out;
}

} // namespace concordia::test
