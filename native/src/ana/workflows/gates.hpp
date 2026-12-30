// Domain: ana-engine
// @spec 実装候補の必須検査 / 再起動をまたぐ記録
// 実装の候補ごとの、最後に受けた通知の番号・今の候補・判定の台帳。どれも運営の台帳に残し、起動し直しても同じ答えを返す。
//   - 検査の決まりと、検査に使うワークフローの中身は設定が持つ。通知と検査の結果からは変えられない
//   - 候補 (head / base / 変更の一覧 / 決まり / 動かす版) が変わったら、前の判定は残したまま新しい回にする。前の回の判定は、もう書けない
//   - 受けた・始めた・判定した、は別々に残す。途中で落ちても、やっていないことを済みと書かない。始めるのは 1 回だけ
//   - 検査の合格は、正式な検収でもマージの許可でもない
// Thread-safety: thread-safe。store・engine・book より先に壊すこと
#pragma once
#include "ana/workflows/book.hpp"

#include <functional>
#include <string>
#include <vector>

namespace concordia::ana::workflows {

//設定が決める必須の検査
struct GateRule {
	std::string project;
	Json policy;	//required::inspect と evaluate が読む形
	Json definition;	//検査に使うワークフローの中身。動かす版がこれと違えば、通知を受けない
};
//決まりの形が違えば理由
std::optional<ContractError> gate_problem(const GateRule& rule, const std::string& path);

//1 つの候補を検査する 1 回
struct GateAttempt {
	std::string id;
	std::string scope;	//project・出所・repo・候補の名前で決まる
	std::int64_t number = 1;
	std::string project;
	std::string candidate;
	std::string pin;	//検査する物と決まりの全部のダイジェスト
	Json fixed;	//{repo, head, base, manifest, budget}
	Json policy;
	std::string flow;
	std::string flow_digest;
	std::int64_t sequence = 0;	//この回で最後に受けた通知
	std::string event;
	Json changed;	//前の回から変わった物。最初は空
	std::vector<std::string> replaced;	//前の回の run
	std::string run;	//始めるまで空
	std::string status = "unrun";	//unrun / running / failed / passed
	Json report;	//最後の判定の元。まだなら null
	std::int64_t judged_at = 0;
	std::int64_t verdicts = 0;	//残した判定の数
	std::string by;
	std::int64_t at = 0;
};
struct GateVerdict {
	std::string status;
	std::string report_digest;
	std::int64_t at = 0;
};

struct GatesDeps {
	LedgerStore& store;
	Engine& engine;
	Book& book;
	std::function<std::int64_t()> now;
	std::function<bool(const std::string& person, const std::string& role, const std::string& project)> roles;
	std::vector<GateRule> rules;
};

class Gates {
public:
	explicit Gates(GatesDeps deps) : deps_(std::move(deps)) {}

	//通知を受けて、今の回を返す。同じ候補の知らせ直しは同じ回。古い番号・同じ番号で中身の違う物は stale
	//  出所を確かめた後の、復号した通知だけを渡す。by は operator の役割のある、本人と確かめた人
	Booked<GateAttempt> accept(const std::string& project, const Json& event, const Person& by);
	//この回の検査を始める。もう始めていれば同じ run。facts は通知の外で確かめた値で、固定した値は上書きできない
	Booked<GateAttempt> start(const std::string& attempt, const Json& facts, const Person& by);
	//検査の結果を判定して残す。今の回でなければ superseded、結果が候補に合わなければ invalid (何も残さない)
	Booked<GateAttempt> judge(const std::string& attempt, const Json& report);

	std::optional<GateAttempt> find(const std::string& attempt);
	//候補ごとの今の回。新しい候補から
	std::vector<GateAttempt> latest();
	//同じ候補の全部の回と、1 回の全部の判定。古い順
	std::vector<GateAttempt> attempts(const std::string& scope);
	std::vector<GateVerdict> verdicts(const std::string& attempt);
	//今の候補が、今の決まりと動かす版で合格し、証跡の確認まで進んでいるか。違えば理由
	std::optional<std::string> held(const std::string& project, const Json& event);

private:
	const GateRule* rule_of(const std::string& project, const Json& event) const;
	//検査に使う、動かす版。中身が設定と違うか止まっていれば空
	std::optional<Entry> destination(const GateRule& rule);
	std::string latest_of(const std::string& scope);

	GatesDeps deps_;
};

} // namespace concordia::ana::workflows
