// Domain: gen5-flow
// 送り手の口の実装: 登録プロジェクト × CONCORDIA_GEN5_PROJECTS、変更列 (EventLog) の読み書き
// (TS 版 adapters/project-directory.ts と management-ledger.ts の写し)。
#pragma once
#include "gen5/driver_ports.hpp"
#include "management/event_log.hpp"

#include <functional>

namespace concordia::gen5 {

struct RegisteredProject {
	std::string code;
	std::string project;
	std::optional<std::string> repo_path;
	std::optional<std::string> repo_origin;
};

//登録プロジェクトを読む口 (呼ぶたびに今の一覧)
using RegisteredProjectsFn = std::function<std::vector<RegisteredProject>()>;

//project_codes の表から読む (表が無ければ空)
std::vector<RegisteredProject> read_registered_projects(lapilli::sqlite::Database& db);

class RegisteredGen5Projects final : public ProjectDirectory {
public:
	RegisteredGen5Projects(RegisteredProjectsFn registered, ProjectsConfig config);
	std::optional<EnabledProject> by_code(const std::string& raw) const override;
	std::optional<EnabledProject> by_repository(const std::string& repository) const override;

private:
	std::optional<EnabledProject> enabled(const RegisteredProject& row) const;
	RegisteredProjectsFn registered_;
	ProjectsConfig config_;
};

ObservedEvent to_observed_event(const management::ManagementEvent& event);

class EventLogLedger final : public StageLedger {
public:
	explicit EventLogLedger(const management::EventLog& log) : log_(log) {}
	std::optional<std::string> latest_summary(const std::string& project_code, const std::string& kind) const override;
	bool has_event(const std::string& event_key) const override;
	std::optional<ObservedEvent> find_event(const std::string& event_key) const override;

private:
	const management::EventLog& log_;
};

class EventLogWriter final : public EventWriter {
public:
	//積んだ記録は変更列の見張り (DriverRuntime) が拾って送り手に戻す (TS 版は購読で自分の記録も観測する)
	EventLogWriter(management::EventLog& log, std::function<std::int64_t()> now) : log_(log), now_(std::move(now)) {}
	bool record(const EventInput& input) override;

private:
	management::EventLog& log_;
	std::function<std::int64_t()> now_;
};

} // namespace concordia::gen5
