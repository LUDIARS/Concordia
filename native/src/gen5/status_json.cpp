// Domain: gen5-flow
#include "gen5/status_json.hpp"

namespace concordia::gen5 {

using lapilli::Json;

namespace {

template <class T>
Json nullable(const std::optional<T>& value) {
	return value ? Json(*value) : Json(nullptr);
}

Json error_json(const std::optional<SourceError>& error) {
	if (!error) return nullptr;
	Json j = Json::object();
	j["code"] = source_error_code_name(error->code);
	j["message"] = error->message;
	return j;
}

} // namespace

Json signal_json(const Signal& s) {
	Json j = Json::object();
	j["seq"] = nullable(s.seq);
	j["source"] = s.source;
	j["kind"] = s.kind;
	j["summary"] = s.summary;
	j["observed_at"] = s.observed_at;
	j["received_at"] = s.received_at;
	return j;
}

Json project_status_json(const ProjectStatus& status) {
	Json j = Json::object();
	j["project_code"] = status.project_code;
	j["generated_at"] = status.generated_at;
	j["current_step"] = nullable(status.current_step);
	if (status.cycle) {
		Json cycle = Json::object();
		cycle["number"] = status.cycle->number;
		cycle["started_at"] = status.cycle->started_at;
		j["cycle"] = std::move(cycle);
	} else {
		j["cycle"] = nullptr;
	}
	j["signals_error"] = error_json(status.signals_error);
	Json steps = Json::array();
	for (const auto& step : status.steps) {
		Json s = Json::object();
		s["id"] = step.id;
		s["name"] = step.name;
		s["owner"] = step.owner;
		s["signals"] = step.signals;
		s["last_event"] = step.last_event ? signal_json(*step.last_event) : Json(nullptr);
		s["state"] = step_state_name(step.state);
		s["stalled_after_minutes"] = step.stalled_after_minutes;
		steps.push_back(std::move(s));
	}
	j["steps"] = std::move(steps);
	Json items = Json::array();
	for (const auto& service : status.service_items) {
		Json s = Json::object();
		s["code"] = service.code;
		s["name"] = nullable(service.name);
		s["state"] = service_state_name(service.state);
		s["gen5_steps"] = service.gen5_steps;
		items.push_back(std::move(s));
	}
	Json services = Json::object();
	services["items"] = std::move(items);
	services["error"] = error_json(status.services_error);
	j["services"] = std::move(services);
	Json tasks = Json::array();
	for (const auto& task : status.actio.tasks) {
		Json t = Json::object();
		t["id"] = task.id;
		t["title"] = task.title;
		t["status"] = task.status;
		t["executor_type"] = nullable(task.executor_type);
		t["sprint_id"] = nullable(task.sprint_id);
		t["updated_at"] = nullable(task.updated_at);
		tasks.push_back(std::move(t));
	}
	Json actio = Json::object();
	actio["tasks"] = std::move(tasks);
	actio["truncated"] = status.actio.truncated;
	actio["error"] = error_json(status.actio_error);
	j["actio"] = std::move(actio);
	return j;
}

} // namespace concordia::gen5
