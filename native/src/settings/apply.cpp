// Domain: configuration
// @spec Cc 設定の MCP 操作
#include "settings/apply.hpp"

#include "settings/registry.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::settings {

using lapilli::json::Json;

namespace {

struct Invalid {
	std::string detail;
};
using Encoded = std::variant<std::optional<std::string>, Invalid>;

Encoded encode_text(const SettingDefinition& definition, const Json& value, std::string_view fallback) {
	if (value.is_null()) return std::nullopt;
	if (!value.is_string()) return Invalid{"expected a string or null"};
	auto trimmed = lapilli::text::js_trim(value.get<std::string>());
	if (trimmed.empty()) return std::nullopt;
	//秘密の値も同じ検査をするので、応答には説明の文だけを出す
	if (definition.pattern && !definition.pattern->matches(trimmed)) {
		return Invalid{std::string(definition.pattern->description.empty() ? fallback : definition.pattern->description)};
	}
	return std::optional<std::string>(std::move(trimmed));
}

Encoded encode_integer(const SettingDefinition& definition, const Json& value) {
	const double number = value.is_number() ? lapilli::json::js_number_value(value) : std::nan("");
	if (!std::isfinite(number) || std::trunc(number) != number) return Invalid{"expected an integer"};
	if (definition.min_value && number < static_cast<double>(*definition.min_value)) {
		return Invalid{"expected a value greater than or equal to " + std::to_string(*definition.min_value)};
	}
	if (definition.max_value && number > static_cast<double>(*definition.max_value)) {
		return Invalid{"expected a value less than or equal to " + std::to_string(*definition.max_value)};
	}
	return std::optional<std::string>(lapilli::json::number_to_js_string(number));
}

Encoded encode_enum(const SettingDefinition& definition, const Json& value) {
	if (!value.is_string()) return Invalid{"expected a string"};
	const auto text = value.get<std::string>();
	const auto& allowed = definition.enum_values;
	if (std::find(allowed.begin(), allowed.end(), text) != allowed.end()) return std::optional<std::string>(text);
	std::string names;
	for (const auto name : allowed) names += (names.empty() ? "" : " / ") + std::string(name);
	return Invalid{"expected one of " + names};
}

Encoded encode_list(const SettingDefinition& definition, const Json& value) {
	const bool strings = value.is_array() && std::all_of(value.begin(), value.end(), [](const Json& item) { return item.is_string(); });
	if (!strings) return Invalid{"expected an array of strings"};
	std::vector<std::string> cleaned;
	for (const auto& item : value) {
		auto trimmed = lapilli::text::js_trim(item.get<std::string>());
		if (!trimmed.empty()) cleaned.push_back(std::move(trimmed));
	}
	if (definition.validate_items) {
		if (auto invalid = definition.validate_items(cleaned)) return Invalid{std::move(*invalid)};
	}
	return std::optional<std::string>(lapilli::json::stringify(Json(cleaned)));
}

Encoded encode(const SettingDefinition& definition, const Json& value) {
	switch (definition.kind) {
		case SettingKind::Boolean:
			if (!value.is_boolean()) return Invalid{"expected a boolean"};
			return std::optional<std::string>(value.get<bool>() ? "1" : "0");
		case SettingKind::Integer: return encode_integer(definition, value);
		case SettingKind::Enum: return encode_enum(definition, value);
		case SettingKind::String: return encode_text(definition, value, "string does not match the required format");
		case SettingKind::Secret: return encode_text(definition, value, "secret does not match the required format");
		case SettingKind::StringList: return encode_list(definition, value);
		case SettingKind::Json: break;	//registry の検査が editable を禁じている
	}
	return Invalid{"structured settings are edited from their dedicated UI"};
}

} // namespace

Json UpdateRejection::json() const {
	Json out = Json::object();
	out["code"] = code;
	out["key"] = key;
	if (managed_by) out["managedBy"] = *managed_by;
	if (detail) out["detail"] = *detail;
	return out;
}

std::variant<PreparedUpdate, UpdateRejection> prepare_update(const std::string& key, const Json& value) {
	const auto* definition = find_setting(key);
	if (!definition) return UpdateRejection{"unknown_key", key, std::nullopt, std::nullopt};
	if (!definition->editable) {
		std::optional<std::string> managed_by;
		if (definition->managed_by) managed_by = std::string(*definition->managed_by);
		return UpdateRejection{"not_editable", key, std::move(managed_by), std::nullopt};
	}
	auto encoded = encode(*definition, value);
	if (auto* invalid = std::get_if<Invalid>(&encoded)) return UpdateRejection{"invalid_value", key, std::nullopt, std::move(invalid->detail)};
	return PreparedUpdate{key, store_of(*definition), std::string(definition->db_key.value()), std::move(std::get<std::optional<std::string>>(encoded)),
		definition->kind == SettingKind::Secret};
}

void persist_update(const PreparedUpdate& update, ConfigOps& ops) {
	if (update.stored) ops.set(update.store, update.db_key, *update.stored);
	else ops.remove(update.store, update.db_key);
}

} // namespace concordia::settings
