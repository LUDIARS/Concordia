// Domain: ana-engine
// 台帳に残す記録の型 (中継改訂案 §6.4・§6.5・§6.8)。資格の値・委譲・業務の本文は持たない。
//   Work      一つの仕事。実行をやり直しても ID は変わらない
//   Run       その一回の実行。逐次だけなので、今の工程 (Step) を中に持つ
//   Kick      提供者へ出した一回の働きかけ
//   Decision  人の判断。同じ判断の新しい版は id が同じで rev が進む
//   Approval  許可の記録。判断の消費で一度だけ作られ、一つの kick に結ぶ
#pragma once
#include "ana/contract/flow.hpp"
#include "ana/contract/messages.hpp"
#include "ana/ledger/publication.hpp"
#include "ana/ledger/task_basis.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

struct Work {
	std::string id;
	std::string tenant;
	std::string project;
	std::string title;
	std::optional<TaskBasis> basis;
	std::optional<PublicationTarget> publication;
	bool open = true;
	std::string last_run;
	std::int64_t created_at = 0;
};

struct Step {
	std::string id;	//発生ごとの ID (再入場では別)
	std::string state;
	std::string idem;	//論理効果。試行・再発行をまたいで同じ
	std::string input_hash;
	std::optional<Pin> pin;	//判断だけの工程には無い
	Json args = Json::object();
	std::int64_t attempt = 1;
	std::int64_t reissues = 0;	//未受付確定の後の出し直し
	std::int64_t rounds = 0;	//読み直しの回数
	bool fallback_used = false;
	std::string previous;	//前の試行の kick (次の kick の previousKick)
	std::string decision;	//今の判断 (id と rev を合わせた鍵)
	std::int64_t entered_at = 0;
	//観測の復旧。最初に見失った時刻と、そこからの照会の回数
	std::optional<std::int64_t> lost_at;
	std::int64_t probes = 0;
};

struct CancelIntent {
	std::string id;
	std::string reason;
	std::string by;
	std::int64_t requested_at = 0;
	std::int64_t valid_until = 0;
	std::int64_t tries = 0;
	bool accepted = false;	//提供者が受け付けた (停止の確認ではない)
	bool given_up = false;	//これ以上 Cancel を出さない (取消不可・上限・期限)。照会は続ける
	std::string note;
};

//提供者の記録の食い違い。どちらが正しいかを Cc は決めない
struct Conflict {
	std::string kick;
	std::string what;
	std::string result;	//先に確定として受けた結果のダイジェスト。無ければ空
	RunStatus from = RunStatus::running;	//食い違いを見つけたときの状態と理由。解けたら戻す
	std::string reason;
	std::string message;
	bool checking = false;	//人が確かめ直しを頼んだ
};

struct Run {
	std::string id;
	std::string work;
	std::string tenant;
	std::string project;
	std::string flow;
	std::int64_t flow_rev = 1;
	std::string flow_digest;
	std::string start_key;
	std::string entity;	//同じ対象の並行を防ぐ鍵。無ければ空
	std::string started_by;	//person / schedule / event
	std::string requester;	//始めた人の安定 ID。人がいなければ空
	std::string root;	//最初の由来
	std::string parent;	//前の run (後継のとき)
	std::optional<std::string> replay_of;	//同じ版と同じ入力でもう一度動かした、もとの run
	RunStatus status = RunStatus::running;
	std::string reason;	//待ち・保留・終端の理由名
	std::string message;	//人が読む説明
	std::string state;
	std::int64_t state_revision = 0;
	Step step;
	std::string active_kick;
	std::map<std::string, std::int64_t> visits;
	Json inputs = Json::object();
	Json refs = Json::object();	//後段に渡す検証済みの参照
	std::map<std::string, Pin> pins;	//主題 → 開始時に固定した宣言
	std::map<std::string, std::string> criteria;	//完了条件の id → フローの条件の id
	std::map<std::string, std::string> met;	//満たしたフローの条件の id → そのときのタスクの対象版
	std::optional<CancelIntent> cancel;
	std::optional<Conflict> conflict;
	std::optional<RunStatus> paused_from;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
	std::optional<std::int64_t> finished_at;
};

struct Kick {
	std::string id;
	std::string work;
	std::string run;
	std::string step;
	std::string state;
	std::string root;
	std::string parent;	//代替の読取のときの元の kick
	std::string previous;	//前の試行か、未受付確定の kick
	std::string tenant;
	std::string project;
	Pin pin;
	Json args = Json::object();
	std::int64_t attempt = 1;
	std::string idem;
	std::string input_hash;
	std::string task_revision;	//頼んだときのタスクの対象版。無ければ空
	std::string operator_id;	//区間の委譲の本人。サービスだけの処理なら空
	std::string approval;
	KickObservation observation = KickObservation::prepared;
	KickDisposition disposition = KickDisposition::none;
	std::string refused;	//受付前に拒まれた理由 (ErrorCode の名前)
	std::string execution;
	std::optional<Snapshot> snapshot;
	std::optional<Result> result;
	std::string told;	//終端の知らせに入っていた結果のダイジェスト。照会で確かめるまで使わない
	std::int64_t through_seq = 0;	//欠けなく照合した所
	std::int64_t send_after = 0;
	std::int64_t probe_at = 0;
	std::int64_t accept_by = 0;
	std::int64_t deadline = 0;
	std::int64_t created_at = 0;
	std::optional<std::int64_t> sent_at;

	//提供者の側に決着していない実行が有り得るか
	[[nodiscard]] bool unresolved() const {
		return disposition == KickDisposition::none && observation != KickObservation::prepared && observation != KickObservation::terminal && refused.empty();
	}
	[[nodiscard]] bool waiting_to_send() const { return disposition == KickDisposition::none && observation == KickObservation::prepared; }
};

struct Decision {
	std::string id;
	std::int64_t rev = 1;
	std::string work;
	std::string run;
	std::string tenant;
	std::string project;
	std::string step;
	std::int64_t state_revision = 0;
	std::string role;
	std::string command;
	std::string reason;
	//拘束項目。どれかが変われば、この版では答えられない
	std::string task_revision;
	std::optional<Pin> pin;
	std::string input_hash;
	std::string policy_rev;
	std::int64_t attempt = 1;
	std::string idem;
	std::int64_t expires_at = 0;
	DecisionStatus status = DecisionStatus::open;
	std::optional<DecisionChoice> choice;
	std::string settled_by;
	std::optional<std::int64_t> settled_at;
	std::string approval;
	std::string kick;
	std::int64_t created_at = 0;

	[[nodiscard]] std::string key() const { return id + "." + std::to_string(rev); }
};

struct Approval {
	enum class State : std::uint8_t { ready, used, unused };	//unused: 送らずに失効した
	std::string id;
	std::string decision;	//Decision::key()
	std::string approver;
	std::string kick;
	std::int64_t expires_at = 0;
	State state = State::ready;
	std::int64_t created_at = 0;
};

Json to_json(const Work& value);
Json to_json(const Run& value);
Json to_json(const Kick& value);
Json to_json(const Decision& value);
Json to_json(const Approval& value);

//台帳から読み戻す。壊れた行は std::runtime_error (黙って初期値にしない)
Work work_from(const Json& value);
Run run_from(const Json& value);
Kick kick_from(const Json& value);
Decision decision_from(const Json& value);
Approval approval_from(const Json& value);

} // namespace concordia::ana
