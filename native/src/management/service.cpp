// Domain: management
#include "management/service.hpp"

#include "management/breaker.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <regex>

namespace concordia::management {

namespace {

constexpr const char* kSystemSource = "cc";
constexpr const char* kMissionColumns = "id, name, department_id, project_codes, goal, allowed_kinds, human_gate_kinds, requires_effect_check, allow_ai_only_evidence, "
										"autonomous_evaluation, max_open_requests, daily_request_limit, review_interval_minutes, status, token_hash, created_at, updated_at, revision";
constexpr const char* kRequestColumns = "id, mission_id, request_key, kind, project_code, target_key, purpose, completion_criteria, evidence_seqs, rationale, state, attached_to, "
										"session_id, spawn_id, launch_deadline_at, outcome_summary, outcome_refs, human_note, error, created_at, updated_at, revision, delivered_revision, "
										"discord_message_id";
const std::vector<std::string> kIntegers = {"seq", "observed_at", "revision", "delivered_revision", "launch_deadline_at", "max_open_requests", "daily_request_limit",
	"review_interval_minutes", "requires_effect_check", "allow_ai_only_evidence", "autonomous_evaluation", "acknowledged_seq", "last_observed_at", "last_received_at", "last_seq"};
constexpr const char* kMissionFlags[] = {"requires_effect_check", "allow_ai_only_evidence", "autonomous_evaluation"};

ManagementError not_found(const std::string& what) { return {"not_found", what + "が見つかりません", 404}; }
ManagementError conflict() { return {"conflict", "依頼が同時に更新されました。読み直してください", 409}; }

std::string dump(const Json& value) { return lapilli::json::stringify(value); }

void parse_list(Json& row, const char* column) {
	auto parsed = row.at(column).is_string() ? lapilli::json::try_parse(row.at(column).get<std::string>()) : std::nullopt;
	row[column] = parsed ? std::move(*parsed) : Json::array();
}

Json to_mission(Json row) {
	for (const auto* column : {"project_codes", "allowed_kinds", "human_gate_kinds"}) parse_list(row, column);
	for (const auto* column : kMissionFlags) row[column] = row.at(column) == 1;
	return row;
}

Json to_request(Json row) {
	parse_list(row, "evidence_seqs");
	parse_list(row, "outcome_refs");
	return row;
}

Json to_decision(Json row) {
	parse_list(row, "evidence_seqs");
	return row;
}

//1 つのトランザクションの中の表の読み書き
class Rows {
public:
	explicit Rows(org::Tx& tx) : tx_(tx) {}
	[[nodiscard]] org::Tx& tx() const { return tx_; }

	std::optional<Json> mission(const std::string& column, const std::string& value) {
		auto row = tx_.first(std::string("SELECT ") + kMissionColumns + " FROM management_missions WHERE " + column + " = ?", {value}, kIntegers);
		return row ? std::optional(to_mission(std::move(*row))) : std::nullopt;
	}
	Json must_mission(const std::string& id) {
		auto row = mission("id", id);
		if (!row) throw not_found("任務");
		return *row;
	}
	std::vector<Json> missions() {
		auto rows = tx_.query(std::string("SELECT ") + kMissionColumns + " FROM management_missions ORDER BY created_at DESC", {}, kIntegers);
		for (auto& row : rows) row = to_mission(std::move(row));
		return rows;
	}
	std::int64_t acknowledged(const Json& mission_id) {
		const auto row = tx_.first("SELECT acknowledged_seq FROM management_missions WHERE id = ?", {mission_id}, kIntegers);
		return row ? row->at("acknowledged_seq").get<std::int64_t>() : 0;
	}

	std::optional<Json> event_by_key(const std::string& key) { return tx_.first("SELECT * FROM management_events WHERE event_key = ?", {key}, kIntegers); }
	Json insert_event(const Json& e) {
		std::vector<Json> values;
		for (const auto* column : {"event_key", "source", "kind", "project_code", "target_key", "origin", "parent_request_id", "summary", "ref_url", "observed_at", "created_at"}) {
			values.push_back(e.at(column));
		}
		tx_.exec("INSERT INTO management_events (event_key, source, kind, project_code, target_key, origin, parent_request_id, summary, ref_url, observed_at, created_at) "
				 "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)", values);
		return event_by_key(e.at("event_key").get<std::string>()).value();
	}
	//対象のプロジェクトの変更。tail は AND から始まる条件と並び
	std::vector<Json> events(const char* columns, const Json& projects, const std::string& tail, const std::vector<Json>& more) {
		if (projects.empty()) return {};
		std::vector<Json> params(projects.begin(), projects.end());
		params.insert(params.end(), more.begin(), more.end());
		return tx_.query(std::string("SELECT ") + columns + " FROM management_events WHERE project_code IN (" + marks(projects.size()) + ") " + tail, params, kIntegers);
	}
	std::vector<Json> events_by_seq(const Json& projects, const std::vector<std::int64_t>& seqs) {
		return events("*", projects, "AND seq IN (" + marks(seqs.size()) + ") ORDER BY seq", {seqs.begin(), seqs.end()});
	}
	Json sources(const Json& projects) {
		return events("source, MAX(observed_at) AS last_observed_at, MAX(created_at) AS last_received_at, MAX(seq) AS last_seq", projects, "GROUP BY source ORDER BY source", {});
	}

	std::optional<Json> decision(const Json& mission_id, const std::string& key) {
		auto row = tx_.first("SELECT * FROM management_decisions WHERE mission_id = ? AND decision_key = ?", {mission_id, key}, kIntegers);
		return row ? std::optional(to_decision(std::move(*row))) : std::nullopt;
	}
	void insert_decision(const Json& d) {
		tx_.exec("INSERT INTO management_decisions (id, mission_id, decision_key, verdict, evidence_seqs, rationale, request_id, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
			{d.at("id"), d.at("mission_id"), d.at("decision_key"), d.at("verdict"), dump(d.at("evidence_seqs")), d.at("rationale"), d.at("request_id"), d.at("created_at")});
	}
	std::vector<Json> decisions(const Json& mission_id, std::int64_t limit) {
		auto rows = tx_.query("SELECT * FROM management_decisions WHERE mission_id = ? ORDER BY created_at DESC, id DESC LIMIT ?", {mission_id, limit}, kIntegers);
		for (auto& row : rows) row = to_decision(std::move(row));
		return rows;
	}
	std::set<std::int64_t> covered(const Json& mission_id) {
		std::set<std::int64_t> out;
		for (auto& row : tx_.query("SELECT evidence_seqs FROM management_decisions WHERE mission_id = ?", {mission_id})) {
			const auto decision = to_decision(std::move(row));
			for (const auto& seq : decision.at("evidence_seqs")) out.insert(seq.get<std::int64_t>());
		}
		return out;
	}

	std::vector<Json> requests(const std::string& tail, const std::vector<Json>& params) {
		auto rows = tx_.query(std::string("SELECT ") + kRequestColumns + " FROM management_requests " + tail, params, kIntegers);
		for (auto& row : rows) row = to_request(std::move(row));
		return rows;
	}
	std::optional<Json> request(const std::string& id) { return first(requests("WHERE id = ?", {id})); }
	std::optional<Json> request_by_key(const Json& mission_id, const std::string& key) { return first(requests("WHERE mission_id = ? AND request_key = ?", {mission_id, key})); }
	Json must_request(const std::string& id) {
		auto row = request(id);
		if (!row) throw not_found("依頼");
		return *row;
	}
	Json owned_request(const Json& mission, const std::string& key_or_id) {
		auto row = request_by_key(mission.at("id"), key_or_id);
		if (!row) row = request(key_or_id);
		if (!row || row->at("mission_id") != mission.at("id")) throw not_found("依頼");
		return *row;
	}
	std::int64_t count_requests(const std::string& where, const std::vector<Json>& params) {
		return tx_.first("SELECT COUNT(*) AS n FROM management_requests WHERE " + where, params).value().at("n").get<std::int64_t>();
	}
	std::int64_t active(const Json& mission_id) { return count_requests("mission_id = ? AND state IN (" + quoted(kActiveStates) + ")", {mission_id}); }
	std::int64_t since(const Json& mission_id, std::int64_t at) {
		return count_requests("mission_id = ? AND created_at >= ? AND state NOT IN ('attached', 'rejected')", {mission_id, at});
	}
	void insert_request(const Json& r) {
		std::vector<Json> values;
		std::string names;
		for (const auto& [column, value] : r.items()) {
			names += (names.empty() ? "" : ", ") + column;
			values.push_back(value.is_array() ? Json(dump(value)) : value);
		}
		tx_.exec("INSERT INTO management_requests (" + names + ") VALUES (" + marks(values.size()) + ")", values);
	}
	//revision の照合付きの更新。ほかが先に動かしていれば nullopt
	std::optional<Json> transition(const Json& row, const Json& patch, std::int64_t now) {
		auto next = row;
		next.update(patch);
		next["updated_at"] = now;
		next["revision"] = row.at("revision").get<std::int64_t>() + 1;
		const auto changed = tx_.exec("UPDATE management_requests SET state=?, session_id=?, spawn_id=?, launch_deadline_at=?, outcome_summary=?, outcome_refs=?, human_note=?, "
									  "error=?, updated_at=?, revision=? WHERE id=? AND revision=?",
			{next.at("state"), next.at("session_id"), next.at("spawn_id"), next.at("launch_deadline_at"), next.at("outcome_summary"), dump(next.at("outcome_refs")),
				next.at("human_note"), next.at("error"), now, next.at("revision"), row.at("id"), row.at("revision")});
		return changed == 1 ? std::optional(next) : std::nullopt;
	}

	//Cc 自身の状態の変化を変更列へ積む
	void lifecycle(const Json& request, const std::string& kind, const std::string& summary, std::int64_t now, const char* origin = "system") {
		const auto key = "cc:" + request.at("id").get<std::string>() + ":" + std::to_string(request.at("revision").get<std::int64_t>()) + ":" + kind;
		if (event_by_key(key)) return;
		insert_event(Json{{"event_key", key}, {"source", kSystemSource}, {"kind", kind.substr(0, 41)}, {"project_code", request.at("project_code")},
			{"target_key", request.at("target_key")}, {"origin", origin}, {"parent_request_id", request.at("id")}, {"summary", summary}, {"ref_url", nullptr}, {"observed_at", now},
			{"created_at", now}});
	}
	void require_visible(const Json& mission, const std::vector<std::int64_t>& seqs) {
		if (events_by_seq(mission.at("project_codes"), seqs).size() == seqs.size()) return;
		throw ManagementError("evidence_not_visible", "根拠に任務から見えないイベントが含まれています", 409);
	}
	//人か dots の判断を依頼へ書き、遮断器に結果を数える
	Json persist_action(const Json& request, const Json& mission, const std::string& next_state, const std::string& entry, const std::string& summary, const char* origin,
		std::int64_t now) {
		const auto note = org::text_of(request, "human_note");
		const auto next = transition(request, Json{{"state", next_state}, {"human_note", note && !note->empty() ? *note + "\n" + entry : entry}}, now);
		if (!next) throw conflict();
		lifecycle(*next, "request_" + next_state, summary, now, origin);
		if (next_state == "effect_not_met") breaker::record_result(tx_, false, *next, now);
		if (next_state == "effect_confirmed" || (next_state == "accepted" && mission.at("requires_effect_check") != true)) breaker::record_result(tx_, true, *next, now);
		return *next;
	}

	static std::string marks(std::size_t count) {
		std::string out;
		for (std::size_t i = 0; i < count; ++i) out += i == 0 ? "?" : ",?";
		return out;
	}
	//このファイルの定数だけに使う
	static std::string quoted(const std::vector<std::string>& states) {
		std::string out;
		for (const auto& state : states) out += (out.empty() ? "'" : ",'") + state + "'";
		return out;
	}

private:
	static std::optional<Json> first(std::vector<Json> rows) { return rows.empty() ? std::nullopt : std::optional(std::move(rows.front())); }
	org::Tx& tx_;
};

void require_active(const Json& mission) {
	if (mission.at("status") != "active") throw ManagementError("mission_stopped", "任務は停止中です", 403);
}

bool same_fields(const Json& a, const Json& b, std::initializer_list<const char*> fields) {
	return std::all_of(fields.begin(), fields.end(), [&](const char* field) { return a.at(field) == b.at(field); });
}

std::string join(const std::vector<std::int64_t>& seqs, const char* separator, std::size_t max) {
	std::string out;
	for (std::size_t i = 0; i < std::min(max, seqs.size()); ++i) out += (i == 0 ? "" : separator) + std::to_string(seqs[i]);
	return out;
}

RequestCard card_of(const Json& request, const std::optional<Json>& mission) {
	auto card = request;
	card["mission_name"] = mission ? mission->at("name") : Json("(削除済み任務)");
	card["actions"] = available_human_actions(request.at("state").get<std::string>(), mission && mission->at("requires_effect_check") == true);
	return card;
}

std::string key_of(const Json& request) { return request.at("request_key").get<std::string>(); }

} // namespace

std::string hash_token(const std::string& token) { return lapilli::crypto::sha256_hex(token); }
std::string new_token() { return "ccm_" + lapilli::crypto::base64url_encode(lapilli::crypto::random_bytes(32)); }

void ensure_schema(lapilli::sqlite::Database& db) {
	db.exec(R"SQL(
CREATE TABLE IF NOT EXISTS management_missions (
  id TEXT PRIMARY KEY, name TEXT NOT NULL, department_id TEXT, project_codes TEXT NOT NULL, goal TEXT NOT NULL, allowed_kinds TEXT NOT NULL,
  human_gate_kinds TEXT NOT NULL, requires_effect_check INTEGER NOT NULL DEFAULT 0, max_open_requests INTEGER NOT NULL, daily_request_limit INTEGER NOT NULL,
  review_interval_minutes INTEGER NOT NULL, status TEXT NOT NULL CHECK(status IN ('active', 'stopped')), token_hash TEXT NOT NULL UNIQUE,
  acknowledged_seq INTEGER NOT NULL DEFAULT 0, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, revision INTEGER NOT NULL DEFAULT 1,
  allow_ai_only_evidence INTEGER NOT NULL DEFAULT 0 CHECK (allow_ai_only_evidence IN (0, 1)),
  autonomous_evaluation INTEGER NOT NULL DEFAULT 0 CHECK (autonomous_evaluation IN (0, 1))
);
CREATE TABLE IF NOT EXISTS management_decisions (
  id TEXT PRIMARY KEY, mission_id TEXT NOT NULL, decision_key TEXT NOT NULL, verdict TEXT NOT NULL, evidence_seqs TEXT NOT NULL, rationale TEXT NOT NULL,
  request_id TEXT, created_at INTEGER NOT NULL, UNIQUE(mission_id, decision_key)
);
CREATE INDEX IF NOT EXISTS idx_management_decisions_mission ON management_decisions(mission_id, created_at DESC);
CREATE TABLE IF NOT EXISTS management_requests (
  id TEXT PRIMARY KEY, mission_id TEXT NOT NULL, request_key TEXT NOT NULL, kind TEXT NOT NULL, project_code TEXT NOT NULL, target_key TEXT NOT NULL,
  purpose TEXT NOT NULL, completion_criteria TEXT NOT NULL, evidence_seqs TEXT NOT NULL, rationale TEXT NOT NULL, state TEXT NOT NULL, attached_to TEXT,
  session_id TEXT, spawn_id TEXT UNIQUE, launch_deadline_at INTEGER, outcome_summary TEXT, outcome_refs TEXT NOT NULL DEFAULT '[]', human_note TEXT, error TEXT,
  created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, revision INTEGER NOT NULL DEFAULT 1, delivered_revision INTEGER NOT NULL DEFAULT 0,
  discord_message_id TEXT, UNIQUE(mission_id, request_key)
);
CREATE INDEX IF NOT EXISTS idx_management_requests_state ON management_requests(state, created_at);
CREATE INDEX IF NOT EXISTS idx_management_requests_target ON management_requests(project_code, target_key, kind);
)SQL");
	breaker::ensure_schema(db);
}

//---- 任務

Json Service::read_mission(const Json& body) {
	const auto department = optional_text(body, "department_id", 200);
	if (department && !(ports_.department_exists && ports_.department_exists(*department))) throw ManagementError("department_not_found", "部署が見つかりません", 400);
	auto allowed = kind_list(body, "allowed_kinds");
	const auto gated = body.value("human_gate_kinds", Json(nullptr)).is_null() ? std::vector<std::string>{} : kind_list(body, "human_gate_kinds");
	if (allowed.empty() && gated.empty()) throw EventInputError("allowed_kinds か human_gate_kinds のどちらかに 1 件以上必要です");
	std::erase_if(allowed, [&](const std::string& kind) { return std::find(gated.begin(), gated.end(), kind) != gated.end(); });
	return Json{{"name", text_field(body, "name", 100)}, {"department_id", org::or_null(department)}, {"project_codes", project_list(body, "project_codes")},
		{"goal", text_field(body, "goal")}, {"allowed_kinds", allowed}, {"human_gate_kinds", gated}, {"requires_effect_check", flag_field(body, "requires_effect_check")},
		{"allow_ai_only_evidence", flag_field(body, "allow_ai_only_evidence")}, {"autonomous_evaluation", flag_field(body, "autonomous_evaluation")},
		{"max_open_requests", int_field(body, "max_open_requests", 3, 1, 20)}, {"daily_request_limit", int_field(body, "daily_request_limit", 10, 1, 200)},
		{"review_interval_minutes", int_field(body, "review_interval_minutes", 60, 5, 1440)}};
}

namespace {
//任務の欄を表の値にする
std::vector<Json> mission_values(const Json& input) {
	std::vector<Json> out;
	for (const auto& [name, value] : input.items()) out.push_back(value.is_array() ? Json(dump(value)) : value.is_boolean() ? Json(value == true ? 1 : 0) : value);
	return out;
}
} // namespace

std::vector<Json> Service::missions() {
	auto rows = store_.read([](org::Tx& tx) { return Rows(tx).missions(); });
	for (auto& row : rows) row = public_mission(std::move(row));
	return rows;
}

IssuedMission Service::create_mission(const Json& body) {
	const auto input = read_mission(body);
	const auto token = ports_.new_token();
	const auto id = ports_.new_id();
	const auto now = ports_.now();
	std::vector<Json> values = {id};
	for (auto& value : mission_values(input)) values.push_back(std::move(value));
	values.insert(values.end(), {hash_token(token), now, now});
	return {save_mission(id, "INSERT INTO management_missions (id, name, department_id, project_codes, goal, allowed_kinds, human_gate_kinds, requires_effect_check, "
							 "allow_ai_only_evidence, autonomous_evaluation, max_open_requests, daily_request_limit, review_interval_minutes, status, token_hash, acknowledged_seq, "
							 "created_at, updated_at, revision) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'active', ?, 0, ?, ?, 1)", values), token};
}

Json Service::save_mission(const std::string& id, const std::string& sql, const std::vector<Json>& params) {
	return store_.write([&](org::Tx& tx) {
		tx.exec(sql, params);
		return public_mission(Rows(tx).must_mission(id));
	});
}

Json Service::update_mission(const std::string& id, const Json& patch) {
	auto merged = public_mission(store_.read([&](org::Tx& tx) { return Rows(tx).must_mission(id); }));
	merged.update(patch);
	auto values = mission_values(read_mission(merged));
	values.insert(values.end(), {ports_.now(), id});
	return save_mission(id, "UPDATE management_missions SET name=?, department_id=?, project_codes=?, goal=?, allowed_kinds=?, human_gate_kinds=?, requires_effect_check=?, "
							"allow_ai_only_evidence=?, autonomous_evaluation=?, max_open_requests=?, daily_request_limit=?, review_interval_minutes=?, updated_at=?, "
							"revision=revision+1 WHERE id=?", values);
}

Json Service::set_mission_status(const std::string& id, const std::string& status) {
	return save_mission(id, "UPDATE management_missions SET status=?, updated_at=?, revision=revision+1 WHERE id=?", {status, ports_.now(), id});
}

IssuedMission Service::rotate_token(const std::string& id) {
	const auto token = ports_.new_token();
	return {save_mission(id, "UPDATE management_missions SET token_hash=?, updated_at=?, revision=revision+1 WHERE id=?", {hash_token(token), ports_.now(), id}), token};
}

Json Service::authenticate(const std::optional<std::string>& token) {
	if (!token) throw ManagementError("unauthorized", "Bearer トークンが必要です", 401);
	const auto mission = store_.read([&](org::Tx& tx) { return Rows(tx).mission("token_hash", hash_token(*token)); });
	if (!mission) throw ManagementError("unauthorized", "トークンが無効です", 401);
	return *mission;
}

//---- 変更

Created Service::ingest_event(const Json& body) {
	const auto now = ports_.now();
	const Json input{{"event_key", key_field(body, "event_key")}, {"source", source_field(body, "source")}, {"kind", kind_field(body, "kind")},
		{"project_code", project_field(body, "project_code")}, {"target_key", org::or_null(optional_key(body, "target_key"))},
		{"origin", choice_field(body, "origin", {"human", "ai", "system"})}, {"parent_request_id", org::or_null(optional_key(body, "parent_request_id"))},
		{"summary", text_field(body, "summary", kSummaryLimit)}, {"ref_url", org::or_null(optional_text(body, "ref_url", 1000))},
		{"observed_at", int_field(body, "observed_at", now, 0, kMaxSafeInteger)}, {"created_at", now}};
	if (input.at("source") == kSystemSource) throw ManagementError("reserved_source", "source=cc は Cc 自身の記録に予約されています", 400);
	return store_.write([&](org::Tx& tx) -> Created {
		Rows rows(tx);
		const auto existing = rows.event_by_key(input.at("event_key").get<std::string>());
		if (!existing) return {rows.insert_event(input), true};
		if (!same_fields(*existing, input, {"source", "kind", "project_code", "origin", "summary", "target_key"})) {
			throw ManagementError("event_key_conflict", "event_key が別の内容で使われています", 409);
		}
		return {*existing, false};
	});
}

Json Service::changes(const Json& mission, const std::optional<std::int64_t>& after, std::int64_t limit) {
	return store_.read([&](org::Tx& tx) {
		Rows rows(tx);
		const auto from = after ? *after : rows.acknowledged(mission.at("id"));
		const auto events = rows.events("*", mission.at("project_codes"), "AND seq > ? ORDER BY seq ASC LIMIT ?", {from, limit});
		return Json{{"after", from}, {"events", events}, {"next_after", events.empty() ? Json(from) : events.back().at("seq")}, {"sources", rows.sources(mission.at("project_codes"))}};
	});
}

Json Service::context(const Json& mission) {
	const auto& projects = mission.at("project_codes");
	const auto& id = mission.at("id");
	auto out = store_.read([&](org::Tx& tx) {
		Rows rows(tx);
		const auto acknowledged = rows.acknowledged(id);
		return Json{{"mission", public_mission(mission)}, {"acknowledged_seq", acknowledged},
			{"pending_changes", rows.events("COUNT(*) AS n", projects, "AND seq > ?", {acknowledged}).at(0).at("n")},
			{"requests", rows.requests("WHERE mission_id = ? AND state NOT IN ('rejected', 'launch_failed', 'effect_confirmed', 'effect_not_met') ORDER BY created_at DESC LIMIT ?", {id, 50})},
			{"decisions", rows.decisions(id, 20)}, {"live_sessions", Json::array()}, {"sources", rows.sources(projects)},
			{"limits", Json{{"active_requests", rows.active(id)}, {"max_open_requests", mission.at("max_open_requests")},
				{"requests_today", rows.since(id, start_of_jst_day(ports_.now()))}, {"daily_request_limit", mission.at("daily_request_limit")}}}};
	});
	if (ports_.live_sessions) out["live_sessions"] = ports_.live_sessions(projects.get<std::vector<std::string>>());
	return out;
}

//---- 判断と処理済み位置

Created Service::record_decision(const Json& mission, const Json& body) {
	require_active(mission);
	const auto key = key_field(body, "decision_key");
	const auto verdict = choice_field(body, "verdict", {"wait", "skip", "investigate", "attach"});
	const auto seqs = seqs_field(body, "evidence_seqs");
	Json decision{{"id", nullptr}, {"mission_id", mission.at("id")}, {"decision_key", key}, {"verdict", verdict}, {"evidence_seqs", seqs},
		{"rationale", text_field(body, "rationale")}, {"request_id", nullptr}, {"created_at", ports_.now()}};
	return store_.write([&](org::Tx& tx) -> Created {
		Rows rows(tx);
		if (const auto existing = rows.decision(mission.at("id"), key)) {
			if (!same_fields(*existing, decision, {"verdict", "rationale", "evidence_seqs"})) {
				throw ManagementError("decision_key_conflict", "decision_key が別の内容で使われています", 409);
			}
			return {*existing, false};
		}
		rows.require_visible(mission, seqs);
		decision["id"] = ports_.new_id();
		rows.insert_decision(decision);
		return {decision, true};
	});
}

std::int64_t Service::acknowledge(const Json& mission, const Json& body) {
	const auto upto = int_field(body, "seq", 0, 1, kMaxSafeInteger);
	return store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		const auto current = rows.acknowledged(mission.at("id"));
		if (upto <= current) return current;
		const auto covered = rows.covered(mission.at("id"));
		std::vector<std::int64_t> missing;
		//Cc 自身の記録 (origin=system) は経過の報告なので判断を求めない
		for (const auto& row : rows.events("seq", mission.at("project_codes"), "AND seq > ? AND seq <= ? AND origin <> 'system' ORDER BY seq", {current, upto})) {
			const auto seq = row.at("seq").get<std::int64_t>();
			if (!covered.contains(seq)) missing.push_back(seq);
		}
		if (!missing.empty()) throw ManagementError("undecided_changes", "判断も依頼も記録されていない変更があります: " + join(missing, ", ", 20), 409);
		tx.exec("UPDATE management_missions SET acknowledged_seq=?, updated_at=? WHERE id=? AND acknowledged_seq < ?", {upto, ports_.now(), mission.at("id"), upto});
		return rows.acknowledged(mission.at("id"));
	});
}

//---- 依頼

Created Service::submit_request(const Json& mission, const Json& body) {
	const auto now = ports_.now();
	//検査の順は TS 版と同じ (鍵・種別・対象・目的・完了条件・根拠・理由)。初期化子の並びは左から評価される
	const Json input{{"request_key", key_field(body, "request_key")}, {"kind", kind_field(body, "kind")}, {"project_code", project_field(body, "project_code")},
		{"target_key", key_field(body, "target_key")}, {"purpose", text_field(body, "purpose")}, {"completion_criteria", text_field(body, "completion_criteria")},
		{"evidence_seqs", seqs_field(body, "evidence_seqs")}, {"rationale", text_field(body, "rationale")}};
	const auto evidence_seqs = input.at("evidence_seqs").get<std::vector<std::int64_t>>();
	return store_.write([&](org::Tx& tx) -> Created {
		Rows rows(tx);
		if (const auto existing = rows.request_by_key(mission.at("id"), key_of(input))) {
			if (!same_fields(*existing, input, {"kind", "project_code", "target_key", "purpose", "completion_criteria", "evidence_seqs"})) {
				throw ManagementError("request_key_conflict", "request_key が別の依頼で使われています", 409);
			}
			return {*existing, false};
		}
		if (breaker::snapshot(tx, now).at("status") == "OPEN") throw ManagementError("circuit_breaker_open", "自走ループが遮断中です", 409);
		const auto evidence = rows.events_by_seq(mission.at("project_codes"), evidence_seqs);
		//任務をまたいで、同じ対象・種別の終わっていない依頼を探す
		const auto same = rows.requests("WHERE project_code = ? AND target_key = ? AND kind = ? AND state IN (" + Rows::quoted(kOpenStates) + ") ORDER BY created_at ASC LIMIT 1",
			{input.at("project_code"), input.at("target_key"), input.at("kind")});
		const auto state = decide_intake({mission, input.at("kind").get<std::string>(), input.at("project_code").get<std::string>(), evidence, evidence_seqs.size(), !same.empty(),
			rows.active(mission.at("id")), rows.since(mission.at("id"), start_of_jst_day(now))});
		const bool attached = state == "attached";
		Json request{{"id", ports_.new_id()}, {"mission_id", mission.at("id")}};
		request.update(input);
		request.update(Json{{"state", state}, {"attached_to", attached ? same[0].at("id") : Json(nullptr)}, {"session_id", attached ? same[0].at("session_id") : Json(nullptr)},
			{"spawn_id", nullptr}, {"launch_deadline_at", nullptr}, {"outcome_summary", nullptr}, {"outcome_refs", Json::array()}, {"human_note", nullptr}, {"error", nullptr},
			{"created_at", now}, {"updated_at", now}, {"revision", 1}, {"delivered_revision", 0}, {"discord_message_id", nullptr}});
		rows.insert_request(request);
		rows.insert_decision(Json{{"id", ports_.new_id()}, {"mission_id", mission.at("id")}, {"decision_key", "request:" + key_of(input)},
			{"verdict", attached ? "attach" : "request"}, {"evidence_seqs", input.at("evidence_seqs")}, {"rationale", input.at("rationale")}, {"request_id", request.at("id")},
			{"created_at", now}});
		rows.lifecycle(request, "request_" + state, "依頼 " + key_of(input) + " を受け付けました (" + state + ")", now);
		return {request, true};
	});
}

Json Service::get_request(const Json& mission, const std::string& key_or_id) {
	return store_.read([&](org::Tx& tx) { return Rows(tx).owned_request(mission, key_or_id); });
}

Json Service::record_outcome(const std::string& id, const Json& body) {
	const auto session = text_field(body, "session_id", 200);
	const auto summary = text_field(body, "summary", kSummaryLimit);
	const auto refs = string_list(body, "refs", 20);
	return store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		const auto request = rows.must_request(id);
		const auto state = request.at("state").get<std::string>();
		if (request.at("session_id") != session) throw ManagementError("not_assignee", "担当セッションではありません", 403);
		if (!can_record_outcome(state)) throw ManagementError("invalid_state", "状態 " + state + " では成果を記録できません", 409);
		const auto next = rows.transition(request, Json{{"state", "outcome_recorded"}, {"outcome_summary", summary}, {"outcome_refs", refs}}, ports_.now());
		if (!next) throw conflict();
		rows.lifecycle(*next, "request_outcome_recorded", "依頼 " + key_of(*next) + " の成果が記録されました (受入待ち)", ports_.now());
		return *next;
	});
}

Json Service::evaluate_request(const Json& authenticated, const std::string& key, const Json& body) {
	const auto action_value = body.value("action", Json(nullptr));
	const auto action = action_value.is_string() ? action_value.get<std::string>() : std::string();
	if (action != "accept" && action != "effect_confirmed" && action != "effect_not_met") {
		throw EventInputError("action は accept、effect_confirmed、effect_not_met のいずれかです", "invalid_action");
	}
	const auto note = optional_text(body, "note", 1000);
	const auto evidence = action == "accept" && !body.contains("evidence_seqs") ? std::vector<std::int64_t>{} : seqs_field(body, "evidence_seqs");
	return store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		const auto mission = rows.must_mission(authenticated.at("id").get<std::string>());
		if (mission.at("token_hash") != authenticated.at("token_hash")) throw ManagementError("unauthorized", "トークンが無効です", 401);
		require_active(mission);
		const auto request = rows.owned_request(mission, key);
		const auto state = request.at("state").get<std::string>();
		if (!is_autonomous_target(mission, request) || state == "waiting_human") throw ManagementError("autonomous_evaluation_forbidden", "この依頼は dots から評価できません", 403);
		const bool ready = action == "accept" ? state == "outcome_recorded" : !evidence.empty();
		const auto next = ready ? human_transition(state, action, mission.at("requires_effect_check") == true) : std::nullopt;
		if (!next) throw ManagementError("invalid_state", "状態 " + state + " では " + action + " できません", 409);
		if (!evidence.empty()) rows.require_visible(mission, evidence);
		const auto entry = "[ai:dots] " + action + (evidence.empty() ? "" : " (evidence_seqs=" + join(evidence, ",", evidence.size()) + ")") + (note ? ": " + *note : "");
		return rows.persist_action(request, mission, *next, entry, "依頼 " + key_of(request) + " を [ai:dots] が " + action + " しました", "ai", ports_.now());
	});
}

Json Service::human_action(const std::string& id, const std::string& action, const Json& body) {
	const auto actor = text_field(body, "actor", 200);
	const auto note = optional_text(body, "note");
	return store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		const auto request = rows.must_request(id);
		const auto mission = rows.must_mission(request.at("mission_id").get<std::string>());
		const auto state = request.at("state").get<std::string>();
		const auto next = human_transition(state, action, mission.at("requires_effect_check") == true);
		if (!next) throw ManagementError("invalid_state", "状態 " + state + " では " + action + " できません", 409);
		return rows.persist_action(request, mission, *next, action + " by " + actor + (note ? ": " + *note : ""), "依頼 " + key_of(request) + " を人間が " + action + " しました",
			"system", ports_.now());
	});
}

//---- 人へ見せるカード

std::vector<RequestCard> Service::deliveries(std::size_t limit) {
	return store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		std::vector<RequestCard> out;
		for (const auto& request : rows.requests("WHERE delivered_revision < revision ORDER BY updated_at ASC LIMIT ?", {static_cast<std::int64_t>(limit * 2)})) {
			const auto mission = rows.mission("id", request.at("mission_id").get<std::string>());
			const bool effect = mission && mission->at("requires_effect_check") == true;
			if (request.at("discord_message_id").is_null() &&
				!needs_human_attention(request.at("state").get<std::string>(), effect, mission && is_autonomous_target(*mission, request))) {
				//カードの要らない変化は届けた事にして、次から返さない
				tx.exec("UPDATE management_requests SET delivered_revision = ? WHERE id = ? AND delivered_revision < ?",
					{request.at("revision"), request.at("id"), request.at("revision")});
				continue;
			}
			out.push_back(card_of(request, mission));
			if (out.size() >= limit) break;
		}
		return out;
	});
}

Json Service::record_delivery(const std::string& id, const Json& body) {
	static const std::regex kMessageId("[0-9]{1,25}");
	const auto revision = int_field(body, "revision", 0, 1, kMaxSafeInteger);
	std::optional<std::string> message_id;
	if (!body.value("message_id", Json(nullptr)).is_null()) message_id = text_field(body, "message_id", 32);
	if (message_id && !std::regex_match(*message_id, kMessageId)) throw EventInputError("message_id が不正です");
	return store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		(void)rows.must_request(id);
		//前進だけ。古い revision の報告は無視する
		tx.exec("UPDATE management_requests SET delivered_revision = ?, discord_message_id = COALESCE(?, discord_message_id) WHERE id = ? AND delivered_revision < ?",
			{revision, org::or_null(message_id), id, revision});
		return rows.must_request(id);
	});
}

std::vector<RequestCard> Service::request_cards(const std::optional<std::string>& mission_id, std::int64_t limit) {
	return store_.read([&](org::Tx& tx) {
		Rows rows(tx);
		auto requests = mission_id ? rows.requests("WHERE mission_id = ? ORDER BY created_at DESC LIMIT ?", {*mission_id, limit})
								   : rows.requests("ORDER BY created_at DESC LIMIT ?", {limit});
		for (auto& request : requests) request = card_of(request, rows.mission("id", request.at("mission_id").get<std::string>()));
		return requests;
	});
}

std::vector<Json> Service::waiting_human() {
	return store_.read([](org::Tx& tx) { return Rows(tx).requests("WHERE state = 'waiting_human' ORDER BY updated_at ASC", {}); });
}

//---- 払い出し

std::vector<Json> Service::in_flight() {
	return store_.read([](org::Tx& tx) { return Rows(tx).requests("WHERE state IN ('launching', 'launch_unknown', 'dispatched') ORDER BY created_at ASC LIMIT 150", {}); });
}

std::optional<Json> Service::claim_next() {
	return store_.write([&](org::Tx& tx) -> std::optional<Json> {
		Rows rows(tx);
		const auto now = ports_.now();
		for (const auto& request : rows.requests("WHERE state = 'queued' ORDER BY created_at ASC LIMIT 20", {})) {
			const auto mission = rows.mission("id", request.at("mission_id").get<std::string>());
			//止めた任務の依頼は払い出さずに持っておく
			if (!mission || mission->at("status") != "active") continue;
			std::optional<Json> claimed;
			const auto claim = [&] {
				claimed = rows.transition(request, Json{{"state", "launching"}, {"error", nullptr}}, now);
				return claimed.has_value();
			};
			if (!breaker::admit_managed(tx, request, now, claim)) return std::nullopt;
			return Json{{"request", *claimed}, {"mission", *mission}};
		}
		return std::nullopt;
	});
}

std::optional<Json> Service::advance(const Json& request, const Json& patch, const std::string& kind, const std::string& summary) {
	return store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		auto next = rows.transition(request, patch, ports_.now());
		if (next) rows.lifecycle(*next, kind, summary, ports_.now());
		return next;
	});
}

void Service::launch_failed(const Json& request, const std::string& error, const std::string& summary) {
	store_.write([&](org::Tx& tx) {
		Rows rows(tx);
		const auto now = ports_.now();
		const auto failed = rows.transition(request, Json{{"state", "launch_failed"}, {"error", error}}, now);
		if (failed) {
			rows.lifecycle(*failed, "request_launch_failed", summary, now);
			breaker::record_result(tx, false, *failed, now);
		}
		return failed.has_value();
	});
}

} // namespace concordia::management
