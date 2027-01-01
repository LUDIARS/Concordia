// Domain: agent-instructions
// 外部エージェント (dots・duet・muse・grok・gemini) 宛ての指令の置き場 (TS 版 src/agent-instructions/instruction-service.ts と
// src/db/agent-instructions-repo.ts のうち、定時ジョブに要る分の写し。計画の決定 71)。
//   表は TS 版と同じ形: agent_instructions・agent_instruction_requeue_counts・cron_mail_sweeps
//   C++ 版だけの表: cron_agent_deliveries (送った回数と、結果を反映し終えた時刻。同じ指令 ID のまま送り直すため)
// 定時ジョブの指令は見回り (redeliver) だけが送り直す。それ以外の指令は TS 版と同じく、受領から 30 分で受け取り待ちへ戻す。
// Thread-safety: thread-safe (org::Store)
#pragma once
#include "cron/policy.hpp"
#include "org/store.hpp"

namespace concordia::cron {

void ensure_schema(lapilli::sqlite::Database& db);
const std::vector<std::string>& integer_columns();

struct NewInstruction {
	std::string agent;
	std::string title;
	std::string body;
	Json params;	//dedupe_key を含む
	std::string job;	//定時ジョブの名前。空なら、見回りの送り直しと管制への投稿の外に置く (受領から 30 分で受け取り待ちへ戻すだけ)
};
struct Registered {
	std::string id;
	bool created = false;	//false は同じ dedupe_key の指令がもうあった
};
enum class Outcome { not_found, conflict, duplicate, accepted };
struct Answer {
	Outcome outcome = Outcome::not_found;
	std::string status;	//今の状態
	std::string at;	//受領・終了の時刻
};
struct Closed {
	Json row;
	int sends = 0;
};
struct Redelivered {
	std::size_t resent = 0;
	std::vector<Closed> closed;	//回数を使い切って失敗にした物
};

class Instructions {
public:
	//random は 6 桁の hex
	Instructions(org::Store& store, std::function<std::int64_t()> now, std::function<std::string()> random);

	Registered register_once(const NewInstruction& input);
	//同じ dedupe_key の指令の ID。無ければ空
	std::optional<std::string> find_key(const std::string& dedupe_key);
	//まだ誰も受け取っていなければ、失敗として閉じる。受け取られた後なら何もしない。閉じた後に届いた返事は、別の結果として断る
	bool close_pending(const std::string& id, const std::string& summary);
	//終わっていなければ、失敗として閉じる (受け取られた後でも)。もう終わっていれば何もしない
	bool close(const std::string& id, const std::string& summary);
	std::vector<Json> poll(const std::string& agent, const std::string& status, std::int64_t limit);
	Answer ack(const std::string& id, const std::string& agent);
	Answer result(const std::string& id, const std::string& agent, const std::string& status, const std::string& summary, const std::optional<Json>& detail);
	std::optional<Json> state(const std::string& id);
	std::optional<Json> row(const std::string& id);
	std::vector<Json> history(const std::optional<std::string>& agent, const std::optional<std::string>& status, std::int64_t limit);
	std::optional<std::string> last_done_summary(const std::string& job);

	Redelivered redeliver(std::int64_t limit_minutes);
	std::vector<Json> unsettled();	//終わったのに、まだ反映していない定時ジョブの指令 (古い順に 20 件)
	void settle(const std::string& id);
	std::int64_t purge();	//終わって 90 日を過ぎた物

	//メールの取り込みは 1 回の予定につき 1 度だけ。sweep は予約を取れたときだけ呼ぶ。nullopt は、ほかがまだ動かしている
	std::optional<Json> mail_sweep(const std::string& dedupe_key, const std::function<Json()>& sweep);

private:
	bool close_if(const std::string& id, const std::string& summary, bool pending_only);
	void requeue_stale();

	org::Store& store_;
	std::function<std::int64_t()> now_;
	std::function<std::string()> random_;
};

} // namespace concordia::cron
