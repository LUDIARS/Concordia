// Domain: org-dictionary
// @spec 主要 Inject 文面の編集と適用
#include "dictionary/builtin.hpp"

#include "dictionary/builtin_texts.hpp"

#include <algorithm>

namespace concordia::dictionary {

namespace {

const Json& texts() {
	static const Json kTexts = [] {
		std::string all;
		for (const auto part : kBuiltinTexts) all += part;
		return lapilli::json::parse(all);
	}();
	return kTexts;
}

std::vector<std::string> strings(const Json& list) {
	std::vector<std::string> out;
	for (const auto& item : list) out.push_back(item.get<std::string>());
	return out;
}

std::vector<InjectDefinition> build() {
	std::vector<InjectDefinition> out;
	for (const auto& entry : texts().at("definitions")) {
		out.push_back({entry.at("id"), entry.at("label"), entry.at("workflow"), entry.at("case"), "builder", "builtin_override", entry.at("apply_scope"),
			entry.at("scope_kind"), entry.value("apply_when", std::string()), {}, {}, strings(entry.at("placeholders")), strings(entry.at("required_placeholders")),
			entry.at("default_content")});
	}
	for (const auto& entry : texts().at("files")) {
		out.push_back({entry.at("id"), entry.at("label"), "rules", "file", "file", "repo_file", "next_file_read", {}, {}, entry.at("path"), {}, {}, {}, entry.at("content")});
	}
	for (const auto& entry : texts().at("manuals")) {
		const auto kind = entry.at("kind").get<std::string>();
		out.push_back({"delegation.manual." + entry.at("key").get<std::string>(), "kind: " + kind, "delegation", "manual", "manual", "inject_manuals",
			"next_delegation_launch", {}, {}, {}, kind, {}, {}, entry.at("content")});
	}
	return out;
}

} // namespace

const std::vector<InjectDefinition>& inject_definitions() {
	static const auto kDefinitions = build();
	return kDefinitions;
}

const InjectDefinition* find_inject_definition(std::string_view id) {
	const auto& all = inject_definitions();
	const auto it = std::find_if(all.begin(), all.end(), [&](const InjectDefinition& entry) { return entry.id == id; });
	return it == all.end() ? nullptr : &*it;
}

const std::vector<std::string>& manual_kinds() {
	static const auto kKinds = [] {
		std::vector<std::string> out;
		for (const auto& entry : texts().at("manuals")) out.push_back(entry.at("kind").get<std::string>());
		return out;
	}();
	return kKinds;
}

const InjectDefinition* find_manual(std::string_view kind) {
	for (const auto& entry : inject_definitions()) {
		if (entry.target_kind == "manual" && entry.manual_kind == kind) return &entry;
	}
	return nullptr;
}

const Json& use_case_formats() { return texts().at("formats"); }

const Json* find_use_case_format(std::string_view key) {
	for (const auto& entry : use_case_formats()) {
		if (entry.at("key").get<std::string>() == key) return &entry;
	}
	return nullptr;
}

} // namespace concordia::dictionary
