// Domain: runtime-orchestration
#include "app/relay_health_runtime.hpp"

#include <algorithm>

namespace concordia::app {

using lapilli::json::Json;
using relay_health::Surface;

namespace {

constexpr std::chrono::milliseconds kTick{60000};

Json drops_json(const std::vector<relay_health::DropCounts>& drops) {
	Json out = Json::array();
	for (const auto& drop : drops) {
		out.push_back(Json{{"reason", drop.reason}, {"count", drop.count}, {"lastAt", drop.last_at}, {"lastDetail", drop.last_detail ? Json(*drop.last_detail) : Json(nullptr)}});
	}
	return out;
}

} // namespace

RelayHealth::RelayHealth(RelayHealthDeps deps) : deps_(std::move(deps)), periodic_("relay health", kTick, [this] { tick(); }, deps_.log) {}

std::vector<Surface> RelayHealth::surfaces(std::int64_t now_sec) {
	std::vector<Surface> out;
	const auto add = [&](Surface surface, const std::vector<relay_health::ExpectedMessage>& undelivered, bool unknown) {
		surface.judged = relay_health::judge(now_sec, undelivered, surface.last_delivered_ts);
		const auto drops = surface.channel_id ? deps_.sends->drops(*surface.channel_id) : std::vector<relay_health::DropCounts>{};
		surface.drops = drops_json(drops);
		if (surface.judged.state == "stalled") {
			if (unknown) surface.reasons.push_back("result_unknown");
			for (const auto& drop : drops) surface.reasons.push_back(drop.reason);
			if (surface.reasons.empty()) surface.reasons.push_back("unknown_no_drop_record");
		}
		out.push_back(std::move(surface));
	};
	if (deps_.ledgers) {
		for (const auto& reading : deps_.ledgers->read(now_sec)) {
			add({reading.id, reading.label, reading.channel_id, reading.last_delivered_ts, {}, {}, {}}, reading.undelivered, reading.result_unknown);
		}
	}
	const auto from_ledgers = out;
	for (const auto& channel : deps_.sends->channels()) {
		//同じチャンネルの滞りを台帳の側がもう言っているなら、2 度言わない
		const bool told = std::any_of(from_ledgers.begin(), from_ledgers.end(), [&](const auto& s) { return s.channel_id == channel.id && s.judged.state != "ok"; });
		if (!told) add({"channel:" + channel.id, "", channel.id, channel.last_delivered_ts, {}, {}, {}}, channel.undelivered, false);
	}
	relay_health::sort_surfaces(out);
	return out;
}

Json RelayHealth::snapshot() {
	const auto now_sec = deps_.now_ms() / 1000;
	return relay_health::snapshot_json(surfaces(now_sec), drops_json(deps_.sends->totals()), now_sec);
}

RelayHealth::Tick RelayHealth::tick() {
	const auto now_sec = deps_.now_ms() / 1000;
	//旗が切でも見ておく (表に時刻の無い行は、最初に見た時刻から数える)
	auto all = surfaces(now_sec);
	std::erase_if(all, [](const auto& s) { return s.judged.state != "stalled"; });
	Tick out{all.size(), 0};
	if (!deps_.post) return out;
	std::vector<std::string> ids;
	for (const auto& s : all) ids.push_back(s.id);
	ids = notices_.select(ids);
	std::erase_if(all, [&](const auto& s) { return std::find(ids.begin(), ids.end(), s.id) == ids.end(); });
	if (all.empty()) return out;
	bool posted = false;
	try {
		posted = deps_.post(relay_health::notice_text(all, now_sec));
	} catch (const std::exception& error) {
		if (deps_.log) deps_.log(std::string("relay-health: stall notice post threw: ") + error.what());
	}
	notices_.settle(ids, posted);
	if (posted) out.notified = ids.size();
	else if (deps_.log) deps_.log("relay-health: stall notice not posted surfaces=" + std::to_string(ids.size()));
	return out;
}

} // namespace concordia::app
