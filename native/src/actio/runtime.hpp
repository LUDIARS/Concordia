// Domain: taskflow
// Actio の口の組み立て (TS 版 src/bootstrap/core.ts の ActioTransport・cachedActioProjects・createActioBindingReader の配線)。
//   - 紐付けは起動時に 1 回だけ読む (CONCORDIA_ACTIO_TASK_BINDINGS か EXCUBITOR_SERVICE_CONFIG_JSON の actioTaskBindings)。
//     形が違えば起動を止める (main が終了コード 2 にする)
//   - トークンは要求のたびに env から読む (値は持たない・ログに出さない)
//   - Actio の登録 (GET /api/projects/cc) は 30 秒だけ覚える。Cc の登録 (project_codes) は要求のたびに読む
#pragma once
#include "actio/binding.hpp"
#include "actio/task_client.hpp"
#include "actio/transport.hpp"
#include "excubitor/client.hpp"

#include <functional>
#include <memory>

namespace concordia::actio {

struct RuntimeOptions {
	RawEnv env;	//生の env (空文字も「ある」)
	const excubitor::ExcubitorClient* excubitor = nullptr;
	std::function<std::vector<RepositoryProject>()> repositories;	//空なら登録なし
	Fetch fetch;	//空なら lapilli::http::fetch
	std::function<void(const std::string&)> log;
	std::function<void(const std::string&)> warn;
};

class Runtime {
public:
	//紐付けの設定が壊れていれば ActioError
	explicit Runtime(RuntimeOptions options);

	Transport& transport() { return *transport_; }
	const BindingReader& bindings() const { return *bindings_; }
	//Transport::request を呼ぶ口 (Gen5 の口・WorkflowClient に渡す)
	ActioRequest request();
	//紐付けの読み手を呼ぶ口
	std::function<std::vector<Binding>(const std::optional<BindingScope>&)> binding_reader() const;

private:
	RuntimeOptions options_;
	std::unique_ptr<Transport> transport_;
	std::unique_ptr<CachedProjects> projects_;
	std::unique_ptr<BindingReader> bindings_;
};

} // namespace concordia::actio
