// Domain: nexus-intake
#include "nexus/proposal_review.hpp"

#include "nexus/line_diff.hpp"
#include "shared/iso_time.hpp"

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

Json time_json(const std::optional<std::int64_t>& at) { return at ? Json(shared::format_iso_ms(*at)) : Json(nullptr); }
Json version_json(const std::optional<DictionaryEntry>& entry) { return entry ? Json(entry->version) : Json(nullptr); }

bool matches(const std::optional<std::string>& base, const std::optional<DictionaryEntry>& current) { return current ? base == current->version : !base; }

//今そのまま採用できない理由。採用できるなら null
Json blocked_by(const ProposalRow& row, bool supported, const std::optional<DictionaryEntry>& current) {
	if (row.state != "pending") return nullptr;
	if (!supported) return "dictionary_kind_unavailable";
	if (current && current->content == row.proposal.content) return nullptr;
	return matches(row.proposal.base_version, current) ? Json(nullptr) : Json("base_version_outdated");
}

Json row_json(const ProposalRow& row, bool supported, const std::optional<DictionaryEntry>& current) {
	const auto& p = row.proposal;
	const auto blocked = blocked_by(row, supported, current);
	return Json{{"id", row.id}, {"siteId", row.site_id}, {"proposalId", p.proposal_id}, {"kind", p.kind}, {"key", p.key}, {"baseVersion", org::or_null(p.base_version)},
		{"currentVersion", version_json(current)}, {"outdated", blocked == Json("base_version_outdated")}, {"blockedBy", blocked}, {"reason", p.reason}, {"sizeBytes", p.content.size()},
		{"state", row.state}, {"proposedAt", shared::format_iso_ms(p.proposed_at)}, {"receivedAt", shared::format_iso_ms(row.received_at)}, {"decidedAt", time_json(row.decided_at)},
		{"decidedBy", org::or_null(row.decided_by)}, {"note", org::or_null(row.note)}, {"resultVersion", org::or_null(row.result_version)}};
}

} // namespace

Json proposal_result_json(const ProposalRow& row) {
	return Json{{"proposalId", row.proposal.proposal_id}, {"kind", row.proposal.kind}, {"key", row.proposal.key}, {"result", row.state}, {"version", org::or_null(row.result_version)},
		{"note", org::or_null(row.note)}, {"decidedBy", org::or_null(row.decided_by)}, {"decidedAt", time_json(row.decided_at)}};
}

Json ProposalReview::summary_json(const ProposalRow& row) {
	const bool supported = dictionary_.supports(row.proposal.kind);
	return row_json(row, supported, supported ? dictionary_.current(row.proposal.kind, row.proposal.key) : std::nullopt);
}

Json ProposalReview::detail_json(const ProposalRow& row) {
	const bool supported = dictionary_.supports(row.proposal.kind);
	const auto current = supported ? dictionary_.current(row.proposal.kind, row.proposal.key) : std::nullopt;
	auto out = row_json(row, supported, current);
	out["content"] = row.proposal.content;
	out["current"] = current ? Json{{"version", current->version}, {"content", current->content}} : Json(nullptr);
	out["diff"] = nullptr;
	if (row.state != "pending") return out;	//決まった後の辞書と比べても、採用した変更は見えない
	const auto diff = diff_lines(current ? current->content : "", row.proposal.content);
	Json lines = Json::array();
	for (const auto& line : diff.lines) lines.push_back(Json{{"op", line.op == '+' ? "add" : line.op == '-' ? "remove" : "same"}, {"text", line.text}});
	out["diff"] = Json{{"against", version_json(current)}, {"added", diff.added}, {"removed", diff.removed}, {"coarse", diff.coarse}, {"lines", std::move(lines)}};
	return out;
}

ProposalReview::Outcome ProposalReview::decided(const std::string& id) {
	const auto row = store_.find(id);
	return row ? Outcome{200, Json{{"ok", true}, {"proposal", summary_json(*row)}}} : Outcome{404, Json{{"error", "proposal_not_found"}}};
}

ProposalReview::Outcome ProposalReview::accept(const std::string& id, const std::string& actor, const std::optional<std::string>& note, std::int64_t now_ms) {
	const std::lock_guard lock(mutex_);
	const auto row = store_.find(id);
	if (!row) return {404, Json{{"error", "proposal_not_found"}}};
	const auto& p = row->proposal;
	if (row->state != "pending") return {409, Json{{"error", "proposal_already_decided"}, {"state", row->state}}};
	if (!dictionary_.supports(p.kind)) return {503, Json{{"error", "dictionary_kind_unavailable"}, {"kind", p.kind}}};
	//受けるときにも確かめているが、辞書に入れる直前にもう 1 度見る
	if (p.kind == "memory" && !p.shared_by_owner) return {409, Json{{"error", "owner_consent_required"}}};
	const auto outdated = [&](const std::optional<DictionaryEntry>& current) {
		return Outcome{409, Json{{"error", "base_version_outdated"}, {"baseVersion", org::or_null(p.base_version)}, {"currentVersion", version_json(current)}}};
	};
	const auto current = dictionary_.current(p.kind, p.key);
	std::string version;
	if (current && current->content == p.content) {
		version = current->version;
	} else {
		if (!matches(p.base_version, current)) return outdated(current);
		const auto written = dictionary_.write({p.kind, p.key, p.base_version, p.content, row->site_id + "/" + p.proposal_id, row->site_id, actor});
		if (written.status == DictionaryWriteResult::Status::conflict) return outdated(dictionary_.current(p.kind, p.key));
		if (written.status == DictionaryWriteResult::Status::refused) return {422, Json{{"error", "dictionary_refused"}, {"reason", written.reason}}};
		version = written.version;
	}
	store_.decide(id, {true, actor, note, version}, now_ms);
	return decided(id);
}

ProposalReview::Outcome ProposalReview::reject(const std::string& id, const std::string& actor, const std::string& reason, std::int64_t now_ms) {
	const std::lock_guard lock(mutex_);
	const auto row = store_.find(id);
	if (!row) return {404, Json{{"error", "proposal_not_found"}}};
	if (!store_.decide(id, {false, actor, reason, std::nullopt}, now_ms)) return {409, Json{{"error", "proposal_already_decided"}, {"state", row->state}}};
	return decided(id);
}

} // namespace concordia::nexus
