// Domain: governance
// 部署 (TS 版 src/db/departments-repo.ts・src/departments/{service,project-scope}.ts の写し)
#include "org/registry.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::org {

namespace {

constexpr const char* kOrder = " ORDER BY sort_order ASC, name ASC, id ASC";

std::optional<Json> find(Tx& tx, const std::string& id) { return tx.first("SELECT * FROM departments WHERE id = ?", {id}); }

std::optional<Json> find_by_slug(Tx& tx, const Json& subsidiary_id, const std::string& slug) {
	return tx.first("SELECT * FROM departments WHERE subsidiary_id IS ? AND slug = ?", {subsidiary_id, slug});
}

Result<Json> refused(std::string code, Json more = Json::object()) { return {std::nullopt, {std::move(code), std::move(more)}}; }

std::string folded(const std::string& name) { return lapilli::text::ascii_lower(lapilli::text::js_trim(name)); }

//子会社の部署の担当は、その子会社の関係プロジェクトの中だけ (CC-DEPT-INV-03)。本社の部署に限りは無い
std::optional<Refusal> outside_scope(Tx& tx, const Json& subsidiary_id, const Json& settings) {
	if (subsidiary_id.is_null()) return std::nullopt;
	std::vector<std::string> allowed;
	for (const auto& row : tx.query("SELECT project FROM subsidiary_projects WHERE subsidiary_id = ?", {subsidiary_id})) {
		allowed.push_back(folded(row.at("project").get<std::string>()));
	}
	Json outside = Json::array();
	for (const auto& project : settings.at("projects")) {
		if (std::find(allowed.begin(), allowed.end(), folded(project.get<std::string>())) == allowed.end()) outside.push_back(project);
	}
	if (outside.empty()) return std::nullopt;
	return Refusal{"department_projects_outside_subsidiary_scope", Json{{"outside", std::move(outside)}}};
}

//廃止していないユースケースだけを結べる。表が無ければ確かめられないので断る
bool use_case_refused(Tx& tx, const Json& input) {
	const auto id = text_of(input, "use_case_id");
	if (!id || id->empty()) return false;
	if (!tx.has_table("use_cases")) return true;
	return !tx.first("SELECT id FROM use_cases WHERE id = ? AND archived_at IS NULL", {*id}).has_value();
}

//会社ごとの既定は 1 つまで。立てる前に同じ会社の他の既定を外す
void set_default(Tx& tx, const Json& row, bool is_default, std::int64_t now) {
	if (is_default) {
		tx.exec("UPDATE departments SET is_default = 0, updated_at = ? WHERE subsidiary_id IS ? AND is_default = 1 AND id <> ?", {now, row.at("subsidiary_id"), row.at("id")});
	}
	tx.exec("UPDATE departments SET is_default = ?, updated_at = ? WHERE id = ?", {is_default ? 1 : 0, now, row.at("id")});
}

} // namespace

std::vector<Json> list_departments(Store& store, const DepartmentQuery& query) {
	return store.read([&](Tx& tx) {
		if (query.all_organizations) return tx.query(std::string("SELECT * FROM departments") + (query.include_archived ? "" : " WHERE archived_at IS NULL") + kOrder);
		return tx.query(std::string("SELECT * FROM departments WHERE subsidiary_id IS ?") + (query.include_archived ? "" : " AND archived_at IS NULL") + kOrder,
			{or_null(query.subsidiary_id)});
	});
}

std::optional<Json> find_department(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return find(tx, id); });
}

Result<Json> create_department(Store& store, const Clock& clock, const Json& input) {
	return store.write([&](Tx& tx) -> Result<Json> {
		const Json organization = or_null(text_of(input, "subsidiary_id"));
		if (!organization.is_null() && !tx.first("SELECT id FROM subsidiaries WHERE id = ?", {organization})) return refused("subsidiary_not_found");
		const auto& settings = input.at("settings");
		if (auto refusal = outside_scope(tx, organization, settings)) return {std::nullopt, std::move(*refusal)};
		if (use_case_refused(tx, input)) return refused("use_case_not_assignable");
		if (find_by_slug(tx, organization, input.at("slug").get<std::string>())) return refused("department_slug_taken");
		const auto now = clock.now_ms();
		const auto id = clock.id("dept_");
		tx.exec("INSERT INTO departments(id, subsidiary_id, name, slug, description, settings_json, rules_text, sort_order, use_case_id, archived_at, created_at, updated_at) "
				"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, NULL, ?, ?)",
			{id, organization, input.at("name"), input.at("slug"), input.at("description"), lapilli::json::stringify(settings), input.at("rules_text"), input.at("sort_order"),
				or_null(text_of(input, "use_case_id")), now, now});
		if (input.value("is_default", false)) set_default(tx, *find(tx, id), true, now);
		return {find(tx, id), {}};
	});
}

Result<Json> update_department(Store& store, const Clock& clock, const std::string& id, const Json& input) {
	return store.write([&](Tx& tx) -> Result<Json> {
		const auto current = find(tx, id);
		if (!current) return refused("department_not_found");
		if (input.contains("settings")) {
			if (auto refusal = outside_scope(tx, current->at("subsidiary_id"), input.at("settings"))) return {std::nullopt, std::move(*refusal)};
		}
		if (use_case_refused(tx, input)) return refused("use_case_not_assignable");
		if (const auto slug = text_of(input, "slug"); slug && Json(*slug) != current->at("slug")) {
			if (find_by_slug(tx, current->at("subsidiary_id"), *slug)) return refused("department_slug_taken");
		}
		//廃止した部署を既定にすると、部署を選ばない起動が全部止まる
		if (input.value("is_default", false) && !current->at("archived_at").is_null()) return refused("department_archived");
		const auto keep = [&](const char* name) { return input.contains(name) ? input.at(name) : current->at(name); };
		const auto now = clock.now_ms();
		tx.exec("UPDATE departments SET name = ?, slug = ?, description = ?, settings_json = ?, rules_text = ?, sort_order = ?, use_case_id = ?, updated_at = ? WHERE id = ?",
			{keep("name"), keep("slug"), keep("description"), input.contains("settings") ? Json(lapilli::json::stringify(input.at("settings"))) : current->at("settings_json"),
				keep("rules_text"), keep("sort_order"), keep("use_case_id"), now, id});
		if (input.contains("is_default")) set_default(tx, *current, input.at("is_default").get<bool>(), now);
		return {find(tx, id), {}};
	});
}

Result<Json> set_department_archived(Store& store, const Clock& clock, const std::string& id, bool archived) {
	return store.write([&](Tx& tx) -> Result<Json> {
		auto current = find(tx, id);
		if (!current) return refused("department_not_found");
		if (current->at("archived_at").is_null() != archived) return {std::move(current), {}};
		const auto now = clock.now_ms();
		tx.exec("UPDATE departments SET archived_at = ?, is_default = CASE WHEN ? THEN 0 ELSE is_default END, updated_at = ? WHERE id = ?",
			{archived ? Json(now) : Json(nullptr), archived ? 1 : 0, now, id});
		return {find(tx, id), {}};
	});
}

bool is_active_template(Store& store, const std::string& call_name) {
	return store.read([&](Tx& tx) {
		return tx.has_table("delegation_templates") && tx.first("SELECT call_name FROM delegation_templates WHERE call_name = ? AND is_active = 1", {call_name}).has_value();
	});
}

} // namespace concordia::org
