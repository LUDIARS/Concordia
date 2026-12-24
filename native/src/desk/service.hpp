// Domain: request-desk
// 依頼窓口の受付・一覧・人の操作の use case (TS 版 src/desk/service.ts の写し)。
// Web と Discord は同じ submit を呼ぶ (CC-V5-INV-07)。判定は policy、保存は DeskRepository。
// C++ 版の違い (計画の推奨 C3、決定 44):
//   - 受付に requester_trusted (持ち主からの依頼か) を持たせる。台帳へ積むときの untrusted_input の元
//   - retry_launch は台帳への積み直し (spawn_id・delivery を空にして accepted へ戻す)
//   - claim はセッションでなく台帳の貸出の持ち主 (ランナー ID) と照らす
#pragma once
#include "desk/repository.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::desk {

struct SubmitDeskInput {
	std::string request_key;
	std::string requester;
	std::string provider;
	std::string body;
	std::optional<std::string> project;
	bool trusted = false;
};

struct SubmitDeskOutcome {
	enum class Kind { created, existing, conflict, invalid, disabled };
	Kind kind = Kind::invalid;
	std::optional<DeskRequest> request;
	std::string problem;
};
const char* submit_kind_name(SubmitDeskOutcome::Kind kind);

struct DeskServicePorts {
	std::function<std::int64_t()> now;
	std::function<std::string()> id;
	std::function<bool()> is_enabled;
	//登録済みのプロジェクト (project_codes)。空なら登録なし
	std::function<std::vector<DeskProject>()> projects;
	//台帳のタスクの貸出の持ち主 (ランナー ID)。台帳が無い・貸出中でなければ nullopt
	std::function<std::optional<std::string>(const std::string& ledger_task_id)> lease_holder;
};

class DeskService {
public:
	DeskService(DeskRepository& repo, DeskServicePorts ports);

	SubmitDeskOutcome submit(const SubmitDeskInput& input);
	//{code, name} だけ (詳細の projects)
	std::vector<DeskProject> projects() const;
	std::optional<DeskRequest> select_project(const std::string& id, const std::string& code);
	std::optional<DeskRequest> retry_launch(const std::string& id);
	std::optional<DeskRequest> claim(const std::string& id, const std::string& runner_id);
	std::vector<DeskRequest> list(std::int64_t limit = 50);
	std::optional<DeskRequest> get(const std::string& id);
	bool attach_thread(const std::string& id, const std::string& thread_id);
	[[nodiscard]] bool enabled() const { return ports_.is_enabled && ports_.is_enabled(); }
	DeskRepository& repo() { return repo_; }

private:
	std::optional<DeskProject> project(const std::string& code) const;
	DeskRepository& repo_;
	DeskServicePorts ports_;
};

} // namespace concordia::desk
