// Domain: org-dictionary
// @spec 部署 — 会社の下でセッショングループと処理を分ける / 9. 部署ごとに「やること」と出力を分ける (v2、2026-09-30 neco 指示) / 9.1 ユースケース
#include "dictionary/use_cases.hpp"

#include <lapilli/text.hpp>

namespace concordia::dictionary {

namespace {

using org::Store;
using org::Tx;

constexpr const char* kUseCases = "CREATE TABLE use_cases(id TEXT PRIMARY KEY,name TEXT NOT NULL,slug TEXT NOT NULL UNIQUE,format TEXT NOT NULL,summary TEXT NOT NULL DEFAULT '',"
								  "work_mode TEXT NOT NULL CHECK(work_mode IN ('edit', 'read-only')),pre_data TEXT NOT NULL DEFAULT '',"
								  "use_requester_profile INTEGER NOT NULL DEFAULT 0,archived_at INTEGER,created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,"
								  "intake_enabled INTEGER NOT NULL DEFAULT 0)";
constexpr const char* kCorrections = "CREATE TABLE use_case_corrections(id TEXT PRIMARY KEY,use_case_id TEXT NOT NULL,subsidiary_id TEXT,department_id TEXT,session_id TEXT,"
									 "source TEXT NOT NULL CHECK(source IN ('discord', 'webui', 'api')),question TEXT NOT NULL DEFAULT '',correction TEXT NOT NULL,"
									 "author TEXT NOT NULL DEFAULT '',active INTEGER NOT NULL DEFAULT 1,created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL);"
									 "CREATE INDEX idx_use_case_corrections_scope ON use_case_corrections(use_case_id, subsidiary_id, active, created_at DESC)";

std::optional<Json> row_of(Tx& tx, const std::string& id) { return tx.first("SELECT * FROM use_cases WHERE id = ?", {id}); }
bool slug_taken(Tx& tx, const Json& slug, const std::string& id) { return tx.first("SELECT id FROM use_cases WHERE slug = ? AND id <> ?", {slug, id}).has_value(); }
UseCaseResult refused(std::string error, std::optional<std::int64_t> references = std::nullopt) { return {nullptr, UseCaseRefusal{std::move(error), references}}; }
Json flag(const Json& value) { return Json(value.is_boolean() ? (value.get<bool>() ? 1 : 0) : value.get<int>()); }

std::optional<Json> correction_row(Tx& tx, const std::string& use_case_id, const std::string& id) {
	return tx.first("SELECT * FROM use_case_corrections WHERE id = ? AND use_case_id = ?", {id, use_case_id});
}

} // namespace

void ensure_use_case_schema(lapilli::sqlite::Database& db) {
	org::ensure_table(db, "use_cases", kUseCases);
	org::ensure_table(db, "use_case_corrections", kCorrections);
}

std::vector<Json> list_use_cases(Store& store, bool include_archived) {
	return store.read([&](Tx& tx) {
		return tx.query(std::string("SELECT * FROM use_cases ") + (include_archived ? "" : "WHERE archived_at IS NULL ") + "ORDER BY name, id");
	});
}

std::optional<Json> find_use_case(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return row_of(tx, id); });
}

UseCaseResult create_use_case(Store& store, const org::Clock& clock, const Json& input) {
	const auto& format = *find_use_case_format(input.at("format").get<std::string>());
	const auto value = [&](const char* key, const char* preset) { return input.contains(key) ? input.at(key) : format.at(preset); };
	return store.write([&](Tx& tx) {
		if (slug_taken(tx, input.at("slug"), "")) return refused("use_case_slug_taken");
		const auto id = clock.id("uc_");
		const auto now = clock.now_ms();
		tx.exec("INSERT INTO use_cases(id, name, slug, format, summary, work_mode, pre_data, use_requester_profile, intake_enabled, archived_at, created_at, updated_at)"
				" VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, NULL, ?, ?)",
			{id, input.at("name"), input.at("slug"), input.at("format"), value("summary", "summary"), value("work_mode", "workMode"), value("pre_data", "preData"),
				flag(value("use_requester_profile", "useRequesterProfile")), flag(value("intake_enabled", "intake")), now, now});
		return UseCaseResult{row_of(tx, id).value(), {}};
	});
}

UseCaseResult update_use_case(Store& store, const org::Clock& clock, const std::string& id, const Json& patch) {
	return store.write([&](Tx& tx) {
		const auto current = row_of(tx, id);
		if (!current) return refused("use_case_not_found");
		if (patch.contains("slug") && slug_taken(tx, patch.at("slug"), id)) return refused("use_case_slug_taken");
		const auto value = [&](const char* key) { return patch.contains(key) ? patch.at(key) : current->at(key); };
		tx.exec("UPDATE use_cases SET name = ?, slug = ?, format = ?, summary = ?, work_mode = ?, pre_data = ?, use_requester_profile = ?, intake_enabled = ?, updated_at = ?"
				" WHERE id = ?",
			{value("name"), value("slug"), value("format"), value("summary"), value("work_mode"), value("pre_data"), flag(value("use_requester_profile")),
				flag(value("intake_enabled")), clock.now_ms(), id});
		return UseCaseResult{row_of(tx, id).value(), {}};
	});
}

UseCaseResult archive_use_case(Store& store, const org::Clock& clock, const std::string& id, bool archived) {
	return store.write([&](Tx& tx) {
		const auto current = row_of(tx, id);
		if (!current) return refused("use_case_not_found");
		if (current->at("archived_at").is_null() != archived) return UseCaseResult{*current, {}};
		const auto now = clock.now_ms();
		tx.exec("UPDATE use_cases SET archived_at = ?, updated_at = ? WHERE id = ?", {archived ? Json(now) : Json(nullptr), now, id});
		return UseCaseResult{row_of(tx, id).value(), {}};
	});
}

UseCaseResult delete_use_case(Store& store, const std::string& id) {
	return store.write([&](Tx& tx) {
		const auto current = row_of(tx, id);
		if (!current) return refused("use_case_not_found");
		if (tx.has_table("departments")) {
			const auto count = tx.first("SELECT COUNT(*) AS n FROM departments WHERE use_case_id = ?", {id}, {"n"})->at("n").get<std::int64_t>();
			if (count > 0) return refused("use_case_in_use", count);
		}
		tx.exec("DELETE FROM use_cases WHERE id = ?", {id});
		return UseCaseResult{*current, {}};
	});
}

Json use_case_json(const Json& row) {
	auto out = row;
	out["use_requester_profile"] = row.at("use_requester_profile") == 1;
	out["intake_enabled"] = row.at("intake_enabled") == 1;
	out["archived"] = !row.at("archived_at").is_null();
	const auto* format = find_use_case_format(row.at("format").get<std::string>());
	out["format_name"] = format ? format->at("name") : row.at("format");
	return out;
}

std::vector<Json> list_corrections(Store& store, const std::string& use_case_id, const CorrectionQuery& query) {
	std::string where = "use_case_id = ?";
	std::vector<Json> params = {use_case_id};
	if (!query.all_companies) {
		where += " AND subsidiary_id IS ?";
		params.push_back(org::or_null(query.subsidiary_id));
	}
	if (!query.include_inactive) where += " AND active = 1";
	return store.read([&](Tx& tx) { return tx.query("SELECT * FROM use_case_corrections WHERE " + where + " ORDER BY created_at DESC, id DESC", params); });
}

Json create_correction(Store& store, const org::Clock& clock, const std::string& use_case_id, const Json& input) {
	return store.write([&](Tx& tx) {
		const auto id = clock.id("corr_");
		const auto now = clock.now_ms();
		tx.exec("INSERT INTO use_case_corrections(id, use_case_id, subsidiary_id, department_id, session_id, source, question, correction, author, active, created_at, updated_at)"
				" VALUES (?, ?, ?, NULL, NULL, 'webui', ?, ?, ?, 1, ?, ?)",
			{id, use_case_id, input.value("subsidiary_id", Json(nullptr)), lapilli::text::js_trim(input.at("question").get<std::string>()), input.at("correction"),
				lapilli::text::js_trim(input.at("author").get<std::string>()), now, now});
		return correction_row(tx, use_case_id, id).value();
	});
}

std::optional<Json> update_correction(Store& store, const org::Clock& clock, const std::string& use_case_id, const std::string& id, const Json& patch) {
	return store.write([&](Tx& tx) -> std::optional<Json> {
		const auto current = correction_row(tx, use_case_id, id);
		if (!current) return std::nullopt;
		const auto value = [&](const char* key) { return patch.contains(key) ? patch.at(key) : current->at(key); };
		tx.exec("UPDATE use_case_corrections SET question = ?, correction = ?, active = ?, updated_at = ? WHERE id = ?",
			{value("question"), value("correction"), flag(value("active")), clock.now_ms(), id});
		return correction_row(tx, use_case_id, id);
	});
}

bool delete_correction(Store& store, const std::string& use_case_id, const std::string& id) {
	return store.write([&](Tx& tx) { return tx.exec("DELETE FROM use_case_corrections WHERE id = ? AND use_case_id = ?", {id, use_case_id}) > 0; });
}

bool has_correction(Store& store, const std::string& use_case_id, const std::string& id) {
	return store.read([&](Tx& tx) { return correction_row(tx, use_case_id, id).has_value(); });
}

} // namespace concordia::dictionary
