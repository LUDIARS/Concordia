// Domain: configuration
#include "settings/resolve.hpp"

#include "settings/registry.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>

#include <cmath>

namespace concordia::settings {

using lapilli::json::Json;

namespace {

Json default_json(const SettingDefault& value) {
	struct Visitor {
		Json operator()(std::monostate) const { return nullptr; }
		Json operator()(bool v) const { return v; }
		Json operator()(std::int64_t v) const { return v; }
		Json operator()(std::string_view v) const { return std::string(v); }
		Json operator()(const std::vector<std::string_view>& v) const {
			Json out = Json::array();
			for (const auto item : v) out.push_back(std::string(item));
			return out;
		}
		Json operator()(EmptyMap) const { return Json::object(); }
	};
	return std::visit(Visitor{}, value);
}

//一覧は DB では JSON の配列、env では区切り。どちらも受ける
Json parse_list(const std::string& raw, ListEnvFormat format) {
	const auto trimmed = lapilli::text::js_trim(raw);
	Json out = Json::array();
	if (trimmed.starts_with('[')) {
		const auto parsed = lapilli::json::try_parse(trimmed);
		if (parsed && parsed->is_array()) {
			for (const auto& item : *parsed) {
				if (item.is_string() && !lapilli::text::js_trim(item.get<std::string>()).empty()) out.push_back(item);
			}
			return out;
		}
		//JSON として壊れていれば区切りとして読み直す
	}
	for (auto& item : split_list(trimmed, format)) out.push_back(std::move(item));
	return out;
}

//表の値。壊れていれば空の表 (出所は db のまま)
Json parse_map(const std::string& raw) {
	Json out = Json::object();
	const auto parsed = lapilli::json::try_parse(raw);
	if (!parsed || !parsed->is_object()) return out;
	for (const auto& [key, value] : parsed->items()) {
		if (value.is_string()) out[key] = value;
	}
	return out;
}

//解釈できない値は null (作らない)
Json parse_stored(const SettingDefinition& definition, const std::string& raw) {
	switch (definition.kind) {
		case SettingKind::Boolean: return raw == "1" || raw == "true";
		case SettingKind::Integer: {
			const double parsed = std::trunc(lapilli::js_math::js_to_number(raw));
			if (!std::isfinite(parsed)) return nullptr;
			if (std::abs(parsed) < 9007199254740992.0) return static_cast<std::int64_t>(parsed);
			return parsed;
		}
		case SettingKind::StringList: return parse_list(raw, definition.list_env_format.value_or(ListEnvFormat::Semicolon));
		case SettingKind::Json: return parse_map(raw);
		case SettingKind::Secret: return nullptr;
		case SettingKind::Enum:
		case SettingKind::String: return raw;
	}
	return nullptr;
}

Json optional_text(const std::optional<std::string_view>& value) {
	return value ? Json(std::string(*value)) : Json(nullptr);
}

Json definition_json(const SettingDefinition& d) {
	Json out = Json::object();
	out["key"] = std::string(d.key);
	out["section"] = std::string(section_id(d.section));
	out["label"] = std::string(d.label);
	out["description"] = std::string(d.description);
	out["kind"] = std::string(kind_name(d.kind));
	out["envName"] = optional_text(d.env_name);
	out["dbKey"] = optional_text(d.db_key);
	if (d.db_store) out["dbStore"] = std::string(store_name(*d.db_store));
	out["defaultValue"] = default_json(d.default_value);
	out["editable"] = d.editable;
	if (!d.enum_values.empty()) {
		Json values = Json::array();
		for (const auto value : d.enum_values) values.push_back(std::string(value));
		out["enumValues"] = std::move(values);
	}
	if (d.min_value) out["minValue"] = *d.min_value;
	if (d.max_value) out["maxValue"] = *d.max_value;
	if (d.pattern) {
		out["stringPattern"] = std::string(d.pattern->text);
		out["stringPatternDescription"] = std::string(d.pattern->description);
	}
	if (d.list_env_format) out["listEnvFormat"] = *d.list_env_format == ListEnvFormat::Semicolon ? "semicolon" : "comma-or-newline";
	if (d.managed_by) out["managedBy"] = std::string(*d.managed_by);
	return out;
}

} // namespace

std::vector<std::string> split_list(std::string_view raw, ListEnvFormat format) {
	const std::string_view separators = format == ListEnvFormat::Semicolon ? ";" : ",\n";
	std::vector<std::string> out;
	std::size_t start = 0;
	while (start <= raw.size()) {
		const auto end = std::min(raw.find_first_of(separators, start), raw.size());
		auto item = lapilli::text::js_trim(raw.substr(start, end - start));
		if (!item.empty()) out.push_back(std::move(item));
		start = end + 1;
	}
	return out;
}

Json resolve_setting(const SettingDefinition& definition, const ConfigReader& db, const config::Env& env) {
	std::optional<std::string> stored;
	if (definition.db_key) {
		stored = db.get(store_of(definition), std::string(*definition.db_key));
		//空の値は未設定として扱う (そのまま通すと出所が db に張り付き、env が効かなくなる)
		if (stored && lapilli::text::js_trim(*stored).empty()) stored.reset();
	}
	const auto from_env = definition.env_name ? env.get(*definition.env_name) : std::nullopt;
	const bool has_default = !std::holds_alternative<std::monostate>(definition.default_value);
	const char* source = stored ? "db" : from_env ? "env" : has_default ? "default" : "none";

	Json out = definition_json(definition);
	if (definition.kind == SettingKind::Secret) {
		out["value"] = nullptr;
		out["set"] = stored.has_value() || from_env.has_value();
		out["source"] = source;
		return out;
	}
	Json value = stored ? parse_stored(definition, *stored) : from_env ? parse_stored(definition, *from_env) : default_json(definition.default_value);
	if (definition.stopped_note) {
		out["value"] = false;
		out["storedValue"] = std::move(value);
		out["effectiveNote"] = std::string(*definition.stopped_note);
	} else {
		out["value"] = std::move(value);
	}
	out["source"] = source;
	return out;
}

Json settings_by_section(const ConfigReader& db, const config::Env& env) {
	Json sections = Json::array();
	for (const auto& info : setting_sections()) {
		Json settings = Json::array();
		for (const auto& definition : setting_definitions()) {
			if (definition.section == info.section) settings.push_back(resolve_setting(definition, db, env));
		}
		if (settings.empty()) continue;
		Json section = Json::object();
		section["id"] = std::string(info.id);
		section["label"] = std::string(info.label);
		section["description"] = std::string(info.description);
		section["settings"] = std::move(settings);
		sections.push_back(std::move(section));
	}
	return sections;
}

} // namespace concordia::settings
