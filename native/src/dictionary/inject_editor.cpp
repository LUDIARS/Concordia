// Domain: org-dictionary
#include "dictionary/inject_editor.hpp"

#include <lapilli/crypto.hpp>

#include <algorithm>
#include <array>
#include <concepts>

namespace concordia::dictionary {

namespace {

using org::Tx;

constexpr std::string_view kTemplatePrefix = "delegation.template.";

struct Table {
	const char* name;
	const char* ddl;
};

//TS 版の移行を全部当てた後の形 (parity/tools/dictionary-more.mjs の期待値と照らす)
constexpr std::array<Table, 6> kTables = {{
	{"inject_manuals", "CREATE TABLE inject_manuals(kind TEXT PRIMARY KEY,content TEXT NOT NULL,updated_at INTEGER NOT NULL)"},
	{"delegation_templates", "CREATE TABLE delegation_templates(id TEXT PRIMARY KEY,call_name TEXT NOT NULL UNIQUE,title TEXT NOT NULL,description TEXT NOT NULL DEFAULT '',"
							 "target_provider TEXT NOT NULL,model TEXT,runtime_options_json TEXT NOT NULL DEFAULT '{}',prompt_template TEXT NOT NULL,"
							 "input_schema TEXT NOT NULL DEFAULT '[]',default_cwd TEXT,project TEXT,is_active INTEGER NOT NULL DEFAULT 1,emoji TEXT NOT NULL DEFAULT '',"
							 "call_only INTEGER NOT NULL DEFAULT 0,forum_tag INTEGER NOT NULL DEFAULT 0,category TEXT NOT NULL DEFAULT 'employee',"
							 "sort_order INTEGER NOT NULL DEFAULT 1000,created_at INTEGER NOT NULL,updated_at INTEGER NOT NULL,supervisor_platform TEXT,"
							 "supervisor_user_id TEXT,review_only INTEGER NOT NULL DEFAULT 0);"
							 "CREATE INDEX idx_delegation_templates_active ON delegation_templates(is_active, call_name)"},
	{"delegation_template_prompt_edits", "CREATE TABLE delegation_template_prompt_edits(template_id TEXT PRIMARY KEY,updated_at INTEGER NOT NULL)"},
	{"major_inject_overrides", "CREATE TABLE major_inject_overrides(target_id TEXT PRIMARY KEY,content TEXT NOT NULL,updated_at INTEGER NOT NULL)"},
	{"major_inject_history", "CREATE TABLE major_inject_history(version_id INTEGER PRIMARY KEY AUTOINCREMENT,target_id TEXT NOT NULL,"
							 "parent_version_id INTEGER REFERENCES major_inject_history(version_id),revision TEXT NOT NULL,content TEXT NOT NULL,actor TEXT NOT NULL,"
							 "change_kind TEXT NOT NULL,created_at INTEGER NOT NULL,operation_id TEXT UNIQUE);"
							 "CREATE INDEX idx_major_inject_history_target_version ON major_inject_history(target_id, version_id DESC)"},
	{"major_inject_file_ops", "CREATE TABLE major_inject_file_ops(operation_id TEXT PRIMARY KEY,target_id TEXT NOT NULL,"
							  "parent_version_id INTEGER NOT NULL REFERENCES major_inject_history(version_id),expected_revision TEXT NOT NULL,desired_revision TEXT NOT NULL,"
							  "content TEXT NOT NULL,actor TEXT NOT NULL,change_kind TEXT NOT NULL,created_at INTEGER NOT NULL,"
							  "status TEXT NOT NULL CHECK(status IN ('pending', 'applied', 'failed', 'uncertain', 'resolved')),failure_reason TEXT);"
							  "CREATE INDEX idx_major_inject_file_ops_target_status ON major_inject_file_ops(target_id, status)"},
}};

std::string revision_of(std::string_view content) { return lapilli::crypto::sha256_hex(content); }

// ---- 対象の見出し ----

struct Target {
	Json summary;	//TS 版 InjectSourceSummary
	const InjectDefinition* definition = nullptr;	//template なら無し
	std::string template_id;
};

Json summary_of(const InjectDefinition& d) {
	Json out{{"id", d.id}, {"label", d.label}, {"workflow", d.workflow}, {"case", d.case_id}, {"target_kind", d.target_kind}, {"origin", d.origin},
		{"apply_scope", d.apply_scope}};
	if (!d.scope_kind.empty()) out["scope_kind"] = d.scope_kind;
	if (!d.apply_when.empty()) out["apply_when"] = d.apply_when;
	out["placeholders"] = d.placeholders;
	out["required_placeholders"] = d.required_placeholders;
	out["max_bytes"] = kInjectMaxBytes;
	out["restorable"] = d.target_kind != "file";
	if (!d.source_path.empty()) out["source_path"] = d.source_path;
	return out;
}

Json summary_of(const Json& row) {
	return Json{{"id", std::string(kTemplatePrefix) + row.at("id").get<std::string>()}, {"label", row.at("title")}, {"workflow", "delegation"}, {"case", "template"},
		{"target_kind", "template"}, {"origin", "delegation_templates"}, {"apply_scope", "next_delegation_launch"},
		{"placeholders", input_names(row.at("input_schema").get<std::string>())}, {"required_placeholders", Json::array()}, {"max_bytes", kInjectMaxBytes},
		{"restorable", false}};
}

std::optional<Json> template_row(Tx& tx, const std::string& id) { return tx.first("SELECT * FROM delegation_templates WHERE id = ?", {id}); }

Target find_target(Tx& tx, const std::string& id) {
	if (const auto* definition = find_inject_definition(id)) return {summary_of(*definition), definition, {}};
	if (id.starts_with(kTemplatePrefix)) {
		const auto template_id = id.substr(kTemplatePrefix.size());
		if (const auto row = template_row(tx, template_id)) return {summary_of(*row), nullptr, template_id};
	}
	throw InjectError("unknown_target", 404);
}

// ---- 履歴 ----

std::optional<Json> latest(Tx& tx, const std::string& id) {
	return tx.first("SELECT * FROM major_inject_history WHERE target_id = ? ORDER BY version_id DESC LIMIT 1", {id});
}
std::optional<Json> version_row(Tx& tx, const std::string& id, std::int64_t version_id) {
	return tx.first("SELECT * FROM major_inject_history WHERE target_id = ? AND version_id = ?", {id, version_id});
}
std::optional<Json> pending(Tx& tx, const std::string& id) {
	return tx.first("SELECT * FROM major_inject_file_ops WHERE target_id = ? AND status IN ('pending', 'uncertain') ORDER BY created_at DESC LIMIT 1", {id});
}

Json append(Tx& tx, const std::string& id, const Json& parent_version_id, const std::string& content, const char* change_kind, std::int64_t now) {
	tx.exec("INSERT INTO major_inject_history(target_id, parent_version_id, revision, content, actor, change_kind, created_at, operation_id)"
			" VALUES (?, ?, ?, ?, 'unknown', ?, ?, NULL)",
		{id, parent_version_id, revision_of(content), content, change_kind, now});
	return latest(tx, id).value();
}

//今の文が履歴の最新と違えば版を足す
Json capture(Tx& tx, const std::string& id, const std::string& content, std::int64_t now) {
	const auto last = latest(tx, id);
	if (!last) return append(tx, id, nullptr, content, "baseline", now);
	if (last->at("content").get<std::string>() == content) return *last;
	return append(tx, id, last->at("version_id"), content, "external_import", now);
}

// ---- 今の文 ----

Json source_of(Tx& tx, const Target& target) {
	const auto id = target.summary.at("id").get<std::string>();
	const auto last = latest(tx, id);
	std::string content;
	Json updated_at = nullptr;
	if (!target.definition) {
		const auto row = template_row(tx, target.template_id);
		if (!row) throw InjectError("unknown_target", 404);
		content = row->at("prompt_template").get<std::string>();
		updated_at = row->at("updated_at");
	} else if (target.definition->target_kind == "file") {
		content = last ? last->at("content").get<std::string>() : target.definition->content;
	} else {
		const bool manual = target.definition->target_kind == "manual";
		const auto row = manual ? tx.first("SELECT content, updated_at FROM inject_manuals WHERE kind = ?", {target.definition->manual_kind})
								: tx.first("SELECT content, updated_at FROM major_inject_overrides WHERE target_id = ?", {id});
		content = row ? row->at("content").get<std::string>() : target.definition->content;
		if (row) updated_at = row->at("updated_at");
	}
	auto out = target.summary;
	out["content"] = content;
	out["revision"] = revision_of(content);
	if (!updated_at.is_null()) out["updated_at"] = updated_at;
	out["history_version_id"] = last ? last->at("version_id") : Json(nullptr);
	return out;
}

void write_content(Tx& tx, const Target& target, const std::string& content, std::int64_t now) {
	if (!target.definition) {
		tx.exec("UPDATE delegation_templates SET prompt_template = ?, updated_at = ? WHERE id = ?", {content, now, target.template_id});
		tx.exec("INSERT INTO delegation_template_prompt_edits(template_id, updated_at) VALUES (?, ?) ON CONFLICT(template_id) DO UPDATE SET updated_at = excluded.updated_at",
			{target.template_id, now});
	} else if (target.definition->target_kind == "manual") {
		tx.exec("INSERT INTO inject_manuals(kind, content, updated_at) VALUES (?, ?, ?)"
				" ON CONFLICT(kind) DO UPDATE SET content = excluded.content, updated_at = excluded.updated_at",
			{target.definition->manual_kind, content, now});
	} else if (target.definition->target_kind == "builder") {
		tx.exec("INSERT INTO major_inject_overrides(target_id, content, updated_at) VALUES (?, ?, ?)"
				" ON CONFLICT(target_id) DO UPDATE SET content = excluded.content, updated_at = excluded.updated_at",
			{target.definition->id, content, now});
	}
	//file は履歴の最新の版がそのまま今の文
}

void check_placeholders(const Target& target, const std::string& content) {
	PlaceholderErrors errors;
	if (!target.definition) errors.unknown = unknown_template_variables(target.summary.at("placeholders").get<std::vector<std::string>>(), content);
	else if (target.definition->target_kind == "builder") errors = check_builder_placeholders(*target.definition, content);
	if (errors.unknown.empty() && errors.missing.empty()) return;
	throw InjectError("invalid_placeholders", 400, Json{{"unknown", errors.unknown}, {"missing", errors.missing}});
}

//食い違いの応答は、残した版を消さないよう transaction を通してから投げる
Json settle(Json outcome) {
	if (outcome.contains("conflict")) throw InjectError(outcome.at("code").get<std::string>(), 409, outcome.at("conflict"));
	return outcome.at("source");
}
Json conflict(const char* code, Json source) { return Json{{"code", code}, {"conflict", std::move(source)}}; }

void push_unique(std::vector<std::string>& list, std::string value) {
	if (std::find(list.begin(), list.end(), value) == list.end()) list.push_back(std::move(value));
}

} // namespace

void ensure_inject_schema(lapilli::sqlite::Database& db) {
	for (const auto& table : kTables) org::ensure_table(db, table.name, table.ddl);
}

// ---- 名前の検査 ----

PlaceholderErrors check_builder_placeholders(const InjectDefinition& definition, std::string_view content) {
	constexpr std::string_view kOpen = "[[CC:";
	std::vector<std::string> found;
	std::string rest;	//正しい印を除いた残り
	for (std::size_t at = 0; at < content.size();) {
		if (content.substr(at).starts_with(kOpen)) {
			const auto begin = at + kOpen.size();
			const auto end = content.find(']', begin);
			if (end != std::string_view::npos && end > begin && content.substr(end).starts_with("]]")) {
				found.emplace_back(content.substr(begin, end - begin));
				at = end + 2;
				continue;
			}
		}
		rest += content[at++];
	}
	const auto contains = [](const std::vector<std::string>& list, const std::string& name) { return std::find(list.begin(), list.end(), name) != list.end(); };
	PlaceholderErrors out;
	for (auto& name : found) {
		const bool plain = name.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") == std::string::npos;
		if (!plain || !contains(definition.placeholders, name)) push_unique(out.unknown, name);
	}
	if (rest.find(kOpen) != std::string::npos) push_unique(out.unknown, "malformed_token");
	for (const auto& name : definition.required_placeholders) {
		if (!contains(found, name)) out.missing.push_back(name);
	}
	return out;
}

std::vector<std::string> unknown_template_variables(const std::vector<std::string>& known, std::string_view content) {
	std::vector<std::string> out;
	const auto starts = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
	for (std::size_t at = 0; (at = content.find("${", at)) != std::string_view::npos;) {
		auto end = at + 2;
		if (end < content.size() && starts(content[end])) {
			while (end < content.size() && (starts(content[end]) || (content[end] >= '0' && content[end] <= '9'))) ++end;
			const std::string name(content.substr(at + 2, end - at - 2));
			if (end < content.size() && content[end] == ':') end = std::min(content.find('}', end), content.size());
			if (end < content.size() && content[end] == '}') {
				if (std::find(known.begin(), known.end(), name) == known.end()) push_unique(out, name);
				at = end + 1;
				continue;
			}
		}
		++at;
	}
	return out;
}

std::vector<std::string> input_names(const std::string& input_schema) {
	std::vector<std::string> out;
	const auto parsed = lapilli::json::try_parse(input_schema);
	if (!parsed || !parsed->is_array()) return out;
	for (const auto& item : *parsed) {
		if (!item.is_object() || !item.contains("name") || !item.at("name").is_string()) continue;
		const auto type = item.value("type", Json(nullptr));
		if (type == Json("string") || type == Json("number") || type == Json("boolean")) out.push_back(item.at("name").get<std::string>());
	}
	return out;
}

// ---- 読む ----

std::vector<Json> InjectEditor::list() {
	std::vector<Json> out;
	for (const auto& definition : inject_definitions()) out.push_back(summary_of(definition));
	store_.read([&](Tx& tx) {
		for (const auto& row : tx.query("SELECT id, title, input_schema FROM delegation_templates ORDER BY sort_order ASC, call_name ASC")) out.push_back(summary_of(row));
		return true;
	});
	return out;
}

Json InjectEditor::get(const std::string& id) {
	return store_.read([&](Tx& tx) { return source_of(tx, find_target(tx, id)); });
}

template <std::invocable<org::Tx&> F>
Json InjectEditor::change(F&& run) {
	return settle(store_.write(std::forward<F>(run)));
}

Json InjectEditor::history(const std::string& id, std::optional<std::int64_t> before, std::int64_t limit) {
	const auto page = [&](Tx& tx) {
		auto rows = before ? tx.query("SELECT * FROM major_inject_history WHERE target_id = ? AND version_id < ? ORDER BY version_id DESC LIMIT ?", {id, *before, limit})
						   : tx.query("SELECT * FROM major_inject_history WHERE target_id = ? ORDER BY version_id DESC LIMIT ?", {id, limit});
		Json versions = Json::array();
		for (auto& row : rows) {
			row.erase("content");
			versions.push_back(std::move(row));
		}
		const auto open = pending(tx, id);
		const bool more = static_cast<std::int64_t>(versions.size()) == limit;
		Json next = more ? versions.back().at("version_id") : Json(nullptr);
		return Json{{"versions", std::move(versions)}, {"next_before", std::move(next)},
			{"pending", open ? Json{{"operation_id", open->at("operation_id")}, {"status", open->at("status")}, {"created_at", open->at("created_at")},
										{"failure_reason", open->at("failure_reason")}}
							 : Json(nullptr)}};
	};
	if (!write_enabled_) {
		return store_.read([&](Tx& tx) {
			find_target(tx, id);
			return page(tx);
		});
	}
	return store_.write([&](Tx& tx) {
		const auto source = source_of(tx, find_target(tx, id));
		capture(tx, id, source.at("content").get<std::string>(), clock_.now_ms());
		return page(tx);
	});
}

Json InjectEditor::history_version(const std::string& id, std::int64_t version_id) {
	history(id, std::nullopt, 1);
	return store_.read([&](Tx& tx) {
		const auto version = version_row(tx, id, version_id);
		if (!version) throw InjectError("unknown_version", 404);
		const auto& parent = version->at("parent_version_id");
		return Json{{"version", *version}, {"parent", parent.is_null() ? Json(nullptr) : version_row(tx, id, parent.get<std::int64_t>()).value_or(Json(nullptr))}};
	});
}

// ---- 書く ----

Json InjectEditor::put(const std::string& id, const std::string& content, const Expected& expected, const char* change_kind) {
	if (content.size() > kInjectMaxBytes) throw InjectError("content_too_large", 400, Json{{"max_bytes", kInjectMaxBytes}});
	return change([&](Tx& tx) {
		const auto now = clock_.now_ms();
		const auto target = find_target(tx, id);
		auto current = source_of(tx, target);
		const auto before = current.at("content").get<std::string>();
		const auto parent = capture(tx, id, before, now);
		current["history_version_id"] = parent.at("version_id");
		if (pending(tx, id)) return conflict("file_outcome_unknown", current);
		if (current.at("revision") != Json(expected.revision) || (expected.version_id && parent.at("version_id") != *expected.version_id)) return conflict("revision_conflict", current);
		if (content == before && std::string_view(change_kind) != "restore_version") return Json{{"source", current}};
		check_placeholders(target, content);
		write_content(tx, target, content, now);
		append(tx, id, parent.at("version_id"), content, change_kind, now);
		return Json{{"source", source_of(tx, target)}};
	});
}

Json InjectEditor::restore_default(const std::string& id, const Expected& expected) {
	return change([&](Tx& tx) {
		const auto now = clock_.now_ms();
		const auto target = find_target(tx, id);
		if (!target.summary.at("restorable").get<bool>()) throw InjectError("restore_unavailable", 400);
		auto current = source_of(tx, target);
		const auto parent = capture(tx, id, current.at("content").get<std::string>(), now);
		current["history_version_id"] = parent.at("version_id");
		if (current.at("revision") != Json(expected.revision) || (expected.version_id && parent.at("version_id") != *expected.version_id)) return conflict("revision_conflict", current);
		if (target.definition->target_kind == "builder") tx.exec("DELETE FROM major_inject_overrides WHERE target_id = ?", {id});
		else write_content(tx, target, target.definition->content, now);
		append(tx, id, parent.at("version_id"), target.definition->content, "restore_default", now);
		return Json{{"source", source_of(tx, target)}};
	});
}

Json InjectEditor::restore_version(const std::string& id, std::int64_t version_id, const Expected& expected) {
	const auto content = history_version(id, version_id).at("version").at("content").get<std::string>();
	return put(id, content, expected, "restore_version");
}

Json InjectEditor::resolve_file_outcome(const std::string& id, const std::string& operation_id, const Expected& expected) {
	return change([&](Tx& tx) {
		const auto now = clock_.now_ms();
		const auto target = find_target(tx, id);
		if (target.summary.at("target_kind") != Json("file")) throw InjectError("file_target_required", 400);
		auto current = source_of(tx, target);
		const auto open = pending(tx, id);
		if (!open || open->at("operation_id") != Json(operation_id)) return conflict("operation_not_pending", current);
		const auto content = current.at("content").get<std::string>();
		const auto parent = capture(tx, id, content, now);
		current["history_version_id"] = parent.at("version_id");
		if (current.at("revision") != Json(expected.revision) || (expected.version_id && parent.at("version_id") != *expected.version_id)) return conflict("revision_conflict", current);
		append(tx, id, parent.at("version_id"), content, "resolve_file_outcome", now);
		tx.exec("UPDATE major_inject_file_ops SET status = 'resolved', failure_reason = 'current_file_accepted_by_admin' WHERE operation_id = ?", {operation_id});
		return Json{{"source", source_of(tx, target)}};
	});
}

// ---- 手引き ----

std::vector<Json> InjectEditor::manuals() {
	auto rows = store_.read([](Tx& tx) { return tx.query("SELECT * FROM inject_manuals"); });
	const auto& kinds = manual_kinds();
	const auto place = [&](const Json& row) { return std::find(kinds.begin(), kinds.end(), row.at("kind").get<std::string>()) - kinds.begin(); };
	for (const auto& kind : kinds) {
		if (std::none_of(rows.begin(), rows.end(), [&](const Json& row) { return row.at("kind") == Json(kind); })) {
			rows.push_back(Json{{"kind", kind}, {"content", find_manual(kind)->content}, {"updated_at", 0}});
		}
	}
	std::stable_sort(rows.begin(), rows.end(), [&](const Json& a, const Json& b) { return place(a) < place(b); });
	return rows;
}

Json InjectEditor::put_manual(const std::string& kind, const std::string& content) {
	const auto* definition = find_manual(kind);
	return store_.write([&](Tx& tx) {
		const auto now = clock_.now_ms();
		const Target target{summary_of(*definition), definition, {}};
		const auto before = source_of(tx, target).at("content").get<std::string>();
		const auto parent = capture(tx, definition->id, before, now);
		write_content(tx, target, content, now);
		if (content != before) append(tx, definition->id, parent.at("version_id"), content, "edit", now);
		return tx.first("SELECT * FROM inject_manuals WHERE kind = ?", {kind}).value();
	});
}

// ---- 辞書の配布から ----

CurrentInject current_inject(Tx& tx, const InjectDefinition& definition) {
	const Target target{summary_of(definition), &definition, {}};
	auto content = source_of(tx, target).at("content").get<std::string>();
	const bool edited = content != definition.content;
	return {std::move(content), edited};
}

void record_template_prompt(Tx& tx, const std::string& template_id, const std::string& before, const std::string& after, std::int64_t now_ms) {
	if (before == after) return;
	const auto id = std::string(kTemplatePrefix) + template_id;
	const auto parent = capture(tx, id, before, now_ms);
	append(tx, id, parent.at("version_id"), after, "edit", now_ms);
	tx.exec("INSERT INTO delegation_template_prompt_edits(template_id, updated_at) VALUES (?, ?) ON CONFLICT(template_id) DO UPDATE SET updated_at = excluded.updated_at",
		{template_id, now_ms});
}

} // namespace concordia::dictionary
