// Domain: federation
#include "federation/task_json.hpp"

#include <lapilli/text.hpp>

namespace concordia::federation {

namespace {

using lapilli::Json;

Json strings(const std::vector<std::string>& values) {
	Json out = Json::array();
	for (const auto& v : values) out.push_back(v);
	return out;
}

template <class T>
Json optional_json(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

} // namespace

Json task_view_json(const TaskView& view) {
	Json verdict = nullptr;
	if (view.verdict) verdict = Json{{"verdict", view.verdict->verdict}, {"reason", view.verdict->reason}};
	Json result = nullptr;
	if (view.result) {
		Json usage = nullptr;
		if (view.result->usage) usage = Json{{"inputTokens", view.result->usage->input_tokens}, {"outputTokens", view.result->usage->output_tokens}};
		result = Json{{"outcome", view.result->outcome}, {"summary", view.result->summary}, {"resultUrl", optional_json(view.result->result_url)},
			{"usage", usage}};
	}
	Json out{
		{"taskId", view.task_id},
		{"state", name_of(view.state)},
		{"stage", name_of(view.stage)},
		{"project", view.project},
		{"provider", view.provider},
		{"dataClass", name_of(view.data_class)},
		{"untrustedInput", view.untrusted_input},
		{"runnerId", optional_json(view.runner_id)},
		{"leaseExpiresAt", optional_json(view.lease_expires_at)},
		{"attempts", view.attempts},
		{"createdAt", view.created_at},
		{"verdict", verdict},
		{"result", result},
		{"resultUnknown", view.result_unknown},
		{"declinedBy", strings(view.declined_by)},
	};
	//人の返事の文と名前は出さない
	if (view.approval) out["approval"] = Json{{"cardId", view.approval->card_id}, {"scope", name_of(view.approval->scope)}};
	return out;
}

Json runner_view_json(const RunnerView& view) {
	Json contracts = Json::array();
	for (const auto c : view.contracts) contracts.push_back(name_of(c));
	return Json{
		{"runnerId", view.runner_id},
		{"kind", name_of(view.kind)},
		{"declaredKind", name_of(view.declared_kind)},
		{"connected", view.connected},
		{"active", view.active},
		{"capacity", view.capacity},
		{"providers", strings(view.providers)},
		{"projects", strings(view.projects)},
		{"contracts", contracts},
		{"dataClassMax", name_of(view.data_class_max)},
	};
}

Json pending_reasons_json(const std::vector<PendingReason>& reasons) {
	Json out = Json::array();
	for (const auto& r : reasons) out.push_back(Json{{"runnerId", r.runner_id}, {"reason", r.reason}});
	return out;
}

SubmitParse parse_submit_task(std::string_view body) {
	SubmitParse out;
	Json form = Json::array();
	Json fields = Json::object();
	const auto fail = [&](const std::string& field, const std::string& message) {
		if (!fields.contains(field)) fields[field] = Json::array();
		fields[field].push_back(message);
	};
	const auto parsed = lapilli::json::try_parse(body);
	if (!parsed || !parsed->is_object()) {
		form.push_back("Expected object");
		out.detail = Json{{"formErrors", form}, {"fieldErrors", fields}};
		return out;
	}
	const Json& obj = *parsed;
	std::vector<std::string> unknown;
	for (auto it = obj.begin(); it != obj.end(); ++it) {
		const auto& key = it.key();
		if (key != "project" && key != "provider" && key != "data_class" && key != "untrusted_input" && key != "brief" && key != "stage" && key != "approval") {
			unknown.push_back(key);
		}
	}
	if (!unknown.empty()) {
		std::string list;
		for (const auto& k : unknown) list += (list.empty() ? "'" : ", '") + k + "'";
		form.push_back("Unrecognized key(s) in object: " + list);
	}
	const auto text = [&](const char* field, std::size_t max) -> std::optional<std::string> {
		if (!obj.contains(field)) return fail(field, "Required"), std::nullopt;
		if (!obj[field].is_string()) return fail(field, "Expected string"), std::nullopt;
		std::string value = lapilli::text::js_trim(obj[field].get<std::string>());
		const auto length = lapilli::text::js_length(value);
		if (length < 1) return fail(field, "String must contain at least 1 character(s)"), std::nullopt;
		if (length > max) return fail(field, "String must contain at most " + std::to_string(max) + " character(s)"), std::nullopt;
		return value;
	};
	SubmitTaskInput input;
	auto project = text("project", 100);
	auto provider = text("provider", 100);
	std::optional<TaskDataClass> data_class;
	if (!obj.contains("data_class")) fail("data_class", "Required");
	else if (!obj["data_class"].is_string() || !(data_class = parse_data_class(obj["data_class"].get<std::string>()))) {
		fail("data_class", "Invalid enum value. Expected 'public' | 'internal' | 'confidential' | 'customer-data' | 'personal-data'");
	}
	std::optional<bool> untrusted;
	if (!obj.contains("untrusted_input")) fail("untrusted_input", "Required");
	else if (!obj["untrusted_input"].is_boolean()) fail("untrusted_input", "Expected boolean");
	else untrusted = obj["untrusted_input"].get<bool>();
	auto brief = text("brief", kBriefMaxChars);
	std::optional<TaskStage> stage = TaskStage::Review;
	if (obj.contains("stage")) {
		if (!obj["stage"].is_string() || !(stage = parse_stage(obj["stage"].get<std::string>()))) {
			fail("stage", "Invalid enum value. Expected 'review' | 'work'");
		}
	}
	std::optional<std::string> approval;
	if (obj.contains("approval")) {
		approval = text("approval", kApprovalAnswerMax);
		if (data_class && *data_class != TaskDataClass::PersonalData) fail("approval", "only for data_class 'personal-data'");
	}
	out.detail = Json{{"formErrors", form}, {"fieldErrors", fields}};
	if (!form.empty() || !fields.empty() || !project || !provider || !data_class || !untrusted || !brief || !stage) return out;
	input.project = std::move(*project);
	input.provider = std::move(*provider);
	input.data_class = *data_class;
	input.untrusted_input = *untrusted;
	input.brief = std::move(*brief);
	input.stage = *stage;
	out.input = std::move(input);
	out.approval = std::move(approval);
	return out;
}

} // namespace concordia::federation
