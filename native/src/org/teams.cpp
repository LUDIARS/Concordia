// Domain: governance
// チームと、project code の登録簿からの割り当て (TS 版 src/db/teams-repo.ts・src/api/teams.ts の所属の検査・src/departments/ownership.ts の写し)
#include "org/registry.hpp"

#include <lapilli/text.hpp>

#include <set>

namespace concordia::org {

namespace {

std::optional<Json> find(Tx& tx, const std::string& id) { return tx.first("SELECT * FROM teams WHERE id = ?", {id}); }

Result<Json> refused(std::string code) { return {std::nullopt, {std::move(code), Json::object()}}; }

//チームは同じ会社の、廃止していない部署にだけ属せる
std::optional<std::string> department_denial(Tx& tx, const Json& input, const Json& organization) {
	const auto id = text_of(input, "department_id");
	if (!id || id->empty()) return std::nullopt;
	const auto department = tx.first("SELECT subsidiary_id, archived_at FROM departments WHERE id = ?", {*id});
	if (!department) return "department_not_found";
	if (!department->at("archived_at").is_null()) return "department_archived";
	if (department->at("subsidiary_id") != organization) return "department_not_owned_by_requested_organization";
	return std::nullopt;
}

bool slug_taken(Tx& tx, const std::string& slug, const std::string& except_id) {
	return tx.first("SELECT id FROM teams WHERE slug = ? AND id <> ?", {slug, except_id}).has_value();
}

void set_repos(Tx& tx, const std::string& id, const Json& repos) {
	tx.exec("DELETE FROM team_repos WHERE team_id = ?", {id});
	for (const auto& repo : repos) tx.exec("INSERT INTO team_repos(team_id, repo_origin) VALUES (?, ?)", {id, repo});
}

std::vector<std::pair<std::string, std::string>> pairs(const std::vector<Json>& rows, const char* first, const char* second) {
	std::vector<std::pair<std::string, std::string>> out;
	for (const auto& row : rows) out.emplace_back(row.at(first).get<std::string>(), row.at(second).get<std::string>());
	return out;
}

} // namespace

std::vector<Json> list_teams(Store& store, const std::optional<std::string>& subsidiary_id) {
	return store.read([&](Tx& tx) { return tx.query("SELECT * FROM teams WHERE subsidiary_id IS ? ORDER BY name", {or_null(subsidiary_id)}); });
}

std::optional<Json> find_team(Store& store, const std::string& id_or_slug, bool allow_slug) {
	return store.read([&](Tx& tx) {
		return allow_slug ? tx.first("SELECT * FROM teams WHERE id = ? OR slug = ? LIMIT 1", {id_or_slug, id_or_slug}) : find(tx, id_or_slug);
	});
}

std::vector<std::string> team_repos(Store& store, const std::string& team_id) {
	std::vector<std::string> out;
	for (const auto& row : store.read([&](Tx& tx) { return tx.query("SELECT repo_origin FROM team_repos WHERE team_id = ? ORDER BY repo_origin", {team_id}); })) {
		out.push_back(row.at("repo_origin").get<std::string>());
	}
	return out;
}

Result<Json> create_team(Store& store, const Clock& clock, const Json& input) {
	return store.write([&](Tx& tx) -> Result<Json> {
		const Json organization = or_null(text_of(input, "subsidiary_id"));
		if (!organization.is_null() && !tx.first("SELECT id FROM subsidiaries WHERE id = ?", {organization})) return refused("subsidiary_not_found");
		if (auto denial = department_denial(tx, input, organization)) return refused(std::move(*denial));
		if (slug_taken(tx, input.at("slug").get<std::string>(), "")) return refused("team_slug_taken");
		const auto now = clock.now_ms();
		const auto id = clock.id("team_");
		tx.exec("INSERT INTO teams(id, name, slug, subsidiary_id, department_id, settings_json, rules_text, created_at, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
			{id, input.at("name"), input.at("slug"), organization, or_null(text_of(input, "department_id")), lapilli::json::stringify(input.at("settings")),
				input.at("rules_text"), now, now});
		set_repos(tx, id, input.at("repos"));
		return {find(tx, id), {}};
	});
}

Result<Json> update_team(Store& store, const Clock& clock, const std::string& id, const Json& input) {
	return store.write([&](Tx& tx) -> Result<Json> {
		const auto current = find(tx, id);
		if (!current) return refused("not_found");
		if (auto denial = department_denial(tx, input, current->at("subsidiary_id"))) return refused(std::move(*denial));
		if (const auto slug = text_of(input, "slug"); slug && slug_taken(tx, *slug, id)) return refused("team_slug_taken");
		const auto keep = [&](const char* name) { return input.contains(name) ? input.at(name) : current->at(name); };
		tx.exec("UPDATE teams SET name = ?, slug = ?, department_id = ?, settings_json = ?, rules_text = ?, updated_at = ? WHERE id = ?",
			{keep("name"), keep("slug"), keep("department_id"), input.contains("settings") ? Json(lapilli::json::stringify(input.at("settings"))) : current->at("settings_json"),
				keep("rules_text"), clock.now_ms(), id});
		if (input.contains("repos")) set_repos(tx, id, input.at("repos"));
		return {find(tx, id), {}};
	});
}

std::optional<Json> set_team_suspended(Store& store, const Clock& clock, const std::string& id_or_slug, bool suspended) {
	return store.write([&](Tx& tx) -> std::optional<Json> {
		auto current = tx.first("SELECT * FROM teams WHERE id = ? OR slug = ? LIMIT 1", {id_or_slug, id_or_slug});
		if (!current || current->at("suspended_at").is_null() != suspended) return current;
		const auto now = clock.now_ms();
		tx.exec("UPDATE teams SET suspended_at = ?, updated_at = ? WHERE id = ?", {suspended ? Json(now) : Json(nullptr), now, current->at("id")});
		return find(tx, current->at("id").get<std::string>());
	});
}

void assign_repo_to_teams(Store& store, const std::string& repo_origin, const std::vector<std::string>& team_ids) {
	store.write([&](Tx& tx) {
		tx.exec("DELETE FROM team_repos WHERE lower(repo_origin) = lower(?)", {repo_origin});
		for (const auto& id : std::set<std::string>(team_ids.begin(), team_ids.end())) tx.exec("INSERT INTO team_repos(team_id, repo_origin) VALUES (?, ?)", {id, repo_origin});
		return true;
	});
}

void move_repo_assignment(Store& store, const std::string& from, const std::string& to) {
	store.write([&](Tx& tx) {
		const auto current = tx.query("SELECT DISTINCT team_id FROM team_repos WHERE lower(repo_origin) IN (lower(?), lower(?))", {from, to});
		tx.exec("DELETE FROM team_repos WHERE lower(repo_origin) IN (lower(?), lower(?))", {from, to});
		for (const auto& row : current) tx.exec("INSERT INTO team_repos(team_id, repo_origin) VALUES (?, ?)", {row.at("team_id"), to});
		return true;
	});
}

std::vector<std::pair<std::string, std::string>> repo_assignments(Store& store) {
	return pairs(store.read([](Tx& tx) { return tx.query("SELECT team_id, repo_origin FROM team_repos ORDER BY team_id"); }), "repo_origin", "team_id");
}

void assign_project_to_subsidiaries(Store& store, const std::string& project, const std::vector<std::string>& subsidiary_ids) {
	const auto name = lapilli::text::js_trim(project);
	if (name.empty()) return;
	store.write([&](Tx& tx) {
		tx.exec("DELETE FROM subsidiary_projects WHERE project = ?", {name});
		for (const auto& id : subsidiary_ids) tx.exec("INSERT INTO subsidiary_projects(subsidiary_id, project) VALUES (?, ?) ON CONFLICT DO NOTHING", {id, name});
		return true;
	});
}

void move_project_assignment(Store& store, const std::string& from, const std::string& to) {
	store.write([&](Tx& tx) {
		const auto current = tx.query("SELECT DISTINCT subsidiary_id FROM subsidiary_projects WHERE project = ? OR project = ?", {from, to});
		tx.exec("DELETE FROM subsidiary_projects WHERE project = ? OR project = ?", {from, to});
		for (const auto& row : current) tx.exec("INSERT INTO subsidiary_projects(subsidiary_id, project) VALUES (?, ?)", {row.at("subsidiary_id"), to});
		return true;
	});
}

std::vector<std::pair<std::string, std::string>> project_assignments(Store& store) {
	return pairs(store.read([](Tx& tx) { return tx.query("SELECT subsidiary_id, project FROM subsidiary_projects ORDER BY subsidiary_id"); }), "project", "subsidiary_id");
}

void add_assignments(Store& store, Json& listing) {
	const auto teams = store.read([](Tx& tx) { return tx.query("SELECT * FROM teams ORDER BY name"); });
	Json companies = Json::array();	//通知先を選ぶための名前と有効かだけ。トークンなどは出さない
	for (const auto& row : list_subsidiaries(store)) {
		const auto display = text_of(row, "display_name").value_or("");
		companies.push_back(Json{{"id", row.at("id")}, {"name", display.empty() ? row.at("name") : Json(display)}, {"enabled", row.at("enabled") == 1}});
	}
	const auto name_in = [](const auto& rows, const std::string& id) {
		for (const auto& row : rows) {
			if (row.at("id") == id) return row.at("name");
		}
		return Json(id);
	};
	const auto repo_owners = repo_assignments(store);
	const auto project_owners = project_assignments(store);
	const auto assigned = [&](const auto& owners, const std::string& key, const auto& rows) {
		Json out = Json::array();
		for (const auto& [name, id] : owners) {
			if (lapilli::text::ascii_lower(name) == lapilli::text::ascii_lower(key)) out.push_back(Json{{"id", id}, {"name", name_in(rows, id)}});
		}
		return out;
	};
	for (auto& entry : listing.at("entries")) {
		const auto origin = text_of(entry, "repo_origin").value_or("");
		if (!origin.empty()) entry["teams"] = assigned(repo_owners, origin, teams);
		entry["subsidiaries"] = assigned(project_owners, entry.at("project").get<std::string>(), companies);
	}
	listing["teams"] = teams;
	listing["subsidiaries"] = std::move(companies);
}

} // namespace concordia::org
