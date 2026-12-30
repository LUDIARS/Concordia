// Domain: gen5-flow
// Gen5 の流れの状態を読む use case (spec/feature/gen5-flow-status.md 契約 C1)。
// TS 版 src/gen5-flow/application/project-status.ts と ports.ts の写し。
// 3 つの源 (変更列と受付台帳・Excubitor・Actio) を並行して独立に読み、失敗した源だけ error に理由を入れる。
// 失敗を空の成功に変えない (CC-INV-04)。読むだけで、どの状態も書き換えない。
#pragma once
#include "gen5/status.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::gen5 {

enum class SourceErrorCode { SignalsUnavailable, ExcubitorUnavailable, ActioBindingMissing, ActioBindingAmbiguous, ActioUnavailable };
const char* source_error_code_name(SourceErrorCode code);
//外へ出してよい固定の説明
const char* source_error_fallback_message(SourceErrorCode code);

struct SourceError {
	SourceErrorCode code = SourceErrorCode::SignalsUnavailable;
	std::string message;
};

//理由の種類と、外へ出してよい短い説明を持つ失敗。これ以外の例外は既定の code と固定文に写す
class SourceFailure : public std::runtime_error {
public:
	SourceFailure(SourceErrorCode code, const std::string& message) : std::runtime_error(message), code_(code) {}
	SourceErrorCode code() const noexcept { return code_; }

private:
	SourceErrorCode code_;
};

//例外 → 外へ出してよい理由 (SourceFailure 以外の文言は出さない)
SourceError to_source_error(std::exception_ptr error, SourceErrorCode fallback);

//登録プロジェクト (Cc の project-code registry)
class ProjectRegistry {
public:
	virtual ~ProjectRegistry() = default;
	virtual std::vector<ProjectCodeCandidate> list() const = 0;
};

//変更列と受付台帳から、このプロジェクトのシグナルを読む。読めなければ throw
class SignalSource {
public:
	virtual ~SignalSource() = default;
	virtual std::vector<Signal> signals(const std::string& project_code, const std::vector<ProjectCodeCandidate>& registered) const = 0;
};

class ServiceSource {
public:
	virtual ~ServiceSource() = default;
	virtual std::vector<ExcubitorService> services() const = 0;
};

struct ActioTask {
	std::string id;
	std::string title;
	std::string status;
	std::optional<std::string> executor_type;
	std::optional<std::string> sprint_id;
	std::optional<std::string> updated_at;
};

struct ActioTasks {
	std::vector<ActioTask> tasks;
	bool truncated = false;
};

class ActioTaskSource {
public:
	virtual ~ActioTaskSource() = default;
	//project_name は登録の project (binding の絞り込みに使う)
	virtual ActioTasks open_tasks(const std::string& project_code, const std::string& project_name) const = 0;
};

//読めないと答えるだけの Actio の源 (テスト用)。本物は gen5/actio_tasks.hpp の ActioGen5Tasks (計画の決定 38)
class UnavailableActio final : public ActioTaskSource {
public:
	ActioTasks open_tasks(const std::string&, const std::string&) const override {
		throw SourceFailure(SourceErrorCode::ActioUnavailable, "Actio の読み取りはまだ C++ 版にありません");
	}
};

struct ProjectStatus {
	std::string project_code;
	std::int64_t generated_at = 0;
	std::optional<StepId> current_step;
	std::optional<CycleView> cycle;
	std::optional<SourceError> signals_error;
	std::vector<StepView> steps;
	std::vector<ServiceView> service_items;
	std::optional<SourceError> services_error;
	ActioTasks actio;
	std::optional<SourceError> actio_error;
};

struct StatusDeps {
	const ProjectRegistry* projects = nullptr;
	const SignalSource* signals = nullptr;
	const ServiceSource* services = nullptr;
	const ActioTaskSource* actio = nullptr;
	std::function<std::int64_t()> now;
	//源の失敗を運用ログに残す (理由の code だけ)
	std::function<void(const char* source, SourceErrorCode code)> warn;
};

class StatusService {
public:
	explicit StatusService(StatusDeps deps);
	//未登録のコードは nullopt (HTTP では 404)
	std::optional<ProjectStatus> project_status(const std::string& raw_code) const;

private:
	StatusDeps deps_;
};

} // namespace concordia::gen5
