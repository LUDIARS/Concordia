// Domain: runtime-orchestration
// 各自の Nexus から受けて見せる機能 (計画の決定 71) の組み立て。表・旗・保存期間の掃除を持ち、画面の口につなぐ。
//   CONCORDIA_NEXUS_HOOK_LOG  フックの記録
//   CONCORDIA_NEXUS_WORK      作業の一覧
//   CONCORDIA_NEXUS_PROPOSALS 辞書の更新の提案 (組織モードだけ)
// 表は DB があれば作り、読む口と掃除は旗が切でも動く (切にした後も、残った記録は期限どおりに消える)。
// Thread-safety: 作る・connect・start・stop は起動と停止の糸から。つないだ口はどの糸からも呼べる (store が守る)。
#pragma once
#include "app/proposal_dictionary.hpp"
#include "config/env.hpp"
#include "http/routes.hpp"
#include "nexus/hook_log.hpp"
#include "nexus/proposal_review.hpp"
#include "nexus/work.hpp"
#include "shared/periodic.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

//保存期間の日数 (1 から 3650)。無ければ fallback。数でなければ std::invalid_argument
std::int64_t read_days(const config::Env& env, const char* name, std::int64_t fallback);

struct NexusInboundOptions {
	bool hook_log = false;
	std::int64_t hook_log_days = nexus::kDefaultHookLogDays;	//CONCORDIA_NEXUS_HOOK_LOG_RETENTION_DAYS
	bool work = false;
	std::int64_t work_days = nexus::kDefaultWorkDays;	//CONCORDIA_NEXUS_WORK_RETENTION_DAYS
	bool work_org_details = false;	//CONCORDIA_NEXUS_WORK_ORG_DETAILS=1 で、組織全体にも題と拠点の名前を出す
	bool proposals = false;
	std::int64_t proposal_days = nexus::kDefaultProposalDays;	//CONCORDIA_NEXUS_PROPOSALS_RETENTION_DAYS (決まった提案だけ)
};
//旗か日数の値が誤りなら std::invalid_argument
NexusInboundOptions read_nexus_inbound_options(const config::Env& env);

class NexusInbound {
public:
	using OpenDb = std::function<lapilli::sqlite::Database()>;
	using Log = std::function<void(const std::string&)>;

	//open が空なら DB は無い。旗が立っているのに DB が無ければ std::runtime_error
	NexusInbound(NexusInboundOptions options, OpenDb open, Log log);
	~NexusInbound() { stop(); }

	//deps.nexus (拠点の登録簿・持ち主・時刻)・deps.monitor.sites・deps.federation_sites・deps.dictionary・deps.sharing を組み終えた後に 1 度だけ呼ぶ。
	//提案の旗が立っているのに組織の辞書が無ければ std::runtime_error
	void connect(http::RouteDeps& deps);
	void start();
	void stop();

private:
	void connect_proposals(http::RouteDeps& deps);
	void sweep();

	NexusInboundOptions options_;
	OpenDb open_;
	Log log_;
	std::unique_ptr<nexus::HookLogStore> hook_log_;
	std::unique_ptr<nexus::WorkStore> work_;
	//提案は組織モードのときだけ (辞書が無ければ作らない)
	std::unique_ptr<org::Store> memories_;
	std::unique_ptr<ProposalDictionary> dictionary_;
	std::unique_ptr<nexus::ProposalStore> proposals_;
	std::unique_ptr<nexus::ProposalReview> review_;
	std::unique_ptr<shared::Periodic> sweeper_;
};

} // namespace concordia::app
