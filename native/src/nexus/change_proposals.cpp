// Domain: nexus-intake
#include "nexus/change_proposals.hpp"

#include "nexus/secret_shapes.hpp"
#include "nexus/usage.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <utility>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::size_t kMaxBody = 512 * 1024;
constexpr std::size_t kMaxContent = 128 * 1024;
constexpr std::size_t kMaxReason = 2000;
constexpr std::size_t kMaxRuleChars = 4000;	//辞書のルールの instructions の上限と同じ
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;

constexpr const char* kDdl = R"(CREATE TABLE nexus_change_proposals (
	id TEXT PRIMARY KEY, site_id TEXT NOT NULL, proposal_id TEXT NOT NULL, kind TEXT NOT NULL CHECK (kind IN ('skill', 'memory', 'rule', 'inject')), target_key TEXT NOT NULL,
	base_version TEXT, content TEXT NOT NULL, fingerprint TEXT NOT NULL, reason TEXT NOT NULL, shared_by_owner INTEGER NOT NULL, proposed_at INTEGER NOT NULL, received_at INTEGER NOT NULL,
	state TEXT NOT NULL CHECK (state IN ('pending', 'accepted', 'rejected')), decided_at INTEGER, decided_by TEXT, note TEXT, result_version TEXT, delivered_at INTEGER,
	UNIQUE (site_id, proposal_id)
);
CREATE INDEX idx_nexus_change_proposals_state ON nexus_change_proposals(state, received_at))";

lapilli::sqlite::Database with_schema(lapilli::sqlite::Database db) {
	org::ensure_table(db, "nexus_change_proposals", kDdl);
	return db;
}

//再送かどうかを見分ける値 (時刻は入れない)
std::string fingerprint(const ChangeProposal& p) {
	return lapilli::crypto::sha256_hex(lapilli::json::stringify(Json::array({p.kind, p.key, org::or_null(p.base_version), p.content, p.reason})));
}

std::optional<std::int64_t> optional_time(const Json& row, const char* column) {
	const auto& value = row.at(column);
	return value.is_null() ? std::nullopt : std::optional(value.get<std::int64_t>());
}

ProposalRow row_of(const Json& row) {
	const auto text = [&](const char* column) { return row.at(column).get<std::string>(); };
	return {text("id"), text("site_id"),
		{text("proposal_id"), text("kind"), text("target_key"), org::text_of(row, "base_version"), text("content"), text("reason"), row.at("proposed_at").get<std::int64_t>(),
			row.at("shared_by_owner") == 1},
		text("state"), row.at("received_at").get<std::int64_t>(), optional_time(row, "decided_at"), org::text_of(row, "decided_by"), org::text_of(row, "note"), org::text_of(row, "result_version")};
}
std::vector<ProposalRow> rows_of(const std::vector<Json>& rows) {
	std::vector<ProposalRow> out;
	out.reserve(rows.size());
	for (const auto& row : rows) out.push_back(row_of(row));
	return out;
}

} // namespace

bool is_proposal_kind(std::string_view kind) { return kind == "skill" || kind == "memory" || kind == "rule" || kind == "inject"; }

//受け取る側がファイルの名前に使っても外へ出ないように、道の区切りと .. を許さない
bool is_proposal_key(std::string_view key) {
	const auto plain = [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
	return !key.empty() && key.size() <= 64 && plain(key[0]) && key.find("..") == std::string_view::npos &&
		std::all_of(key.begin(), key.end(), [&](char c) { return plain(c) || c == '.' || c == '_' || c == '-'; });
}

Parsed<ChangeProposal> parse_change_proposal(std::string_view text, std::int64_t now_ms) {
	try {
		const Json root = body::parse(text, kMaxBody);
		const std::string top = "body";
		body::strict(root, top, {"schemaVersion", "proposalId", "kind", "key", "baseVersion", "content", "reason", "proposedAt", "sharedByOwner"});
		body::schema_version(root, top);
		ChangeProposal out;
		out.proposal_id = body::token(root, top, "proposalId", 200);
		out.kind = body::one_of(root, top, "kind", {"skill", "memory", "rule", "inject"});
		out.key = body::text(root, top, "key", 1, 64);
		if (!is_proposal_key(out.key)) body::fail("body.key: only letters, digits and ._- are allowed");
		//書き忘れを「新しく作る」と読まない
		if (!root.contains("baseVersion")) body::fail("body.baseVersion: required (null for a new entry)");
		if (!root.at("baseVersion").is_null()) out.base_version = body::token(root, top, "baseVersion", 100);
		out.content = body::text(root, top, "content", 1, kMaxContent);
		if (lapilli::text::js_trim(out.content).empty()) body::fail("body.content: must not be blank");
		if (out.kind == "rule" && lapilli::text::js_length(out.content) > kMaxRuleChars) body::fail("body.content: at most " + std::to_string(kMaxRuleChars) + " characters for a rule");
		out.reason = body::text(root, top, "reason", 1, kMaxReason);
		body::iso_time(root, top, "proposedAt", &out.proposed_at);
		if (out.proposed_at < 0 || out.proposed_at > now_ms + kFutureSlackMs) body::fail("body.proposedAt: out of range");
		if (out.kind == "memory") {
			out.shared_by_owner = root.contains("sharedByOwner") && body::boolean(root, top, "sharedByOwner");
			if (!out.shared_by_owner) body::fail("body.sharedByOwner: must be true for a memory (the owner has to agree before it leaves their Nexus)");
		} else if (root.contains("sharedByOwner")) {
			body::fail("body.sharedByOwner: only for a memory");
		}
		for (const auto& [key, value] : {std::pair{"key", &out.key}, std::pair{"content", &out.content}, std::pair{"reason", &out.reason}}) {
			if (const auto shape = find_secret_shape(*value)) body::fail(std::string("body.") + key + ": looks like a credential (" + std::string(*shape) + ")");
		}
		return {std::move(out), {}};
	} catch (const body::Invalid& invalid) {
		return {std::nullopt, invalid.message};
	}
}

ProposalStore::ProposalStore(lapilli::sqlite::Database db, std::int64_t keep_days)
	: store_(with_schema(std::move(db)), {"shared_by_owner", "proposed_at", "received_at", "decided_at", "delivered_at", "n"}), keep_ms_(keep_days * kDayMs) {}

ProposalStore::PutResult ProposalStore::put(const std::string& site_id, const ChangeProposal& p, std::int64_t now_ms, const std::function<std::string()>& new_id) {
	const auto print = fingerprint(p);
	return store_.write([&](org::Tx& tx) -> PutResult {
		if (const auto known = tx.first("SELECT id, state, fingerprint FROM nexus_change_proposals WHERE site_id = ? AND proposal_id = ?", {site_id, p.proposal_id})) {
			const bool same = known->at("fingerprint") == Json(print);
			return {same ? PutResult::Status::duplicate : PutResult::Status::id_reused, known->at("id").get<std::string>(), known->at("state").get<std::string>()};
		}
		const auto pending = tx.first("SELECT COUNT(*) AS n FROM nexus_change_proposals WHERE site_id = ? AND state = 'pending'", {site_id});
		if (pending->at("n").get<std::int64_t>() >= static_cast<std::int64_t>(kMaxPendingProposals)) return {PutResult::Status::too_many_pending, {}, {}};
		const auto id = new_id();
		tx.exec("INSERT INTO nexus_change_proposals (id, site_id, proposal_id, kind, target_key, base_version, content, fingerprint, reason, shared_by_owner, proposed_at, received_at, state) "
				"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending')",
			{id, site_id, p.proposal_id, p.kind, p.key, org::or_null(p.base_version), p.content, print, p.reason, p.shared_by_owner ? 1 : 0, p.proposed_at, now_ms});
		return {PutResult::Status::stored, id, "pending"};
	});
}

std::optional<ProposalRow> ProposalStore::find(const std::string& id) {
	const auto row = store_.read([&](org::Tx& tx) { return tx.first("SELECT * FROM nexus_change_proposals WHERE id = ?", {id}); });
	return row ? std::optional(row_of(*row)) : std::nullopt;
}

std::vector<ProposalRow> ProposalStore::list(const std::optional<std::vector<std::string>>& sites, const std::string& state, const std::string& kind, std::int64_t limit) {
	std::string where = "1 = 1";
	std::vector<Json> params;
	if (sites) {
		where += " AND site_id IN (";
		for (std::size_t i = 0; i < sites->size(); ++i) {
			where += i ? ", ?" : "?";
			params.emplace_back((*sites)[i]);
		}
		where += ")";
	}
	for (const auto& [column, value] : {std::pair{"state", &state}, std::pair{"kind", &kind}}) {
		if (value->empty()) continue;
		where += std::string(" AND ") + column + " = ?";
		params.emplace_back(*value);
	}
	params.emplace_back(limit);
	return rows_of(store_.read([&](org::Tx& tx) { return tx.query("SELECT * FROM nexus_change_proposals WHERE " + where + " ORDER BY received_at DESC, rowid DESC LIMIT ?", params); }));
}

bool ProposalStore::decide(const std::string& id, const ProposalDecision& decision, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) {
		return tx.exec("UPDATE nexus_change_proposals SET state = ?, decided_at = ?, decided_by = ?, note = ?, result_version = ?, "
					   "content = CASE WHEN kind = 'memory' THEN '' ELSE content END WHERE id = ? AND state = 'pending'",
				   {decision.accepted ? "accepted" : "rejected", now_ms, decision.actor, org::or_null(decision.note), org::or_null(decision.result_version), id}) > 0;
	});
}

std::vector<ProposalRow> ProposalStore::undelivered(const std::string& site_id) {
	return rows_of(store_.read([&](org::Tx& tx) {
		return tx.query("SELECT * FROM nexus_change_proposals WHERE site_id = ? AND state <> 'pending' AND delivered_at IS NULL ORDER BY decided_at, rowid LIMIT ?",
			{site_id, static_cast<std::int64_t>(kProposalResultBatch)});
	}));
}

std::int64_t ProposalStore::ack(const std::string& site_id, const std::vector<std::string>& proposal_ids, std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) {
		std::int64_t acked = 0;
		for (const auto& id : proposal_ids) {
			acked += tx.exec("UPDATE nexus_change_proposals SET delivered_at = ? WHERE site_id = ? AND proposal_id = ? AND state <> 'pending' AND delivered_at IS NULL", {now_ms, site_id, id});
		}
		return acked;
	});
}

std::int64_t ProposalStore::sweep(std::int64_t now_ms) {
	return store_.write([&](org::Tx& tx) { return tx.exec("DELETE FROM nexus_change_proposals WHERE state <> 'pending' AND decided_at < ?", {now_ms - keep_ms_}); });
}

} // namespace concordia::nexus
