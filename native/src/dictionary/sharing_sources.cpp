// Domain: org-dictionary
// @spec Cc の組織の辞書を Nexus が受け取る約束 (v1) / 4. 種類ごとの中身
#include "dictionary/sharing_sources.hpp"

#include "dictionary/inject_editor.hpp"

#include <lapilli/text.hpp>

namespace concordia::dictionary {

namespace {

using org::Tx;

Json parsed_or(const Json& stored, Json fallback) {
	if (!stored.is_string()) return fallback;
	auto parsed = lapilli::json::try_parse(stored.get<std::string>());
	return parsed ? std::move(*parsed) : std::move(fallback);
}

void add_injects(Tx& tx, std::vector<SharedEntry>& out) {
	for (const auto& definition : inject_definitions()) {
		auto current = current_inject(tx, definition);
		Json meta{{"target_kind", definition.target_kind}, {"workflow", definition.workflow}, {"case", definition.case_id}, {"apply_scope", definition.apply_scope},
			{"placeholders", definition.placeholders}, {"required_placeholders", definition.required_placeholders}};
		if (!definition.source_path.empty()) meta["source_path"] = definition.source_path;
		if (!definition.manual_kind.empty()) meta["manual_kind"] = definition.manual_kind;
		out.push_back({"inject", definition.id, definition.label, definition.apply_when, std::move(meta), std::move(current.content), "inject-sources",
			current.edited ? "organization" : "builtin"});
	}
}

void add_rules(Tx& tx, std::vector<SharedEntry>& out) {
	if (tx.has_table("harness_rules")) {
		for (const auto& row : tx.query("SELECT id, kind, title, description, builtin, sort_order FROM harness_rules"
										" WHERE enabled = 1 AND team_id IS NULL AND department_id IS NULL ORDER BY sort_order, id")) {
			const auto description = row.at("description").get<std::string>();
			const auto title = row.at("title").get<std::string>();
			const Json content{{"rule_type", "policy"}, {"effect", row.at("kind")}, {"title", title}, {"description", description}, {"sort_order", row.at("sort_order")}};
			out.push_back({"rule", "policy." + row.at("id").get<std::string>(), title.empty() ? lapilli::text::js_slice(description, 0, 60) : title,
				lapilli::text::js_slice(description, 0, 200), Json{{"rule_type", "policy"}}, lapilli::json::stringify(content), "harness-rules",
				row.at("builtin") == 1 ? "builtin" : "organization"});
		}
	}
	if (tx.has_table("rules")) {
		for (const auto& row : tx.query("SELECT id, description, trigger_type, tick_sec, event_kind, conditions, instructions, target, cooldown_sec FROM rules"
										" WHERE enabled = 1 AND removed_at IS NULL AND subsidiary_id IS NULL AND config_version = 1 ORDER BY id")) {
			const auto id = row.at("id").get<std::string>();
			Json content{{"rule_type", "operation"}};
			for (const char* key : {"id", "description", "trigger_type", "tick_sec", "event_kind", "instructions", "target", "cooldown_sec"}) content[key] = row.at(key);
			content["conditions"] = parsed_or(row.at("conditions"), Json::array());
			out.push_back({"rule", "operation." + id, id, org::text_of(row, "description").value_or(""), Json{{"rule_type", "operation"}},
				lapilli::json::stringify(content), "rules", "organization"});
		}
	}
}

void add_templates(Tx& tx, std::vector<SharedEntry>& out) {
	for (const auto& row : tx.query("SELECT * FROM delegation_templates WHERE is_active = 1 ORDER BY sort_order, call_name")) {
		const auto call_name = row.at("call_name").get<std::string>();
		const auto provider = row.at("target_provider").get<std::string>();
		const auto model = org::text_of(row, "model");
		const auto options = parsed_or(row.at("runtime_options_json"), Json::object());
		std::optional<std::string> role;
		if (provider == "claude") role = model ? model_role(*model) : model_role(call_name);
		Json effort = nullptr;
		if (options.is_object()) {
			for (const char* key : {"model_reasoning_effort", "reasoning_effort", "effort"}) {
				if (effort.is_null() && options.contains(key) && options.at(key).is_string()) effort = options.at(key);
			}
		}
		const Json content{{"provider", provider}, {"model_role", org::or_null(role)}, {"reasoning_effort", effort}, {"prompt_template", row.at("prompt_template")},
			{"input_schema", parsed_or(row.at("input_schema"), Json::array())}, {"category", row.at("category")}, {"project", row.at("project")}, {"emoji", row.at("emoji")},
			{"call_only", row.at("call_only") == 1}, {"review_only", row.at("review_only") == 1}};
		out.push_back({"template", call_name, row.at("title").get<std::string>(), row.at("description").get<std::string>(),
			Json{{"provider", provider}, {"model_role", org::or_null(role)}, {"category", row.at("category")}}, lapilli::json::stringify(content), "delegation-templates",
			"organization"});
	}
}

} // namespace

std::vector<SharedEntry> mirrored_entries(Tx& tx) {
	std::vector<SharedEntry> out;
	add_injects(tx, out);
	add_rules(tx, out);
	add_templates(tx, out);
	return out;
}

std::optional<std::string> model_role(std::string_view text) {
	const auto lower = lapilli::text::ascii_lower(text);
	for (const char* role : {"opus", "sonnet", "haiku", "fable"}) {
		if (lower.find(role) != std::string::npos) return role;
	}
	return std::nullopt;
}

void write_template(Tx& tx, const std::string& call_name, const std::string& title, const std::string& summary, const Json& content, std::int64_t now_ms,
	const std::string& new_id) {
	const auto current = tx.first("SELECT * FROM delegation_templates WHERE call_name = ?", {call_name});
	const auto provider = content.at("provider").get<std::string>();
	const auto& prompt = content.at("prompt_template");
	const auto flag = [&](const char* key) { return Json(content.at(key).get<bool>() ? 1 : 0); };
	//役割の無い物 (Claude でない提供元) は、同じ提供元なら前のモデルのまま。固定の名前は表に残るだけで配らない
	Json model = content.at("model_role");
	if (model.is_null() && current && current->at("target_provider") == Json(provider)) model = current->at("model");
	auto options = current ? parsed_or(current->at("runtime_options_json"), Json::object()) : Json::object();
	if (!options.is_object()) options = Json::object();
	for (const char* key : {"model_reasoning_effort", "reasoning_effort", "effort"}) options.erase(key);
	if (!content.at("reasoning_effort").is_null()) options[provider == "claude" ? "reasoning_effort" : "model_reasoning_effort"] = content.at("reasoning_effort");
	if (!current) {
		tx.exec("INSERT INTO delegation_templates(id, call_name, title, target_provider, prompt_template, created_at, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?)",
			{new_id, call_name, title, provider, prompt, now_ms, now_ms});
	}
	const auto id = current ? current->at("id").get<std::string>() : new_id;
	tx.exec("UPDATE delegation_templates SET title = ?, description = ?, target_provider = ?, model = ?, runtime_options_json = ?, prompt_template = ?, input_schema = ?,"
			" project = ?, is_active = 1, emoji = ?, call_only = ?, review_only = ?, category = ?, updated_at = ? WHERE id = ?",
		{title, summary, provider, model, lapilli::json::stringify(options), prompt, lapilli::json::stringify(content.at("input_schema")), content.at("project"),
			content.at("emoji"), flag("call_only"), flag("review_only"), content.at("category"), now_ms, id});
	record_template_prompt(tx, id, current ? current->at("prompt_template").get<std::string>() : prompt.get<std::string>(), prompt.get<std::string>(), now_ms);
}

bool retire_template(Tx& tx, const std::string& call_name, std::int64_t now_ms) {
	return tx.exec("UPDATE delegation_templates SET is_active = 0, updated_at = ? WHERE call_name = ? AND is_active = 1", {now_ms, call_name}) > 0;
}

} // namespace concordia::dictionary
