// Domain: bug-bounty
// @spec バグバウンティ — 報告の受付・AI の仕分け・hotfix・反映通知・個人への AI 予算 / 5. AI の仕分け
#include "bounty/flow.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::bounty {

namespace {

bool contains(const std::vector<std::string>& values, const std::string& value) { return std::find(values.begin(), values.end(), value) != values.end(); }

std::string clipped_reason(const std::string& reason) { return lapilli::text::js_slice(lapilli::text::js_trim(reason), 0, static_cast<long long>(kMaxReasonChars)); }

Json required(Store& store, const std::string& report_id) {
	auto report = store.report(report_id);
	if (!report) throw BountyError("report_not_found");
	return std::move(*report);
}

//判定を変えたときに移る状態。変えられなければ nullopt
std::optional<std::string> status_for(const std::string& verdict, const std::string& current) {
	static const std::vector<std::string> kAccepted = {"accepted", "fix_pending", "fixing", "fix_submitted", "deployed"};
	if (verdict == "accepted") return contains(kAccepted, current) ? current : "accepted";
	if (verdict == "needs_info") return current == "received" ? std::optional<std::string>("needs_info") : std::nullopt;
	return current == "deployed" || current == "withdrawn" ? std::nullopt : std::optional(verdict);
}

} // namespace

//---- 再審と判定の変更

void JudgementService::appeal(const std::string& report_id, const std::optional<std::string>& session_id, const PersonKey& person, const std::string& reason_input) {
	const auto report = required(store_, report_id);
	const auto key = session_id ? std::nullopt : store_.reporter_by_key(person);
	const bool mine = session_id ? report.at("reporter_kind") == "session" && report.at("reporter_session_id") == *session_id
								 : key && report.at("reporter_kind") == "person" && report.at("reporter_id") == key->at("id");
	if (!mine) throw BountyError("not_reporter");
	const auto status = report.at("status").get<std::string>();
	if (status != "rejected" && status != "duplicate" && status != "needs_info") throw BountyError("not_appealable");
	if (!report.at("appeal_requested_at").is_null()) throw BountyError("appeal_used");
	const auto reason = clipped_reason(reason_input);
	if (reason.empty()) throw BountyError("reason_required");
	const auto now = store_.now();
	const HistoryEntry entry{"appeal", session_id ? "ai" : "human", session_id ? session_id : org::text_of(report, "reporter_id"), org::text_of(report, "verdict"), "requested"};
	if (!store_.update(report_id, status, Json{{"appeal_requested_at", now}, {"appeal_reason", reason}}, entry, now)) throw BountyError("state_changed");
	ports_.notify_authority(authority_notice("appeal", report_id));
}

void JudgementService::decide_appeal(const std::string& report_id, const std::string& authority, bool uphold, const std::optional<JudgementChange>& changed,
	const std::string& reason_input) {
	const auto report = required(store_, report_id);
	if (report.at("appeal_requested_at").is_null() || !report.at("appeal_decided_at").is_null()) throw BountyError("no_pending_appeal");
	const auto reason = lapilli::text::js_trim(reason_input);
	if (reason.empty()) throw BountyError("reason_required");
	if (uphold && changed) {
		auto with_reason = *changed;
		with_reason.reason = reason;
		change(report_id, authority, with_reason);
	}
	const auto now = store_.now();
	store_.update(report_id, std::nullopt, Json{{"appeal_decided_at", now}}, HistoryEntry{"appeal", "human", authority, std::nullopt, uphold ? "upheld" : "dismissed"}, now);
	const auto latest = required(store_, report_id);
	ports_.reply(latest, uphold ? "再審の結果、判定を見直しました。\n" + triage_reply(latest) : "バグ報告 `" + report_id + "` の再審の結果、判定は変わりませんでした。");
}

void JudgementService::change(const std::string& report_id, const std::string& authority, const JudgementChange& input) {
	const auto report = required(store_, report_id);
	const auto reason = clipped_reason(input.reason);
	if (reason.empty()) throw BountyError("reason_required");
	const auto status = report.at("status").get<std::string>();
	const auto now = store_.now();
	Json patch = Json::object();
	if (input.severity) patch["severity"] = *input.severity;
	if (input.self_inflicted) patch["self_inflicted"] = *input.self_inflicted ? 1 : 0;
	std::optional<std::string> target;
	if (input.verdict && report.at("verdict") != *input.verdict) {
		target = status_for(*input.verdict, status);
		if (!target) throw BountyError("transition_not_allowed");
		patch["verdict"] = *input.verdict;
		patch["verdict_reason"] = reason;
		patch["duplicate_of"] = nullptr;
		if (*input.verdict == "duplicate") {
			const auto root = input.duplicate_of ? duplicate_root(*input.duplicate_of, [this](const std::string& id) { return store_.report(id); }) : std::nullopt;
			if (!root || root->at("id") == report_id || root->at("project_code") != report.at("project_code")) throw BountyError("duplicate_target_invalid");
			patch["duplicate_of"] = root->at("id");
		}
		if (*target == "accepted" && report.at("project_code").is_null()) throw BountyError("transition_not_allowed");
	}
	if (patch.empty()) throw BountyError("nothing_changed");
	Json before = Json::object();
	for (const char* column : {"verdict", "severity", "self_inflicted", "duplicate_of"}) before[column] = report.at(column);
	auto after = before;
	for (const auto& [column, value] : before.items()) after[column] = patch.contains(column) ? patch.at(column) : value;
	after["reason"] = reason;
	const HistoryEntry entry{"verdict_changed", "human", authority, lapilli::json::stringify(before), lapilli::json::stringify(after)};
	if (target && *target != status) {
		if (!can_move(status, *target)) throw BountyError("transition_not_allowed");
		if (!store_.move(report, *target, patch, {"verdict_changed", "human", authority}, now)) throw BountyError("state_changed");
		//遷移の履歴 (from・to は状態) とは別に、判定の前後を残す
		store_.record(report_id, entry, now);
	} else if (!store_.update(report_id, status, patch, entry, now)) {
		throw BountyError("state_changed");
	}
	if (target == "accepted") fix_.on_accepted(report_id);
}

//---- 反映

std::vector<ResolvedReport> CloseService::on_deployed(const std::string& project, const std::string& code, const std::string& hash, const std::vector<std::string>& pull_requests) {
	std::vector<ResolvedReport> out;
	if (lapilli::text::js_trim(code).empty() || lapilli::text::js_trim(hash).empty()) return out;
	for (const auto& report : store_.awaiting_deploy(project, pull_requests)) {
		const auto closed = finish(report, Json{{"deploy_code", code}, {"deploy_hash", hash}}, {"deployed", "system", code + "@" + hash.substr(0, 12)});
		if (!closed) continue;
		out.push_back({closed->at("id").get<std::string>(), org::text_of(*closed, "public_title").value_or("(題名なし)"),
			display_name(closed->at("reporter_kind").get<std::string>(), store_.public_name_for(*closed))});
	}
	return out;
}

void CloseService::close(const std::string& report_id, const std::string& actor, const std::string& evidence_input) {
	const auto evidence = clipped_reason(evidence_input);
	if (evidence.empty()) throw BountyError("evidence_required");
	const auto report = required(store_, report_id);
	if (!can_move(report.at("status").get<std::string>(), "deployed")) throw BountyError("not_closable");
	if (!finish(report, Json{{"close_evidence", evidence}, {"closed_by", actor}}, {"deployed", "human", actor})) throw BountyError("state_changed");
}

std::optional<Json> CloseService::finish(const Json& report, Json patch, const HistoryEntry& entry) {
	const auto id = report.at("id").get<std::string>();
	const auto now = store_.now();
	patch["deployed_at"] = now;
	if (!store_.move(report, "deployed", patch, entry, now)) return std::nullopt;
	auto closed = store_.report(id);
	const bool delivered = ports_.reply(*closed, deployed_reply(*closed));
	store_.record(id, {"notified", "system", std::nullopt, std::nullopt, delivered ? "deployed_delivered" : "deployed_failed"}, store_.now());
	return closed;
}

void CloseService::tick() {
	for (const auto& report : store_.with_status({"fix_pending", "fixing", "fix_submitted"}, 100)) {
		const bool waiting = org::text_of(report, "actio_task_ref") && org::text_of(report, "project_code") && report.at("actio_done_notified_at").is_null();
		if (!waiting || ports_.task_status(report) != "done") continue;
		const auto id = report.at("id").get<std::string>();
		const auto now = store_.now();
		if (store_.update(id, std::nullopt, Json{{"actio_done_notified_at", now}}, HistoryEntry{"notified", "system", std::nullopt, std::nullopt, "actio_done_authority"}, now)) {
			ports_.notify_authority(authority_notice("actio_done", id));
		}
	}
}

//---- 一式

Bounty::Bounty(lapilli::sqlite::Database db, org::Clock clock, IntakePorts intake_ports, FlowPorts flow_ports)
	: ports_(std::move(flow_ports)), store(std::move(db), std::move(clock)), events(store, intake_ports.projects), intake(store, std::move(intake_ports)), fix(store, ports_),
	  triage(store, ports_, fix), judgement(store, ports_, fix), close(store, ports_) {}

void Bounty::tick() {
	const auto guarded = [&](const char* name, const auto& step) {
		try {
			step();
		} catch (const std::exception& error) {
			if (ports_.log) ports_.log(std::string("bounty ") + name + " failed: " + error.what());
		}
	};
	guarded("triage", [&] { triage.tick(); });
	guarded("fix", [&] { fix.tick(); });
	guarded("close", [&] { close.tick(); });
}

} // namespace concordia::bounty
