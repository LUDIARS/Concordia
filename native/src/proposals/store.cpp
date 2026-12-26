// Domain: governance
#include "proposals/store.hpp"

#include <array>

namespace concordia::proposals {

namespace {

using org::Tx;

struct Table {
	const char* name;
	const char* ddl;
};

//TS 版の移行を全部当てた後の形 (列は parity/tools/launch-proposals.mjs の期待値と照らす)
constexpr std::array<Table, 4> kTables = {{
	{"launch_proposals",
		"CREATE TABLE launch_proposals(id TEXT PRIMARY KEY,kind TEXT NOT NULL CHECK (kind IN ('owner-task', 'kaizen-fix', 'agent-request')),"
		"source_key TEXT NOT NULL UNIQUE,project TEXT,title TEXT NOT NULL,body TEXT NOT NULL,task_reference TEXT,preferred_target TEXT,origin_ref TEXT,issuer TEXT,"
		"state TEXT NOT NULL CHECK (state IN ('pending', 'site_pending', 'approved', 'launched', 'launch_failed', 'dismissed', 'expired')),"
		"selected_stages_json TEXT,selected_commander TEXT,selected_target TEXT,run_note TEXT,ticket_id TEXT,launched_session_id TEXT,launch_error TEXT,"
		"dismiss_reason TEXT,target_site_id TEXT,site_proposal_id TEXT,hq_proposal_id TEXT,created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,"
		"expires_at INTEGER NOT NULL);CREATE INDEX idx_launch_proposals_state_created ON launch_proposals(state, created_at DESC);"
		"CREATE INDEX idx_launch_proposals_pending_expires ON launch_proposals(state, expires_at);"
		"CREATE INDEX idx_launch_proposals_target_site ON launch_proposals(target_site_id, state);"
		"CREATE INDEX idx_launch_proposals_hq_proposal ON launch_proposals(hq_proposal_id)"},
	{"owner_tickets",
		"CREATE TABLE owner_tickets(id TEXT PRIMARY KEY,issued_at INTEGER NOT NULL,issued_via TEXT NOT NULL,evidence TEXT NOT NULL,issued_by TEXT NOT NULL,"
		"proposal_id TEXT NOT NULL,request_id TEXT NOT NULL,project TEXT,consumed_at INTEGER NOT NULL,launched_session_id TEXT,UNIQUE (proposal_id, request_id));"
		"CREATE INDEX idx_owner_tickets_issued_at ON owner_tickets(issued_at DESC);CREATE INDEX idx_owner_tickets_proposal ON owner_tickets(proposal_id)"},
	{"owner_device_keys",
		"CREATE TABLE owner_device_keys(id TEXT PRIMARY KEY,name TEXT NOT NULL,key_hash TEXT NOT NULL UNIQUE,issued_at INTEGER NOT NULL,revoked_at INTEGER,"
		"last_used_at INTEGER);CREATE INDEX idx_owner_device_keys_active ON owner_device_keys(revoked_at, issued_at DESC)"},
	{"owner_entry_receipts",
		"CREATE TABLE owner_entry_receipts(endpoint TEXT NOT NULL,request_id TEXT NOT NULL,status_code INTEGER NOT NULL,response_json TEXT NOT NULL,"
		"created_at INTEGER NOT NULL,PRIMARY KEY (endpoint, request_id));CREATE INDEX idx_owner_entry_receipts_created ON owner_entry_receipts(created_at DESC)"},
}};

constexpr const char* kSelect =
	"SELECT id,kind,source_key,project,title,body,task_reference,preferred_target,origin_ref,issuer,state,selected_stages_json,selected_commander,"
	"selected_target,run_note,ticket_id,launched_session_id,launch_error,dismiss_reason,target_site_id,site_proposal_id,hq_proposal_id,created_at,updated_at,"
	"expires_at FROM launch_proposals ";
constexpr const char* kTicketSelect =
	"SELECT id,issued_at,issued_via,evidence,issued_by,proposal_id,request_id,project,consumed_at,launched_session_id FROM owner_tickets ";

//知っている工程だけの配列。読めない・1 つも無ければ null
Json stages_json(const Json& raw) {
	const auto parsed = raw.is_string() ? lapilli::json::try_parse(raw.get<std::string>()) : std::nullopt;
	if (!parsed || !parsed->is_array()) return nullptr;
	Json out = Json::array();
	for (const auto& stage : *parsed) {
		if (stage.is_string() && contains(stages(), stage.get<std::string>())) out.push_back(stage);
	}
	return out.empty() ? Json(nullptr) : out;
}

Json view(const Json& row) {
	Json out = Json::object();
	for (const auto& [name, value] : row.items()) {
		if (name == "selected_stages_json") out["selected_stages"] = stages_json(value);
		else out[name] = value;
	}
	if (const auto commander = org::text_of(out, "selected_commander"); commander && !contains(commanders(), *commander)) out["selected_commander"] = nullptr;
	if (const auto target = org::text_of(out, "selected_target"); target && *target != kLocalTarget && !site_of_target(*target)) out["selected_target"] = nullptr;
	return out;
}

std::optional<Json> row_of(Tx& tx, const std::string& id) {
	const auto row = tx.first(std::string(kSelect) + "WHERE id = ?", {id});
	return row ? std::optional(view(*row)) : std::nullopt;
}
Json required_row(Tx& tx, const std::string& id) {
	auto row = row_of(tx, id);
	if (!row) throw not_found();
	return *row;
}

std::pair<const char*, const char*> proof_columns(OwnerProof proof, const std::string& kind) {
	if (proof == OwnerProof::widget_device) return {"widget-instruction", "widget-caller+owner-device"};
	if (proof == OwnerProof::remote_caller) return {"remote-instruction", "remote-caller-token"};
	//持ち主が登録したタスクは指示、ほかは提案への承認
	return {kind == "owner-task" ? "web-instruction" : "card-approval", "admin-token"};
}

} // namespace

void ensure_schema(lapilli::sqlite::Database& db) {
	for (const auto& table : kTables) org::ensure_table(db, table.name, table.ddl);
}

std::vector<std::string> integer_columns() {
	return {"created_at", "updated_at", "expires_at", "issued_at", "consumed_at", "revoked_at", "last_used_at", "status_code", "total"};
}

Created create_or_find(org::Store& store, const org::Clock& clock, const Draft& raw, std::int64_t days) {
	const auto draft = normalize_draft(raw);
	const auto now = clock.now_ms();
	const auto id = "lp_" + clock.new_uuid();
	return store.write([&](Tx& tx) {
		const auto changed = tx.exec(
			"INSERT INTO launch_proposals(id,kind,source_key,project,title,body,task_reference,preferred_target,origin_ref,issuer,state,created_at,updated_at,expires_at)"
			" VALUES (?,?,?,?,?,?,?,?,?,?,'pending',?,?,?) ON CONFLICT(source_key) DO NOTHING",
			{id, draft.kind, draft.source_key, org::or_null(draft.project), draft.title, draft.body, org::or_null(draft.task_reference),
				org::or_null(draft.preferred_target), org::or_null(draft.origin_ref), org::or_null(draft.issuer), now, now, now + days * kDayMs});
		return Created{view(tx.first(std::string(kSelect) + "WHERE source_key = ?", {draft.source_key}).value()), changed == 1};
	});
}

std::optional<Json> find_proposal(org::Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return row_of(tx, id); });
}

bool has_source_key(org::Store& store, const std::string& source_key) {
	return store.read([&](Tx& tx) { return tx.first("SELECT id FROM launch_proposals WHERE source_key = ? LIMIT 1", {source_key}).has_value(); });
}

std::vector<Json> list_proposals(org::Store& store, const ListQuery& query) {
	std::string where = "WHERE 1 = 1";
	std::vector<Json> params;
	if (query.state) {
		where += " AND state = ?";
		params.emplace_back(*query.state);
	}
	if (query.kind) {
		where += " AND kind = ?";
		params.emplace_back(*query.kind);
	}
	params.emplace_back(query.limit);
	params.emplace_back(query.offset);
	return store.read([&](Tx& tx) {
		std::vector<Json> out;
		for (const auto& row : tx.query(kSelect + where + " ORDER BY created_at DESC, id DESC LIMIT ? OFFSET ?", params)) out.push_back(view(row));
		return out;
	});
}

Approval approve(org::Store& store, const org::Clock& clock, const std::string& id, const RunRequest& request, OwnerProof proof, const std::string& issued_by) {
	const auto now = clock.now_ms();
	return store.write([&](Tx& tx) {
		const auto current = required_row(tx, id);
		const auto state = current.at("state").get<std::string>();
		const auto transition = run_transition(state);
		if (transition == RunTransition::replay) return Approval{Approval::Kind::replay, current};
		if (transition == RunTransition::conflict) throw state_conflict(state);
		const bool retry = state == "launch_failed";
		const auto request_id = request.request_id ? *request.request_id : retry ? "retry:" + clock.new_uuid() : "run:" + id;
		const auto [via, evidence] = proof_columns(proof, current.at("kind").get<std::string>());
		const auto issued = tx.exec(
			"INSERT INTO owner_tickets(id,issued_at,issued_via,evidence,issued_by,proposal_id,request_id,project,consumed_at,launched_session_id)"
			" VALUES (?,?,?,?,?,?,?,?,?,NULL) ON CONFLICT(proposal_id, request_id) DO NOTHING",
			{"ot_" + clock.new_uuid(), now, via, evidence, issued_by, id, request_id, current.at("project"), now});
		const auto ticket = tx.first("SELECT id FROM owner_tickets WHERE proposal_id = ? AND request_id = ?", {id, request_id}).value().at("id");
		//同じ request_id の送り直しでは、失敗した券をもう一度使わない
		if (retry && issued == 0 && ticket == current.at("ticket_id")) return Approval{Approval::Kind::replay_failed, current};
		tx.exec(
			"UPDATE launch_proposals SET state='approved',selected_stages_json=?,selected_commander=?,selected_target=?,run_note=?,ticket_id=?,target_site_id=NULL,"
			"site_proposal_id=NULL,launch_error=NULL,updated_at=? WHERE id=?",
			{lapilli::json::stringify(Json(request.stages)), request.commander, request.target, org::or_null(request.note), ticket, now, id});
		return Approval{Approval::Kind::launch, required_row(tx, id)};
	});
}

Json mark_launched(org::Store& store, std::int64_t now, const std::string& id, const std::string& launched_as) {
	return store.write([&](Tx& tx) {
		tx.exec("UPDATE launch_proposals SET state='launched',launched_session_id=COALESCE(launched_session_id, ?),launch_error=NULL,updated_at=?"
				" WHERE id=? AND state IN ('approved', 'launched')",
			{launched_as, now, id});
		auto row = required_row(tx, id);
		tx.exec("UPDATE owner_tickets SET launched_session_id=? WHERE id=? AND launched_session_id IS NULL", {launched_as, row.at("ticket_id")});
		return row;
	});
}

Json mark_launch_failed(org::Store& store, std::int64_t now, const std::string& id, const std::string& error) {
	return store.write([&](Tx& tx) {
		tx.exec("UPDATE launch_proposals SET state='launch_failed',launch_error=?,updated_at=? WHERE id=? AND state='approved'", {error, now, id});
		return required_row(tx, id);
	});
}

Json dismiss(org::Store& store, std::int64_t now, const std::string& id, const std::optional<std::string>& reason) {
	return store.write([&](Tx& tx) {
		const auto changed = tx.exec("UPDATE launch_proposals SET state='dismissed',dismiss_reason=?,updated_at=? WHERE id=? AND state='pending'",
			{org::or_null(reason), now, id});
		auto row = required_row(tx, id);
		if (changed == 0) throw state_conflict(row.at("state").get<std::string>());
		return row;
	});
}

bool withdraw(org::Store& store, std::int64_t now, const std::string& id, const std::string& reason) {
	return store.write([&](Tx& tx) {
		return tx.exec("UPDATE launch_proposals SET state='dismissed',dismiss_reason=?,updated_at=? WHERE id=? AND state IN ('pending','launch_failed')", {reason, now, id}) == 1;
	});
}

std::int64_t expire_pending(org::Store& store, std::int64_t now) {
	return store.write([&](Tx& tx) { return tx.exec("UPDATE launch_proposals SET state='expired',updated_at=? WHERE state='pending' AND expires_at <= ?", {now, now}); });
}

std::vector<Json> card_rows(org::Store& store, const std::string& kind) {
	return store.read([&](Tx& tx) {
		return tx.query("SELECT source_key,project,title,state,created_at FROM launch_proposals WHERE kind = ? ORDER BY created_at ASC", {kind});
	});
}

DigestItems digest_items(org::Store& store, std::int64_t now, std::int64_t per_kind) {
	DigestItems out;
	const auto rows = store.read([&](Tx& tx) {
		return tx.query("SELECT kind,title,total FROM (SELECT kind,title,COUNT(*) OVER (PARTITION BY kind) AS total,"
						"ROW_NUMBER() OVER (PARTITION BY kind ORDER BY created_at DESC, id DESC) AS item_rank FROM launch_proposals"
						" WHERE state='pending' AND expires_at > ?) AS ranked WHERE item_rank <= ? ORDER BY kind, item_rank",
			{now, per_kind});
	});
	for (const auto& row : rows) {
		const auto kind = row.at("kind").get<std::string>();
		if (out.counts.empty() || out.counts.back().first != kind) out.counts.emplace_back(kind, row.at("total").get<std::int64_t>());
		out.items.emplace_back(kind, row.at("title").get<std::string>());
	}
	return out;
}

std::vector<Json> list_tickets(org::Store& store, const std::optional<std::string>& proposal_id, std::int64_t limit, std::int64_t offset) {
	const std::string order = " ORDER BY issued_at DESC, id DESC LIMIT ? OFFSET ?";
	return store.read([&](Tx& tx) {
		if (proposal_id) return tx.query(kTicketSelect + ("WHERE proposal_id = ?" + order), {*proposal_id, limit, offset});
		return tx.query(kTicketSelect + order, {limit, offset});
	});
}

std::optional<Receipt> find_receipt(org::Store& store, const std::string& endpoint, const std::string& request_id) {
	const auto row = store.read([&](Tx& tx) {
		return tx.first("SELECT status_code,response_json FROM owner_entry_receipts WHERE endpoint = ? AND request_id = ?", {endpoint, request_id});
	});
	if (!row) return std::nullopt;
	return Receipt{row->at("status_code").get<int>(), lapilli::json::parse(row->at("response_json").get<std::string>())};
}

void save_receipt(org::Store& store, std::int64_t now, const std::string& endpoint, const std::string& request_id, const Receipt& receipt) {
	store.write([&](Tx& tx) {
		return tx.exec("INSERT INTO owner_entry_receipts(endpoint,request_id,status_code,response_json,created_at) VALUES (?,?,?,?,?)"
					   " ON CONFLICT(endpoint, request_id) DO NOTHING",
			{endpoint, request_id, receipt.status, lapilli::json::stringify(receipt.body), now});
	});
}

} // namespace concordia::proposals
