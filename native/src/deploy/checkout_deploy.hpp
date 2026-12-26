// Domain: checkout-published-deploy
// checkout が前に進んだリポのビルドと Excubitor 経由の再起動 (P7g)。TS 版の次の写し:
//   - src/deploy/watch.ts (Revisor の checkout_published の知らせを拾い、同じ前進 (repo@sha か repo@pr-<n>) は 10 分のあいだ 1 回だけ)
//   - src/deploy/deploy-service.ts (claim → build → restart。サービスごとに 1 本ずつ。失敗しても checkout の前進とマージは巻き戻さない)
//   - src/deploy/outcome.ts (結果と 1 行の文)
//   - src/deploy/record.ts (記録の決まり。サービスの無いリポ・リポ不明はログだけ、それ以外は人の見る面へ 1 行)
// TS 版は Revisor の知らせをセッションへの inject から購読した。C++ 版は Revisor 専用の受け口 (POST /v1/revisor/notices、
// 計画の決定 41 の C4) に届いた本文をここへ渡す。知らせからリポが読めないときに TS 版はセッションの repo_path で補ったが、
// C++ 版はセッションを持たないので補わない (no_repository)。
// 再起動は Excubitor 経由だけ。対象はプロジェクト本体のクローン (<root>/<Repo>) だけで、worktree からは build も起動もしない。
// 実行中は試験の占有 (service_test_claims) を concordia:checkout-deploy の名前で取り、終われば外す。
#pragma once
#include "checkouts/claims.hpp"
#include "excubitor/service_work.hpp"
#include "release/clones.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::deploy {

//claim の名義 (人のセッションではないので、由来の分かる固定の名前)
inline constexpr const char* kDeployClaimSessionId = "concordia:checkout-deploy";
//同じ前進の知らせを無視する窓
inline constexpr std::int64_t kCheckoutDedupeWindowMs = 10 * 60000;

// ---- 結果 ----

struct DeployOutcome {
	std::string kind;	//skipped | deployed | failed | stopped (Concordia が止まるので途中で抜けた。次の起動で続ける。記録しない)
	std::string reason;	//skipped: no_repository | no_service | no_main_clone | claim_conflict
	std::string stage;	//failed: build | restart
	std::optional<std::string> repository;
	std::optional<std::string> service_code;
	bool built = false;	//deployed: build を実際に走らせたか
	std::string detail;	//failed: 理由
};
//TS 版の DeployOutcome と同じ形の JSON
lapilli::Json deploy_outcome_json(const DeployOutcome& outcome);
//TS 版 describeDeployOutcome
std::string describe_deploy_outcome(const DeployOutcome& outcome);
//人の見る面へ出さない (ログだけで足りる) 結果か (no_service・no_repository の見送り)
bool is_quiet_outcome(const DeployOutcome& outcome);

// ---- 実行 ----

//Excubitor の再起動の答え (TS 版 ControlResult のうち使う分)
struct RestartResult {
	bool ok = false;
	std::optional<std::string> stderr_text;
	//exit_code (数か null。無ければ nullopt)
	std::optional<lapilli::Json> exit_code;
};

struct CheckoutDeployDeps {
	//リポ名 → Excubitor のサービスコード。起動を伴わないリポは nullopt (throw も nullopt 扱い)
	std::function<std::optional<std::string>(const std::string& repo_name)> resolve_service_code;
	std::function<std::vector<std::string>()> workspace_roots;
	//Excubitor の restart (届かない・2xx 以外は throw)
	std::function<RestartResult(const std::string& code)> restart;
	//途中で Concordia が再起動しても続けられる仕事の口。あれば、再起動はこれで頼み、restart は使わない
	excubitor::ServiceWork* work = nullptr;
	checkouts::ClaimsRepository* claims = nullptr;
	std::function<release::BuildResult(const std::string& repo_path)> build;
	std::function<std::int64_t()> now_ms;
};

struct CheckoutDeployInput {
	//owner/repo でも repo でもよい
	std::optional<std::string> repository;
	std::optional<std::string> sha;
};

//deploy を 1 回試みる。実行しなかったときも理由の分かる結果を返し、例外は投げない (TS 版 deployAfterCheckoutPublish)
//Thread-safety: thread-safe (同じサービスの deploy は 1 本ずつ。CheckoutDeployDeps の関数は同時に呼ばれる)。再入: サービスの鍵の中で deps を呼ぶので、deps から deploy を呼ばない
class CheckoutDeployer {
public:
	explicit CheckoutDeployer(CheckoutDeployDeps deps);
	DeployOutcome deploy(const CheckoutDeployInput& input);

	//前の回が残した仕事の続き (自分の再起動で終わる配備も、ここで結果が分かる)。配備の仕事でなければ nullopt
	struct Resumed {
		CheckoutDeployInput input;
		DeployOutcome outcome;
	};
	std::optional<Resumed> resume(const excubitor::Work& work);

private:
	DeployOutcome restart(const std::string& work, const std::string& repo_name, const std::string& service_code, bool built);
	DeployOutcome run(const std::string& repository, const std::string& repo_name, const std::string& service_code, const std::string& main_clone, const std::optional<std::string>& sha);
	std::shared_ptr<std::mutex> lock_for(const std::string& service_code);

	CheckoutDeployDeps deps_;
	std::mutex locks_mutex_;
	std::map<std::string, std::shared_ptr<std::mutex>> locks_;
};

//claim の note (TS 版 claimNote)
std::string deploy_claim_note(const std::string& repo_name, const std::optional<std::string>& sha);

// ---- 知らせの受け取り ----

//知らせの本文から deploy の入力を作る。checkout の前進でない・10 分以内に同じ前進を受けていれば nullopt (TS 版 watch.ts の onNotice)
//Thread-safety: thread-safe (seen_ は mutex_ の中)。再入: 呼び返しは無い (now_ms は鍵の外で呼ぶ)
class CheckoutNoticeWatch {
public:
	explicit CheckoutNoticeWatch(std::function<std::int64_t()> now_ms);
	std::optional<CheckoutDeployInput> accept(const std::string& text);

private:
	std::function<std::int64_t()> now_ms_;
	std::mutex mutex_;
	std::map<std::string, std::int64_t> seen_;
};

} // namespace concordia::deploy
