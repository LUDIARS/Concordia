// Domain: governance
// @spec 子会社 Delegation — 設計
// 子会社 (TS 版 src/db/subsidiary-repo.ts・src/subsidiary/name-slug.ts の決定的な部分の写し)。Bot と起動は写さない
#include "org/registry.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <set>

namespace concordia::org {

namespace {

constexpr std::size_t kNameMax = 64;

bool is_slug_char(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

std::optional<Json> find(Tx& tx, const std::string& id) { return tx.first("SELECT * FROM subsidiaries WHERE id = ?", {id}); }

//slugifySubsidiaryName: 使えない文字の並びを - 1 つに、両端の - を落とし、64 文字まで。英字で始まらなければ s- を付ける。作れなければ空
std::string slugify(const std::string& raw) {
	std::string body;
	bool replaced = false;
	for (const char c : lapilli::text::ascii_lower(raw)) {
		if (is_slug_char(c)) {
			body += c;
			replaced = false;
		} else if (!replaced) {
			body += '-';
			replaced = true;
		}
	}
	const auto begin = body.find_first_not_of('-');
	if (begin == std::string::npos) return {};
	body = body.substr(begin, body.find_last_not_of('-') - begin + 1).substr(0, kNameMax);
	if (body.front() < 'a' || body.front() > 'z') body = ("s-" + body).substr(0, kNameMax);
	return is_subsidiary_name(body) ? body : std::string();
}

std::string uniquify(Store& store, const Clock& clock, const std::string& base) {
	if (!subsidiary_name_taken(store, base)) return base;
	for (int i = 2; i <= 50; ++i) {
		const auto candidate = (base + "-" + std::to_string(i)).substr(0, kNameMax);
		if (!subsidiary_name_taken(store, candidate)) return candidate;
	}
	return (base.substr(0, 55) + "-" + clock.new_uuid().substr(0, 8)).substr(0, kNameMax);
}

std::vector<std::string> projects_in(Store& store, const char* table, const std::string& id) {
	std::vector<std::string> out;
	const auto rows = store.read([&](Tx& tx) { return tx.query(std::string("SELECT project FROM ") + table + " WHERE subsidiary_id = ? ORDER BY project ASC", {id}); });
	for (const auto& row : rows) out.push_back(row.at("project").get<std::string>());
	return out;
}

void replace_projects(Store& store, const char* table, const std::string& id, const std::vector<std::string>& projects) {
	store.write([&](Tx& tx) {
		tx.exec(std::string("DELETE FROM ") + table + " WHERE subsidiary_id = ?", {id});
		for (const auto& raw : projects) {
			const auto project = lapilli::text::js_trim(raw);
			if (!project.empty()) tx.exec(std::string("INSERT INTO ") + table + "(subsidiary_id, project) VALUES (?, ?) ON CONFLICT DO NOTHING", {id, project});
		}
		return true;
	});
}

} // namespace

std::vector<Json> list_subsidiaries(Store& store) {
	return store.read([](Tx& tx) { return tx.query("SELECT * FROM subsidiaries ORDER BY name ASC"); });
}

std::optional<Json> find_subsidiary(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return find(tx, id); });
}

bool subsidiary_name_taken(Store& store, const std::string& name) {
	return store.read([&](Tx& tx) { return tx.first("SELECT id FROM subsidiaries WHERE name = ?", {name}).has_value(); });
}

bool is_subsidiary_name(std::string_view name) {
	return !name.empty() && name.size() <= kNameMax && name.front() >= 'a' && name.front() <= 'z' && std::all_of(name.begin(), name.end(), is_slug_char);
}

SubsidiaryName resolve_subsidiary_name(Store& store, const Clock& clock, const std::string& raw_input, const std::string& display_name) {
	const auto raw = lapilli::text::js_trim(raw_input);
	if (is_subsidiary_name(raw)) return {raw, false, "raw"};
	for (const auto& source : {raw, display_name}) {
		if (const auto slug = slugify(source); !slug.empty()) return {uniquify(store, clock, slug), true, "slug"};
	}
	return {uniquify(store, clock, "sub-" + clock.new_uuid().substr(0, 8)), true, "random"};
}

Json create_subsidiary(Store& store, const Clock& clock, const SubsidiaryName& name, const Json& input) {
	return store.write([&](Tx& tx) {
		const auto field = [&](const char* key, Json fallback) { return input.contains(key) ? input.at(key) : std::move(fallback); };
		const auto model = lapilli::text::js_trim(text_of(input, "guard_model").value_or(""));
		const auto id = clock.new_uuid();
		const auto now = clock.now_ms();
		tx.exec("INSERT INTO subsidiaries(id, name, display_name, description, platform, mode, enabled, guild_id, application_id, channel_id, bot_token_enc, app_token_enc, "
				"guard_model, guard_scope, default_team_id, created_at, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
			{id, name.name, field("display_name", ""), field("description", ""), field("platform", "discord"), field("mode", "subsidiary"),
				input.value("enabled", false) ? 1 : 0, field("guild_id", nullptr), field("application_id", nullptr), field("channel_id", nullptr),
				field("bot_token_enc", nullptr), field("app_token_enc", nullptr), model.empty() ? "sonnet" : model, field("guard_scope", ""), nullptr, now, now});
		return find(tx, id).value();
	});
}

std::optional<Json> update_subsidiary(Store& store, const Clock& clock, const std::string& id, const Json& input) {
	return store.write([&](Tx& tx) -> std::optional<Json> {
		const auto current = find(tx, id);
		if (!current) return std::nullopt;
		const auto keep = [&](const char* name) { return input.contains(name) ? input.at(name) : current->at(name); };
		const auto model = lapilli::text::js_trim(text_of(input, "guard_model").value_or(""));
		tx.exec("UPDATE subsidiaries SET display_name = ?, description = ?, platform = ?, mode = ?, enabled = ?, guild_id = ?, application_id = ?, channel_id = ?, "
				"bot_token_enc = ?, app_token_enc = ?, guard_model = ?, guard_scope = ?, default_team_id = ?, updated_at = ? WHERE id = ?",
			{keep("display_name"), keep("description"), keep("platform"), keep("mode"),
				input.contains("enabled") ? Json(input.at("enabled").get<bool>() ? 1 : 0) : current->at("enabled"), keep("guild_id"), keep("application_id"),
				keep("channel_id"), keep("bot_token_enc"), keep("app_token_enc"), model.empty() ? current->at("guard_model") : Json(model), keep("guard_scope"),
				keep("default_team_id"), clock.now_ms(), id});
		return find(tx, id);
	});
}

bool delete_subsidiary(Store& store, const std::string& id) {
	return store.write([&](Tx& tx) {
		if (tx.has_table("subsidiary_delegations")) tx.exec("DELETE FROM subsidiary_delegations WHERE subsidiary_id = ?", {id});
		for (const char* table : {"subsidiary_locks", "subsidiary_requests", "subsidiary_projects", "subsidiary_deploy_notify", "subsidiary_deploy_projects"}) {
			tx.exec(std::string("DELETE FROM ") + table + " WHERE subsidiary_id = ?", {id});
		}
		return tx.exec("DELETE FROM subsidiaries WHERE id = ?", {id}) > 0;
	});
}

std::vector<std::string> subsidiary_projects(Store& store, const std::string& id) { return projects_in(store, "subsidiary_projects", id); }
void set_subsidiary_projects(Store& store, const std::string& id, const std::vector<std::string>& projects) { replace_projects(store, "subsidiary_projects", id, projects); }
std::vector<std::string> subsidiary_deploy_projects(Store& store, const std::string& id) { return projects_in(store, "subsidiary_deploy_projects", id); }
void set_subsidiary_deploy_projects(Store& store, const std::string& id, const std::vector<std::string>& projects) {
	replace_projects(store, "subsidiary_deploy_projects", id, projects);
}

std::vector<Json> subsidiary_deploy_notify(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) {
		return tx.query("SELECT subsidiary_id, kind, target, enabled FROM subsidiary_deploy_notify WHERE subsidiary_id = ? ORDER BY kind, target", {id});
	});
}

void set_subsidiary_deploy_notify(Store& store, const std::string& id, const Json& targets) {
	store.write([&](Tx& tx) {
		tx.exec("DELETE FROM subsidiary_deploy_notify WHERE subsidiary_id = ?", {id});
		for (const auto& target : targets) {
			tx.exec("INSERT INTO subsidiary_deploy_notify(subsidiary_id, kind, target, enabled) VALUES (?, ?, ?, ?)",
				{id, target.at("kind"), target.at("target"), target.at("enabled").get<bool>() ? 1 : 0});
		}
		return true;
	});
}

std::vector<Json> subsidiary_delegations(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) {
		if (!tx.has_table("subsidiary_delegations")) return std::vector<Json>{};
		return tx.query("SELECT * FROM subsidiary_delegations WHERE subsidiary_id = ? ORDER BY is_default DESC, call_name ASC", {id});
	});
}

std::vector<Json> subsidiary_locks(Store& store, const std::string& id) {
	return store.read([&](Tx& tx) { return tx.query("SELECT * FROM subsidiary_locks WHERE subsidiary_id = ? ORDER BY locked_at DESC", {id}, {"id"}); });
}

void lock_requester(Store& store, const Clock& clock, const std::string& id, const Json& input) {
	store.write([&](Tx& tx) {
		tx.exec("INSERT INTO subsidiary_locks(subsidiary_id, platform, platform_user_id, user_label, reason, locked_at) VALUES (?, ?, ?, ?, ?, ?) "
				"ON CONFLICT(subsidiary_id, platform, platform_user_id) DO UPDATE SET user_label = excluded.user_label, reason = excluded.reason, "
				"locked_at = excluded.locked_at",
			{id, input.at("platform"), input.at("platform_user_id"), text_of(input, "user_label").value_or(""), text_of(input, "reason").value_or(""), clock.now_ms()});
		return true;
	});
}

bool unlock_requester(Store& store, const std::string& id, const std::string& platform, const std::string& user_id) {
	return store.write([&](Tx& tx) {
		return tx.exec("DELETE FROM subsidiary_locks WHERE subsidiary_id = ? AND platform = ? AND platform_user_id = ?", {id, platform, user_id}) > 0;
	});
}

std::vector<Json> subsidiary_requests(Store& store, const std::string& id, std::int64_t limit) {
	return store.read([&](Tx& tx) { return tx.query("SELECT * FROM subsidiary_requests WHERE subsidiary_id = ? ORDER BY created_at DESC LIMIT ?", {id, limit}); });
}

Json subsidiary_requests_since(Store& store, const std::string& id, std::int64_t since_ms) {
	Json out{{"allow", 0}, {"deny", 0}};
	const auto rows = store.read([&](Tx& tx) {
		return tx.query("SELECT decision, COUNT(*) AS n FROM subsidiary_requests WHERE subsidiary_id = ? AND created_at >= ? GROUP BY decision", {id, since_ms});
	});
	for (const auto& row : rows) {
		const auto decision = row.at("decision").get<std::string>();
		if (out.contains(decision)) out[decision] = row.at("n");
	}
	return out;
}

} // namespace concordia::org
