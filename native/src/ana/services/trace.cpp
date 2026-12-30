// Domain: ana-engine
// @spec ANA-Cc (運営エンジン) の実装の決めごと / 5. 組み込みと設定 / 5.4 カード・画面・計測
#include "ana/services/trace.hpp"

#include <set>

namespace concordia::ana {

namespace {

constexpr std::size_t kMaxCalls = 256;

//親は必ず先に出る順に並ぶ約束なので、前から見れば循環も孤立も見つかる
bool connected(const CallRecord& record) {
	if (record.below.size() > kMaxCalls) return false;
	std::set<std::string> seen{record.call};
	for (const auto& call : record.below) {
		if (!seen.contains(call.parent_call.value_or(record.call))) return false;
		if (!seen.insert(call.call).second) return false;
	}
	return true;
}

} // namespace

void check_trace(CallRecord& record) {
	//提供者は起点の行も入れて返す。Cc の側の記録と同じ呼び出しなので、下位には数えない
	std::erase_if(record.below, [&record](const TraceCall& call) { return call.call == record.call && !call.parent_call; });
	if (connected(record)) return;
	record.below.clear();
	record.chain_state = "invalid";
}

Json to_json(const CallRecord& record) {
	Json out = {{"chain", record.chain}, {"call", record.call}, {"service", record.service}, {"operation", std::string(name_of(record.operation))},
		{"subject", record.subject}, {"observed", record.observed}, {"chainState", record.chain_state}};
	if (!record.kick.empty()) out["kick"] = record.kick;
	if (!record.error.empty()) out["error"] = record.error;
	Json below = Json::array();
	for (const auto& call : record.below) {
		Json row = {{"call", call.call}, {"parent", call.parent_call.value_or(record.call)}, {"from", call.from}, {"to", call.to}, {"operation", call.operation},
			{"observed", call.observed}, {"error", call.error}};
		if (call.redacted) row["redacted"] = true;
		else {
			row["summary"] = call.summary;
			if (call.subject) row["subject"] = *call.subject;
			if (call.resource) row["resource"] = *call.resource;
			if (call.ref) row["ref"] = *call.ref;
		}
		if (call.code) row["code"] = *call.code;
		below.push_back(std::move(row));
	}
	if (!below.empty()) out["below"] = std::move(below);
	return out;
}

} // namespace concordia::ana
