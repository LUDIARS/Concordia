// Domain: gen5-flow
// Gen5 の Actio の口 (TS 版 src/gen5-flow/adapters/actio-tasks.ts・actio-task-writer.ts の写し)。
//   - 状態の読み取り (CC-GEN5-STATUS-05): 終わっていないタスク (open・in_progress・blocked) を 500 件 × 2 ページまで読み、
//     超えた分は読まずに truncated にする
//   - 採用からのタスクの作成 (CC-GEN5-DRIVE-05): source concordia.gen5.v1、sourceRef は呼ぶ側 (採用の記録から決まる)
// 場所と認証は Actio の口 (actio::Transport と紐付けの読み手) に任せる。Actio の project に渡すのは Cc のコードではなく
// 紐付けの projectId。紐付けの選び方は読み書きで同じ (select_actio_binding)。
#pragma once
#include "actio/binding.hpp"
#include "actio/task_client.hpp"
#include "gen5/driver_ports.hpp"
#include "gen5/status_service.hpp"

#include <lapilli/url.hpp>

#include <functional>
#include <optional>
#include <vector>

namespace concordia::gen5 {

inline constexpr const char* kActioOpenStatuses = "open,in_progress,blocked";
inline constexpr int kActioMaxPages = 2;
inline constexpr const char* kGen5ActioSource = "concordia.gen5.v1";

//紐付けの読み手 (actio::BindingReader)。失敗は投げる
using ActioBindings = std::function<std::vector<actio::Binding>(const std::optional<actio::BindingScope>&)>;

//紐付けを 1 つに決める (純関数)。複数あればコードと projectId が一致するものだけ。決まらなければ SourceFailure
actio::Binding select_actio_binding(const std::vector<actio::Binding>& candidates, const std::string& project_code);
//一覧の絞り込み
lapilli::url::QueryList actio_task_query(const actio::Binding& binding);

class ActioGen5Tasks final : public ActioTaskSource {
public:
	ActioGen5Tasks(actio::ActioRequest request, ActioBindings bindings, int max_pages = kActioMaxPages);
	ActioTasks open_tasks(const std::string& project_code, const std::string& project_name) const override;

private:
	actio::ActioRequest request_;
	ActioBindings bindings_;
	int max_pages_;
};

class ActioGen5TaskWriter final : public ActioTaskWriter {
public:
	ActioGen5TaskWriter(actio::ActioRequest request, ActioBindings bindings);
	ActioTaskResult create(const EnabledProject& project, const ActioTaskInput& input) override;

private:
	actio::ActioRequest request_;
	ActioBindings bindings_;
};

} // namespace concordia::gen5
