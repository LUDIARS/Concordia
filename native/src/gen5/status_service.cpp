// Domain: gen5-flow
#include "gen5/status_service.hpp"

#include <future>

namespace concordia::gen5 {

const char* source_error_code_name(SourceErrorCode code) {
	switch (code) {
	case SourceErrorCode::SignalsUnavailable: return "signals_unavailable";
	case SourceErrorCode::ExcubitorUnavailable: return "excubitor_unavailable";
	case SourceErrorCode::ActioBindingMissing: return "actio_binding_missing";
	case SourceErrorCode::ActioBindingAmbiguous: return "actio_binding_ambiguous";
	case SourceErrorCode::ActioUnavailable: return "actio_unavailable";
	}
	return "signals_unavailable";
}

const char* source_error_fallback_message(SourceErrorCode code) {
	switch (code) {
	case SourceErrorCode::SignalsUnavailable: return "変更列か再試遊の受付台帳を読めませんでした";
	case SourceErrorCode::ExcubitorUnavailable: return "Excubitor からサービスの一覧を読めませんでした";
	case SourceErrorCode::ActioBindingMissing: return "このプロジェクトの Actio の紐付けがありません";
	case SourceErrorCode::ActioBindingAmbiguous: return "このプロジェクトの Actio の紐付けが 1 つに決まりません";
	case SourceErrorCode::ActioUnavailable: return "Actio からタスクを読めませんでした";
	}
	return "";
}

SourceError to_source_error(std::exception_ptr error, SourceErrorCode fallback) {
	try {
		if (error) std::rethrow_exception(error);
	} catch (const SourceFailure& failure) {
		return {failure.code(), failure.what()};
	} catch (...) {
	}
	return {fallback, source_error_fallback_message(fallback)};
}

StatusService::StatusService(StatusDeps deps) : deps_(std::move(deps)) {}

std::optional<ProjectStatus> StatusService::project_status(const std::string& raw_code) const {
	const std::vector<ProjectCodeCandidate> registered = deps_.projects->list();
	const auto code = resolve_gen5_project_code(raw_code, registered);
	if (!code) return std::nullopt;
	std::string project_name;
	for (const auto& row : registered) {
		if (row.code == *code) {
			project_name = row.project;
			break;
		}
	}

	//3 つの源を並行に読む。どれかの失敗が他を止めない
	auto signals = std::async(std::launch::async, [&] { return deps_.signals->signals(*code, registered); });
	auto services = std::async(std::launch::async, [&] { return deps_.services->services(); });
	auto actio = std::async(std::launch::async, [&] { return deps_.actio->open_tasks(*code, project_name); });

	auto failed = [&](const char* source, std::exception_ptr reason, SourceErrorCode fallback) {
		SourceError error = to_source_error(reason, fallback);
		if (deps_.warn) deps_.warn(source, error.code);
		return error;
	};

	std::optional<std::vector<Signal>> signal_list;
	std::optional<SourceError> signals_error;
	try {
		signal_list = signals.get();
	} catch (...) {
		signals_error = failed("signals", std::current_exception(), SourceErrorCode::SignalsUnavailable);
	}
	std::optional<std::vector<ExcubitorService>> service_list;
	std::optional<SourceError> services_error;
	try {
		service_list = services.get();
	} catch (...) {
		services_error = failed("services", std::current_exception(), SourceErrorCode::ExcubitorUnavailable);
	}
	std::optional<ActioTasks> actio_tasks;
	std::optional<SourceError> actio_error;
	try {
		actio_tasks = actio.get();
	} catch (...) {
		actio_error = failed("actio", std::current_exception(), SourceErrorCode::ActioUnavailable);
	}

	const std::int64_t now = deps_.now();
	const StepsJudgment judgment = signal_list ? judge_steps(steps(), *signal_list, now) : unknown_steps(steps());

	ProjectStatus out;
	out.project_code = *code;
	out.generated_at = now;
	out.current_step = judgment.current_step;
	if (signal_list) out.cycle = judge_cycle(*signal_list);
	out.signals_error = std::move(signals_error);
	out.steps = judgment.steps;
	if (service_list) out.service_items = project_gen5_services(gen5::services(), *service_list);
	out.services_error = std::move(services_error);
	if (actio_tasks) out.actio = std::move(*actio_tasks);
	out.actio_error = std::move(actio_error);
	return out;
}

} // namespace concordia::gen5
