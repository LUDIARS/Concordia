// Domain: auto-loop
// オートループが見る Actio の作業 (TS 版 src/taskflow/actio-store.ts の listForAutoLoop・read と、src/bootstrap/auto-loop.ts の linkedProjects)。
// 読むだけで、Actio には書かない (TS 版は人の判断を本文に追記していた。C++ 版は表と approval に残す)。
// Thread-safety: thread-safe (WorkflowClient と登録簿が守る)。Actio の応答まで待つので、受付の糸からは呼ばない。
#pragma once
#include "actio/runtime.hpp"
#include "auto_loop/loop.hpp"
#include "projects/registry.hpp"

#include <functional>
#include <string>
#include <vector>

namespace concordia::auto_loop {

class ActioSource {
public:
	//claimed は、ほかの機能が受け持っている作業の参照。割り当て済みとして返す
	ActioSource(actio::ActioRequest request, std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)> bindings, const projects::ProjectCodesRepository* projects,
		std::function<Labels()> claimed, std::function<void(const std::string&)> warn)
		: client_(request, warn), request_(std::move(request)), bindings_(std::move(bindings)), projects_(projects), claimed_(std::move(claimed)) {}

	//登録済みで、本社の Actio とつながっているプロジェクトのコード
	std::vector<std::string> linked_projects();
	std::vector<Candidate> list(const std::string& project);
	TaskDetail read(const std::string& project, const std::string& reference);
	std::vector<Candidate> list_all();
	std::vector<std::string> categories();

private:
	[[nodiscard]] actio::Binding binding(const std::string& project) const;
	actio::WorkflowClient client_;
	actio::ActioRequest request_;
	std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)> bindings_;
	const projects::ProjectCodesRepository* projects_;
	std::function<Labels()> claimed_;
};

} // namespace concordia::auto_loop
