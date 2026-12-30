// Domain: service-deployed-notify
// 配備とリリースの知らせの台帳 (P7g)。TS 版の次の写し:
//   - src/deploy/service-deployed-runtime.ts の SqliteDeploymentLedger (service_deployment_ledger、移行 101。同じ版は 1 回だけ)
//   - src/deploy/release-published-runtime.ts の SqliteReleaseNoticeLedger (release_notice_ledger、移行 104)
//   - src/deploy/package-updates-runtime.ts の SqlitePackageUpdateLedger (package_update_ledger、移行 140。失敗した添字は外す)
//   - src/deploy/project-created-runtime.ts の SqliteProjectNoticeLedger (project_notice_ledger、移行 105)
// notice_pending・notice_inbox・checkout_deploy_queue は C++ 版で足した表 (届いていない宛先・配り終えていない知らせ・始めていない配備の控え)。service_notice_ledger も同じ (サービスからの知らせ)。
// 残りの表は TS 版と同じ DDL で、同じ DB のファイルを別の接続で使う。無ければ作り、あれば列を確かめる (足りなければ DeployLedgerSchemaError。
// 計画の決定 10 と同じ)。received_at はミリ秒 (TS 版の Date.now())。接続 1 本を mutex で守る。
#pragma once
#include "deploy/notices.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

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
	//上の 2 つの台帳に、まだ届いていない宛先の控え (notice_pending) を合わせた物。この DeployLedgers より長く持たない
	NoticeLedger deployment(const std::string& code, const std::string& current_hash);
	NoticeLedger release(const std::string& repository, const std::string& tag);
	//ほかのサービスからの知らせ (sender は鍵の ID)
	NoticeLedger service(const std::string& sender, const std::string& notice_id);

	//受け付けて、まだ配り終えていない知らせ。再起動しても残る
	struct InboxNotice {
		std::int64_t id = 0;
		std::string kind;
		std::string body;	//受けた要求の本文 (JSON)
		std::int64_t received_at = 0;
		int retries = 0;	//届かなかった宛先へ送り直した回数
	};
	InboxNotice keep_notice(const std::string& kind, const std::string& body);
	void count_notice_retry(std::int64_t id);
	void drop_notice(std::int64_t id);
	//古い順
	std::vector<InboxNotice> kept_notices();

	//checkout の前進で始める配備の待ち。再起動しても残る
	struct CheckoutJob {
		std::int64_t id = 0;
		std::string repository;
		std::optional<std::string> sha;
	};
	//同じリポと sha がまだ始まっていなければ足さない
	void queue_checkout(const std::string& repository, const std::optional<std::string>& sha);
	//いちばん古い待ちに「始めた」と印を付けて返す
	std::optional<CheckoutJob> start_checkout();
	void finish_checkout(std::int64_t id);
	//始めたまま終わっていない物 (途中で Concordia が落ちた)。取り出して消す。やり直さない (自分の再起動で終わる配備を、繰り返さないため)
	std::vector<CheckoutJob> take_interrupted_checkouts();
	//(run_id, index) を初めて受けたときだけ true
	bool claim_package_update(const std::string& run_id, std::size_t index);
	void release_package_update(const std::string& run_id, std::size_t index);
	//登録のときに「未通知」として控える。既に控えてあれば false
	bool arm_project_notice(const ProjectCreatedEvent& event);
	//未通知の控えを 1 つだけ確定させる。無い・他が先に取っていれば nullopt
	std::optional<ProjectCreatedEvent> claim_project_notice(const std::string& repository);

private:
	//mutex_ を持って呼ぶ
	bool claim_deployment_locked(const std::string& code, const std::string& current_hash);
	bool claim_release_locked(const std::string& repository, const std::string& tag);
	NoticeLedger notice(const std::string& kind, const std::string& subject, const std::string& version, std::function<bool()> claim);

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::function<std::int64_t()> now_ms_;
	std::set<std::string> sending_;	//今送っている知らせ (kind・subject・version)。鍵は mutex_
};

} // namespace concordia::deploy
