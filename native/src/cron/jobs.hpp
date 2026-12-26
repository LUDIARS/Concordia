// Domain: parttimer-review-scheduling
// 定時ジョブのうち、C++ 版が動かす 6 つの定義と、渡す材料の組み立て (TS 版 src/scheduler/agent-jobs/*.ts の写し。計画の決定 71)。
// 宛先は外部エージェントだけ。宛先を決めていないジョブは動かない (Cc はセッションを起こさないので、TS 版の委託へは回さない)。
// 残りの 6 つ (脆弱性対応・Genius の取り込み・Steam の人物・Vultus の目録・請求書・メールの監視の更新) は、セッションが作業する物なので写さない。
// Thread-safety: 純関数だけ。Sources の口は呼んだ糸で動く
#pragma once
#include "cron/policy.hpp"
#include "service_status/snapshot.hpp"

#include <functional>

namespace concordia::cron {

struct Job {
	std::string_view name;
	std::string_view cron;	//日本時間
	std::string_view kind;	//結果の種類 (報告・提案・下書き・要約)
	std::string_view title;
	std::string_view body;
	bool envelope_args = true;	//封筒に call_name と args を入れるか (TS 版の委託へ戻さない 2 つは入れない)
	bool dated = false;	//args に日付を入れるか
	bool proposals = false;	//結果の提案を起動の提案に登録するか
};
const std::vector<Job>& jobs();
const Job* find_job(std::string_view name);
const std::vector<std::string>& known_job_names();	//TS 版の 12 個 (カイゼンの集計で名前を出してよい物)

struct KaizenDay {
	std::string date;
	std::int64_t start = 0;
	std::int64_t end = 0;
};
KaizenDay previous_day(std::int64_t fired_at);

//材料の読み取り。失敗は投げる
struct Sources {
	std::function<service_status::StatusSnapshot()> services;
	std::function<std::vector<Json>()> review_targets;	//{repo, code, head, previousHead, reviewedAt, commits, files}
	std::function<std::vector<Json>()> articles;	//{title, section, universality, lastReviewed, note, url}
	std::function<std::vector<Json>()> dependency_repos;	//{name, code, url, manifests, declarations}
	std::function<std::optional<std::string>(const std::string& job)> last_summary;
	std::function<std::optional<Json>(const std::string& dedupe_key)> mail_sweep;	//nullopt は、同じ回をほかが動かしている
	std::function<Json(const KaizenDay&)> kaizen_facts;
	std::function<std::vector<std::string>()> project_codes;
};
std::vector<Json> select_articles(std::vector<Json> articles, std::int64_t now);
//指令の params。nullopt は今回は出さない
std::optional<Json> build_params(const Job& job, std::int64_t fired_at, const Sources& sources);

//結果の提案を、起動の提案と人の判断のカードに分ける (TS 版 planKaizenApplications)
struct ProposalPlan {
	struct Fix {
		std::size_t index = 0;
		std::string key;
		std::string project;
		std::string title;
		std::string body;
		std::string reason;
	};
	struct Judgment {
		std::size_t index = 0;
		std::string key;
		std::string project;
		std::string summary;
	};
	std::vector<Fix> fixes;
	std::vector<Judgment> judgments;
	std::size_t rejected = 0;
};
//row は指令の行。codes は登録済みのプロジェクト (依存の点検は、渡した材料に入っていた物だけに絞る)
ProposalPlan plan_proposals(const Job& job, const Json& row, const std::vector<std::string>& codes);
struct ProposalPorts {
	std::function<void(const ProposalPlan::Fix& fix)> propose;	//だめなら例外
	std::function<void(const std::string& key, const std::string& project, const std::string& summary)> card;
};
//登録して、管制へ出す文を返す。同じ指令で何度呼んでも、同じ鍵の提案とカードは 1 つだけになる作りの口を渡す
std::string apply_proposals(const Job& job, const Json& row, const std::vector<std::string>& codes, const ProposalPorts& ports);

} // namespace concordia::cron
