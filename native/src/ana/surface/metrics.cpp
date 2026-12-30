// Domain: ana-engine
#include "ana/surface/metrics.hpp"

#include <algorithm>
#include <optional>

namespace concordia::ana::surface {

namespace {

std::string text_of(const Json& body, const char* key) {
	const auto found = body.find(key);
	return found != body.end() && found->is_string() ? found->get<std::string>() : std::string();
}

std::string decision_key(const Json& body) { return text_of(body, "decision") + "." + std::to_string(body.value("rev", std::int64_t{0})); }

//始まりを引いて消す。始まりを見ていなければ空
std::optional<std::int64_t> take(std::map<std::string, std::int64_t>& from, const std::string& key) {
	const auto node = from.extract(key);
	return node ? std::optional(node.mapped()) : std::nullopt;
}

//件数と、中央・90%・最大 (最近い順位の値。間を補わない)
Json spread(std::vector<std::int64_t> values) {
	Json out = {{"count", values.size()}};
	if (values.empty()) return out;
	std::ranges::sort(values);
	const auto rank = [&values](std::size_t percent) { return values[(values.size() * percent + 99) / 100 - 1]; };
	out["medianMs"] = rank(50);
	out["p90Ms"] = rank(90);
	out["maxMs"] = values.back();
	return out;
}

} // namespace

void Metrics::add(const HistoryEntry& entry) {
	if (entry.at >= until_) return;
	const bool counted = entry.at >= since_;
	const auto& kind = entry.kind;
	if (counted) ++counts_[kind];
	if (kind == "decision.opened") opened_[decision_key(entry.body)] = entry.at;
	if (kind == "kick.sent") sent_[text_of(entry.body, "kick")] = entry.at;
	if (kind == "kick.not-accepted") {
		dropped_.insert(text_of(entry.body, "kick"));
		take(sent_, text_of(entry.body, "kick"));
	}
	if (kind == "decision.allowed" || kind == "decision.denied") {
		const auto from = take(opened_, decision_key(entry.body));
		if (counted && from) waits_.push_back(entry.at - *from);
	}
	if (kind == "decision.expired" || kind == "decision.superseded") take(opened_, decision_key(entry.body));
	if (kind.starts_with("result.") && kind != "result.rejected") {
		const auto from = take(sent_, text_of(entry.body, "kick"));
		if (counted && from) works_.push_back(entry.at - *from);
	}
	if (!counted) return;
	if (kind == "kick.prepared" && dropped_.contains(text_of(entry.body, "previous"))) ++reissued_;
	if (kind == "run.held") ++held_[text_of(entry.body, "reason")];
	if (kind == "call") {
		const auto operation = text_of(entry.body, "operation");
		if (operation == "GetStatus" || operation == "GetResult") ++queries_;
	}
}

Json Metrics::result() const {
	const auto count = [this](const char* kind) {
		const auto found = counts_.find(kind);
		return found == counts_.end() ? std::int64_t{0} : found->second;
	};
	Json held = Json::object();
	for (const auto& [reason, times] : held_) held[reason] = times;
	return {{"since", format_time(since_)}, {"until", format_time(until_)},
		{"runs", {{"started", count("run.started")}, {"completed", count("run.completed")}, {"failed", count("run.failed")}, {"cancelled", count("run.cancelled")},
			{"timedOut", count("run.timed_out")}}},
		{"results", {{"succeeded", count("result.succeeded")}, {"failed", count("result.failed")}, {"cancelled", count("result.cancelled")},
			{"timedOut", count("result.timed_out")}}},
		{"requests", {{"sent", count("kick.sent")}, {"notAccepted", count("kick.not-accepted")}, {"reissued", reissued_}, {"retried", count("step.retried")}, {"queries", queries_}}},
		{"decisions", {{"opened", count("decision.opened")}, {"allowed", count("decision.allowed")}, {"denied", count("decision.denied")}, {"expired", count("decision.expired")},
			{"kept", count("decision.held")}, {"replaced", count("decision.superseded")}}},
		{"personWait", spread(waits_)}, {"processing", spread(works_)}, {"held", std::move(held)}, {"unmeasured", Json::array({"tokens", "cost"})}};
}

} // namespace concordia::ana::surface
