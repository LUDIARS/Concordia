// Domain: bug-bounty
// 採用したバグ報告の Actio のタスク (TS 版 src/bounty/actio-adapter.ts。計画の決定 64、P9)。
// 同じ報告のタスクは source と sourceRef (報告の ID) で 1 つに決まる。積むチームが 1 つに決まらなければ作らず、理由を返す。
// Thread-safety: thread-safe (渡された口が thread-safe なら)
#pragma once
#include "actio/binding.hpp"
#include "actio/task_client.hpp"
#include "bounty/flow.hpp"

namespace concordia::bounty {

struct ActioPorts {
	std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)> bindings;
	actio::ActioRequest request;
	std::function<std::optional<std::string>(const std::string& code)> repo_path;	//作業領域。無ければ紐付けを決められない
};

ActioTask create_actio_task(const ActioPorts& ports, const Json& report, const std::string& title, const std::string& description);
//タスクの status。紐付けや応答が読めなければ nullopt
std::optional<std::string> actio_task_status(const ActioPorts& ports, const Json& report);

} // namespace concordia::bounty
