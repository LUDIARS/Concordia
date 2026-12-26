// Domain: bug-bounty
// 受付より後の流れ: 仕分け・修正・再審・反映の確認 (TS 版 src/bounty/{triage,fix,judgement,close}-service.ts。計画の決定 64、P9)。
// TS 版は Cc がセッションを起こしたが、C++ 版は連合のタスク台帳へ積み、ランナーの結果を読む (決定 44・63 と同じ)。
//   仕分け: ランナーの要約の JSON を検査して採否を決める。3 回失敗したら権限者へ回す
//   修正:   採用した報告の Actio のタスクを作り、規模と上限が合えば 1 回だけ hotfix を積む。PR は結果の URL から読む
//   反映:   配備の知らせに修正の PR が載ったとき、または権限者が根拠を書いたときだけ閉じる
// 起動の前に台帳へ走行 ID を予約するので、同じ報告を二重に積まない。
// Thread-safety: thread-safe (状態は台帳にだけ持ち、遷移は「今の状態のときだけ」)。tick は 1 本の糸から呼ぶ
#pragma once
#include "bounty/intake_service.hpp"
#include "bounty/texts.hpp"

namespace concordia::bounty {

//ランナーの走行の今
struct Run {
	enum class State { waiting, done, failed };
	State state = State::waiting;
	std::string runner_id;	//受け取ったランナー (終わった物は空のことがある)
	std::string summary;
	std::string result_url;
};

struct ActioTask {
	std::string reference;	//actio:<id>
	std::string error;	//作れなかった理由の code (actio_unavailable・no_binding・team_ambiguous・assignee_unresolved・rejected)
	std::string detail;
};

struct FlowPorts {
	//走行 run_id としてタスク台帳へ積む。積めなければ投げる
	std::function<void(const std::string& run_id, const std::string& project, const std::string& brief)> launch;
	std::function<std::optional<Run>(const std::string& run_id)> run;

	std::function<bool(const std::string& code)> is_registered;
	std::function<std::optional<std::string>(const std::string& code)> revisor_workflow;
	std::function<std::int64_t()> hotfix_daily_limit;

	std::function<ActioTask(const Json& report, const std::string& title, const std::string& description)> create_task;
	std::function<std::optional<std::string>(const Json& report)> task_status;	//Actio のタスクの status。読めなければ nullopt
	std::function<std::optional<std::string>(const Json& report)> pull_request_of_task;	//Actio のタスクに取り組む走行の PR の番号

	std::function<bool(const Json& report, const std::string& message)> reply;	//受付口へ返す。投げない
	std::function<void(const std::string& message)> notify_authority;	//投げない
	std::function<void(const std::string& message)> log;
};

class FixService {
public:
	FixService(Store& store, const FlowPorts& ports) : store_(store), ports_(ports) {}
	void on_accepted(const std::string& report_id);
	//Actio のタスクを作り直す。作れたら true
	bool retry_task(const std::string& report_id);
	void tick();

private:
	bool ensure_task(const std::string& report_id);
	void maybe_hotfix(const std::string& report_id);
	void reconcile_hotfix(const Json& report);
	void record_pull_request(const Json& report, const std::string& number);
	void return_to_pending(const Json& report, const std::string& reason);
	Store& store_;
	const FlowPorts& ports_;
};

class TriageService {
public:
	TriageService(Store& store, const FlowPorts& ports, FixService& fix) : store_(store), ports_(ports), fix_(fix) {}
	void tick();
	//検査を通れば採否を書いて報告者へ返す。新しい状態。断りは BountyError
	std::string accept_result(const std::string& report_id, const std::string& runner_id, const Json& raw);

private:
	void advance(const Json& report, int& launched);
	bool reconcile(const Json& report);	//走行が片付いたら true
	bool launch(const Json& report);
	void escalate(const Json& report, const std::string& detail = "");
	Store& store_;
	const FlowPorts& ports_;
	FixService& fix_;
};

//権限者が変える欄。無い欄はそのまま
struct JudgementChange {
	std::optional<std::string> verdict;
	std::optional<Json> severity;	//null も書ける
	std::optional<bool> self_inflicted;
	std::optional<std::string> duplicate_of;
	std::string reason;
};

//断りは BountyError
class JudgementService {
public:
	JudgementService(Store& store, const FlowPorts& ports, FixService& fix) : store_(store), ports_(ports), fix_(fix) {}
	//再審の申し出。報告者本人が 1 回だけ。reporter は人の報告者の鍵、session_id はセッション
	void appeal(const std::string& report_id, const std::optional<std::string>& session_id, const PersonKey& person, const std::string& reason);
	void decide_appeal(const std::string& report_id, const std::string& authority, bool uphold, const std::optional<JudgementChange>& change, const std::string& reason);
	void change(const std::string& report_id, const std::string& authority, const JudgementChange& change);

private:
	Store& store_;
	const FlowPorts& ports_;
	FixService& fix_;
};

class CloseService {
public:
	CloseService(Store& store, const FlowPorts& ports) : store_(store), ports_(ports) {}
	//配備に含まれた PR で直った報告を閉じる
	std::vector<ResolvedReport> on_deployed(const std::string& project, const std::string& code, const std::string& hash, const std::vector<std::string>& pull_requests);
	//根拠を書いて閉じる。断りは BountyError
	void close(const std::string& report_id, const std::string& actor, const std::string& evidence);
	void tick();	//Actio のタスクが済んだ報告を権限者へ 1 回だけ知らせる (自動では閉じない)

private:
	std::optional<Json> finish(const Json& report, Json patch, const HistoryEntry& entry);
	Store& store_;
	const FlowPorts& ports_;
};

//受付から反映までの一式。HTTP の口・Discord・周期の仕事が同じ物を使う
class Bounty {
public:
	Bounty(lapilli::sqlite::Database db, org::Clock clock, IntakePorts intake_ports, FlowPorts flow_ports);
	Bounty(const Bounty&) = delete;
	Bounty& operator=(const Bounty&) = delete;
	//仕分け・修正・反映の順に 1 回だけ進める。1 つの失敗は記録して次へ
	void tick();

private:
	FlowPorts ports_;

public:
	Store store;
	EventService events;
	IntakeService intake;
	FixService fix;
	TriageService triage;
	JudgementService judgement;
	CloseService close;
};

} // namespace concordia::bounty
