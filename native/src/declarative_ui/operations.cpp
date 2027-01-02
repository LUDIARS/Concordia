// Domain: declarative-ui
// @implements SPEC-CC-DECLARATIVE-UI-OPERATIONS
#include "declarative_ui/operations.hpp"

#include "custom_frontend/contract.hpp"
#include "interfaces/catalog.hpp"

namespace concordia::declarative_ui {

using lapilli::Json;

namespace {

Json shape_of(const std::vector<interfaces::Field>& fields) {
	Json properties = Json::object();
	Json required = Json::array();
	for (const auto& field : fields) {
		auto schema = field.schema;
		//中を口の側で検査する値。書式が書けるのは、型 1 つか、それと null の組だけ
		if (schema.contains("type") && schema.at("type").is_array() && schema.at("type").back() != "null") schema.erase("type");
		properties[field.name] = std::move(schema);
		if (field.required) required.push_back(field.name);
	}
	Json out{{"type", "object"}, {"additionalProperties", false}, {"properties", std::move(properties)}};
	if (!required.empty()) out["required"] = std::move(required);
	return out;
}

Json entry(const char* level, const std::string& about, const std::vector<interfaces::Field>& fields) { return {{"level", level}, {"about", about}, {"input", shape_of(fields)}}; }

const char* about_of(custom_frontend::WorkflowVerb verb) {
	switch (verb) {
	case custom_frontend::WorkflowVerb::list: return "ワークフローの一覧";
	case custom_frontend::WorkflowVerb::parts: return "ワークフローの定義に使える部品";
	case custom_frontend::WorkflowVerb::show: return "ワークフロー 1 件の定義";
	case custom_frontend::WorkflowVerb::drafts: return "この画面から出した下書き";
	case custom_frontend::WorkflowVerb::check: return "定義に直す所があるかを見る。何も残さない";
	case custom_frontend::WorkflowVerb::draft: return "定義の下書きを出す。人が採用するまで何も動かない";
	}
	return "";
}

} // namespace

Json operations_document() {
	Json operations = Json::object();
	for (const auto& operation : interfaces::catalog()) operations[operation.name()] = entry(interfaces::level_name(operation.level), operation.summary, operation.fields());
	for (const auto& operation : custom_frontend::front_operations()) {
		if (operation.workflow) operations[operation.name] = entry(operation.writes ? "write" : "read", about_of(*operation.workflow) + std::string("。個人の画面だけで使える"), operation.fields);
	}
	return {{"format", "ludiars-ui/1"}, {"kind", "operations"}, {"name", "concordia"}, {"contract", custom_frontend::kContract}, {"operations", std::move(operations)}};
}

std::string operations_text() { return lapilli::json::stringify(operations_document(), 1) + "\n"; }

} // namespace concordia::declarative_ui
