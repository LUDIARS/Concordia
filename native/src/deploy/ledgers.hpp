// Domain: service-deployed-notify
// 配備とリリースの知らせの台帳 (P7g)。TS 版の次の写し:
//   - src/deploy/service-deployed-runtime.ts の SqliteDeploymentLedger (service_deployment_ledger、移行 101。同じ版は 1 回だけ)
//   - src/deploy/release-published-runtime.ts の SqliteReleaseNoticeLedger (release_notice_ledger、移行 104)
//   - src/deploy/package-updates-runtime.ts の SqlitePackageUpdateLedger (package_update_ledger、移行 140。失敗した添字は外す)
//   - src/deploy/project-created-runtime.ts の SqliteProjectNoticeLedger (project_notice_ledger、移行 105)
// 表は TS 版と同じ DDL で、同じ DB のファイルを別の接続で使う。無ければ作り、あれば列を確かめる (足りなければ DeployLedgerSchemaError。
// 計画の決定 10 と同じ)。received_at はミリ秒 (TS 版の Date.now())。接続 1 本を mutex で守る。
#pragma once
#include "deploy/notices.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

namespace concordia::deploy {

class DeployLedgerSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_deploy_ledger_schema(lapilli::sqlite::Database& db);

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: now_ms は鍵の中で呼ぶので、そこから呼び返さない
class DeployLedgers {
public:
	//ensure_deploy_ledger_schema を済ませた接続を渡す
	DeployLedgers(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms);

	//(code, current_hash) を初めて受けたときだけ true
	bool claim_deployment(const std::string& code, const std::string& current_hash);
	//そのサービスで最後に受けた版 (Cc 自身の配備の知らせで使う)
	std::optional<std::string> latest_deployment_hash(const std::string& code);
	//(repository, tag) を初めて受けたときだけ true
	bool claim_release(const std::string& repository, const std::string& tag);
	//(run_id, index) を初めて受けたときだけ true
	bool claim_package_update(const std::string& run_id, std::size_t index);
	void release_package_update(const std::string& run_id, std::size_t index);
	//登録のときに「未通知」として控える。既に控えてあれば false
	bool arm_project_notice(const ProjectCreatedEvent& event);
	//未通知の控えを 1 つだけ確定させる。無い・他が先に取っていれば nullopt
	std::optional<ProjectCreatedEvent> claim_project_notice(const std::string& repository);

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::function<std::int64_t()> now_ms_;
};

} // namespace concordia::deploy
