// Domain: configuration
#include "settings/registry.hpp"

#include "settings/definitions/definitions.hpp"

#include <map>
#include <set>
#include <stdexcept>

namespace concordia::settings {

namespace {

[[noreturn]] void broken(const SettingDefinition& definition, std::string_view why) {
	throw std::logic_error("setting " + std::string(definition.key) + " " + std::string(why));
}

std::vector<SettingDefinition> collect() {
	std::vector<SettingDefinition> all;
	const auto append = [&all](std::vector<SettingDefinition> part) {
		for (auto& definition : part) all.push_back(std::move(definition));
	};
	append(core_settings());
	append(workspace_settings());
	append(llm_settings());
	append(discord_settings());
	append(slack_settings());
	append(session_settings());
	append(compaction_settings());
	append(delegation_settings());
	append(harness_settings());
	append(workflow_settings());
	append(service_settings());
	append(observability_settings());
	append(logging_settings());
	append(cache_settings());
	append(pr_queue_settings());
	append(github_issue_settings());
	append(federation_settings());
	append(management_settings());
	append(runtime_settings());
	append(glab_unity_hub_settings());
	append(powershell_settings());
	append(io_voice_settings());
	append(owner_principal_settings());
	validate_definitions(all);
	return all;
}

} // namespace

void validate_definitions(const std::vector<SettingDefinition>& definitions) {
	std::set<std::string_view> seen;
	for (const auto& d : definitions) {
		if (!seen.insert(d.key).second) throw std::logic_error("duplicate setting key: " + std::string(d.key));
		if (!d.env_name && !d.db_key) broken(d, "has neither envName nor dbKey (unsettable)");
		if (d.editable && !d.db_key) broken(d, "is editable but has no dbKey to persist into");
		if (d.kind == SettingKind::Enum && d.enum_values.empty()) broken(d, "is an enum without enumValues");
		if ((d.min_value || d.max_value) && d.kind != SettingKind::Integer) broken(d, "has numeric bounds but is not an integer");
		if (d.pattern) {
			if (d.kind != SettingKind::String && d.kind != SettingKind::Secret) broken(d, "has a string pattern but is not a string or secret");
			if (d.pattern->description.empty()) broken(d, "has a string pattern without a description");
			if (d.pattern->matches == nullptr) broken(d, "has an invalid string pattern");
		}
		if (d.validate_items && d.kind != SettingKind::StringList) broken(d, "has validateItems but is not a string-list");
		if (d.list_env_format && d.kind != SettingKind::StringList) broken(d, "has listEnvFormat but is not a string-list");
		if (d.min_value && d.max_value && *d.min_value > *d.max_value) broken(d, "has minValue greater than maxValue");
		//revisor_config / github_config は専用の口が書く
		if (d.editable && d.db_store && (*d.db_store == SettingStore::Revisor || *d.db_store == SettingStore::Github)) {
			broken(d, "is editable but stored in read-only " + std::string(store_name(*d.db_store)) + "_config");
		}
		if (d.kind == SettingKind::Json && d.editable) broken(d, "is json and must not be editable via the generic PUT");
		if (d.kind == SettingKind::Json && !d.managed_by) broken(d, "is json and must declare managedBy");
	}
}

const std::vector<SettingDefinition>& setting_definitions() {
	static const std::vector<SettingDefinition> kAll = collect();
	return kAll;
}

const SettingDefinition* find_setting(std::string_view key) {
	static const std::map<std::string_view, const SettingDefinition*> kByKey = [] {
		std::map<std::string_view, const SettingDefinition*> out;
		for (const auto& definition : setting_definitions()) out.emplace(definition.key, &definition);
		return out;
	}();
	const auto it = kByKey.find(key);
	return it == kByKey.end() ? nullptr : it->second;
}

} // namespace concordia::settings
