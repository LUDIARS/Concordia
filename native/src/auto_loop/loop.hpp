// Domain: auto-loop
// 作業を選んで渡し続けるループの 1 回分 (TS 版 src/auto-loop/{tick,stampede-confirmation}.ts。計画の決定 82)。
//   1. 渡した作業の今を台帳から写す  2. 判断カードを合わせる  3. 選んで、点検して、渡す
// 人の権限が要る作業だけが判断カードの返事を待ち、ほかは回り続ける。カードの待ちは枠を使わない。
// 実行の守り (時間切れ・使用量・同時に動かす数) は Nexus。ここは「枠」として、渡して終わっていない件数だけを数える。
// Thread-safety: tick は 1 本の糸から。answer は受付の糸から呼んでよい (表のトランザクションで 1 度だけ決まる)。
#pragma once
#include "auto_loop/runners.hpp"
#include "auto_loop/store.hpp"
#include "control_cards/repository.hpp"

#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::auto_loop {

inline constexpr std::string_view kCardSourcePrefix = "auto-loop:";
//台帳に無い作業を「分からない」とするまで。受け手は貸し出しの期限 (5 分) までに止まる
inline constexpr std::int64_t kLostGraceMs = 2 * federation::kTaskLeaseMs;
//断られた作業を渡し直すまで
inline constexpr std::int64_t kDeclinedPauseMs = 15 * 60'000;
//カードが埋まっている間、使えなかった AI をもう一度試すまで
inline constexpr std::int64_t kJudgePauseMs = 5 * 60'000;

//作業がもう無い (Actio で消した・プロジェクトの登録やつながりを外した)。一時の失敗と分け、待っても戻らない物として扱う
class MissingTask : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

struct TaskDetail : Candidate {
	std::string body;
};

struct Ports {
	std::function<std::vector<std::string>()> linked_projects;	//Actio とつながっているプロジェクトのコード
	std::function<std::vector<Candidate>(const std::string& project)> list;
	std::function<TaskDetail(const std::string& project, const std::string& reference)> read;	//無ければ MissingTask を投げる
	std::function<Verdict(const std::string& title, const std::string& body)> inspect;
	std::function<std::optional<std::string>(const std::string& project)> taker;	//受け手がいれば提供元
	std::function<std::string(const TaskDetail& task, const std::string& provider, const std::optional<federation::TaskApproval>& approval)> submit;	//積んで、タスク ID を返す
	std::function<std::optional<RunState>(const std::string& task_id)> run_state;	//台帳に無ければ nullopt
	std::function<bool(const std::string& task_id)> withdraw;
	std::function<int()> configured_limit;
	control_cards::ControlCardRepository* cards = nullptr;
	std::string card_link;
	std::optional<std::string> card_owner;	//カードの持ち主 (Cernere の利用者 ID)
	std::function<void(const std::string&)> log;
};

struct AnswerResult {
	enum class Kind { NotFound, NotOpen, Unclear, Approved, Declined };
	Kind kind = Kind::NotFound;
};

class Loop {
public:
	Loop(Store& store, Ports ports) : store_(store), ports_(std::move(ports)) {}

	//owns が false になったら、その先を行わない (止めるとき)
	void tick(const std::function<bool()>& owns);
	AnswerResult answer(const std::string& card_id, const std::string& text, const std::string& actor);

private:
	struct Round {
		bool stampede = false;
		std::int64_t limit = 0;
		int inspections = kInspectAhead;
	};
	void settle(const std::function<bool()>& owns);
	void settle_one(const LoopTask& row);
	void lost(const LoopTask& row);
	void ask_again(const LoopTask& row, Verdict verdict);
	void sync_cards(const std::function<bool()>& owns);	//出しているカードを、聞く意味と合わせる
	void open_queued(const std::function<bool()>& owns);	//空いた分だけカードを出す
	bool still_asking(const Ask& ask, const Store::Scope& scope);
	void open_card(const Ask& ask);
	void select(const std::function<bool()>& owns);
	void resume(const std::map<std::string, std::string>& takers, Round& round, const std::function<bool()>& owns);
	void ask_about_change(const TaskDetail& task, const std::string& version, const Ask& before);
	[[nodiscard]] std::optional<TaskDetail> find(const std::string& project, const std::string& reference) const;	//無ければ nullopt
	void handle(const Candidate& candidate, const std::string& provider, Round& round, const std::function<bool()>& owns);
	std::optional<Verdict> judge(const TaskDetail& task, Round& round);
	void hand_over(const TaskDetail& task, const std::string& version, const std::string& provider, const std::optional<Ask>& approval, std::int64_t limit);
	[[nodiscard]] bool guarded(const std::string& what, const std::function<void()>& step) const;
	[[nodiscard]] std::int64_t now() const { return store_.clock().now_ms(); }

	Store& store_;
	Ports ports_;
	std::int64_t stranded_ = 0;	//誰も受け取れずに台帳で待っている件数。枠に数えない
	std::map<std::string, std::int64_t> lost_since_;	//参照 → 台帳に無いと気づいた時刻
	std::map<std::string, std::int64_t> paused_until_;	//断られた作業の参照 → 次に渡してよい時刻
	std::int64_t judge_after_ = 0;
};

//作業が始められる形か (未着手・未割り当て・確認の作業でない)
bool is_available(const Candidate& task);

} // namespace concordia::auto_loop
