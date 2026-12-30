// Domain: ana-engine
// 運営エンジン: フローの run を進める (中継改訂案 §6、共通 IF 案 §7)。サービスの名前や主題を知らない。
//   - 判断の消費・許可・kick・送信予定・run の遷移は 1 つの取引で残す。外への呼び出しは取引の外で行い、前後の取引で条件付きに確定する
//   - 送った kick は二度と送らない。応答が無ければ照会し、受け付けられていないと確かめたときだけ新しい kick で出し直す
//   - 取消の意図がある run は新しい業務を出さない。取消・失敗・期限切れ・不明は別の値で残す
//   - 確かめられない・食い違うものは blocked にして人に渡す。人の操作で事実を上書きしない
// Thread-safety: 公開の関数は複数の糸から呼んでよい。drive() は同時に 1 つだけ回る
#pragma once
#include "ana/engine/types.hpp"
#include "ana/services/trace.hpp"

#include <atomic>
#include <mutex>
#include <stdexcept>

namespace concordia::ana {

class Engine {
public:
	explicit Engine(EngineDeps deps);

	//定義を登録する (同じ名前は新しい定義に替わり、新しい run から使う)
	void add_flow(FlowDefinition flow);
	//新しい run を受けない。進行中の run は、固定した定義で続く
	void remove_flow(const std::string& name);
	std::vector<FlowDefinition> flows() const;
	//始められるかを、run を作らずに調べる
	std::vector<ContractError> check(const std::string& project, const FlowDefinition& flow) const { return fix(project, flow).errors; }

	//担当を引き継ぐ。前の担当の世代を無効にし、固定した宣言を戻し、送った直後に止まった kick を「不明」にして照会に回す
	void begin(const std::string& owner);

	std::expected<Started, StartFailure> start(const StartRequest& request);
	AnswerReply answer(const AnswerRequest& request);
	Acted cancel(const std::string& run, const Person& person, const std::string& reason);
	Acted pause(const std::string& run, const Person& person);
	Acted resume(const std::string& run, const Person& person);
	//保留・待ちの事実を確かめ直す (照会の予算を新しくする)。結果を人が決めるものではない
	Acted recheck(const std::string& run, const Person& person);
	//本人が認証し直した。委譲の本人だけが、止まっていた送信を続けられる
	Acted reauthenticate(const std::string& run, const Person& person);
	//Actio の対象版が変わった。開いている判断は新しい版で出し直す
	void rebase(const std::string& work, const TaskBasis& basis);
	//本人の認証がまとめて失効した (Cernere との常時接続が切れた)
	void sessions_lost();

	//提供者からの知らせ。reporter は認証で確かめたサービス
	std::expected<ReportEventReply, ErrorCode> report_event(const std::string& reporter, const ReportEventRequest& event);
	//公開の証跡の一部 (review / publication / remote / transfer)。対象が work と違えば理由
	std::optional<ContractError> add_evidence(const std::string& work, const Json& part);

	//期限・送信・照会・取消を 1 回り進める。続けてやることが残っていれば true
	bool drive();

	//フローの入力か、これまでの確定した出力から値を引く。無ければ nullopt
	static std::optional<Json> value_of(const Run& run, const Binding& binding);
	//定義が宣言した出力。最後まで済んだ run だけが持つ
	static Json outputs_of(const Run& run, const FlowDefinition& flow);

private:
	struct Outgoing {
		Kick kick;
		CallAuth auth;
		ExecuteRequest request;
	};
	//フローが使う主題を、今の宣言に固定した結果
	struct Fixed {
		std::map<std::string, Pin> pins;
		std::map<std::string, std::shared_ptr<const Action>> actions;
		std::vector<ContractError> errors;
	};
	class Lost : public std::runtime_error {
	public:
		Lost() : std::runtime_error("ana engine: 別の担当に替わった") {}
	};

	//世代を確かめてから body を回し、終わったら changed を呼ぶ
	void commit(const std::function<void(LedgerTx&)>& body);
	std::int64_t now() const { return deps_.now(); }
	Fixed fix(const std::string& project, const FlowDefinition& flow) const;
	void note(LedgerTx& tx, const std::string& run, std::string_view kind, Json body = Json::object());
	const FlowDefinition& flow_of(LedgerTx& tx, const Run& run);
	const FlowState& state_of(LedgerTx& tx, const Run& run);
	Context context(const Kick& kick) const;
	void trace(LedgerTx& tx, const Kick& kick, Operation operation, const Context& ctx, const CallFailure* failure, std::string_view chain_state,
		const std::vector<TraceCall>& below);

	//工程に入る。終端なら完了条件を見てから閉じる
	void enter(LedgerTx& tx, Run& run, const std::string& state);
	void finish(LedgerTx& tx, Run& run, RunStatus end);
	void settle(LedgerTx& tx, Run& run, RunStatus end, std::string reason, std::string message);
	//一時停止中なら、再開したときの状態として覚える
	static void move(Run& run, RunStatus status, std::string reason, std::string message);
	void hold(LedgerTx& tx, Run& run, RunStatus status, std::string reason, std::string message);
	//条件を満たしたと記す。revision はその仕事を頼んだときのタスクの対象版
	static void mark_met(Run& run, const FlowDefinition& flow, const std::string& state, const std::string& outcome, const std::string& revision);
	GateVerdict completion(LedgerTx& tx, const Run& run, const FlowDefinition& flow) const;
	std::expected<Json, ContractError> arguments(const Run& run, const FlowState& state, const Action& action) const;
	//前の run が確定した同じ書込があれば、その kick
	std::optional<Kick> inherited(LedgerTx& tx, const Run& run, const Action& action) const;
	//判断が要るなら開き、要らなければ kick を作る
	void prepare(LedgerTx& tx, Run& run, const FlowState& state);
	//今の工程の kick を作り、送信予定に置く。approval は消費したばかりか、付け替える許可
	Kick issue(LedgerTx& tx, Run& run, Approval* approval, std::int64_t send_after, const std::string& parent = {});

	void open_decision(LedgerTx& tx, Run& run, const FlowState& state, const Decision* before);
	//拘束項目のうち今と違うもの。同じなら空
	std::string changed_binding(LedgerTx& tx, const Run& run, const FlowState& state, const Decision& decision) const;
	void supersede(LedgerTx& tx, Run& run, Decision& decision, const std::string& why);
	//送らないと決めた kick を処分し、許可を「未使用で失効」にする
	void withdraw(LedgerTx& tx, Kick& kick);
	void consume(LedgerTx& tx, Run& run, const FlowState& state, Decision& decision, const Person& person);
	void expire(LedgerTx& tx, Run& run, Decision& decision);
	//未送信のまま、許可が今も有効かを見直す。無効なら新しい判断を出して false
	bool approval_holds(LedgerTx& tx, Run& run, const FlowState& state, Kick& kick);

	std::optional<Outgoing> take(LedgerTx& tx, const std::string& kick_id);
	//どれも、実際に提供者へ話したら true
	bool send(const std::string& kick_id);
	bool probe(const std::string& kick_id);
	bool send_cancel(const std::string& run_id);
	//食い違いを、提供者に確定した結果を聞き直して確かめる
	bool verify(const std::string& run_id);
	//既存の kick の照会に付ける資格。本人の委譲が要るのに無ければ nullopt
	std::optional<CallAuth> query_auth(const Kick& kick) const;

	//提供者の写しを取り込む。authoritative は提供者に直接聞いた答え (通知ではない)
	void absorb(LedgerTx& tx, Kick& kick, const Snapshot& snapshot, const std::optional<Result>& result, bool authoritative);
	void conflict(LedgerTx& tx, const Kick& kick, const std::string& what);
	void clear_conflict(LedgerTx& tx, Run& run);
	//フローが公開まで見るもので、出したものが公開されたかがまだ決まっていないか
	bool publication_undecided(LedgerTx& tx, const Run& run, const FlowDefinition& flow) const;
	//今の kick の事実で run を進める (結果を使う・出し直す)
	void resolve(LedgerTx& tx, Run& run);
	void reissue(LedgerTx& tx, Run& run, const Kick& kick);
	//探す時間を使い切った: 許した代替の読取か、人への引き継ぎ
	void give_up_looking(LedgerTx& tx, Run& run, Kick& kick, const std::string& message);
	void refused(LedgerTx& tx, Kick& kick, const CallFailure& failure);
	void lost_sight(LedgerTx& tx, Kick& kick, const std::string& message);
	void not_accepted(LedgerTx& tx, Kick& kick, const std::string& why);
	void take_result(LedgerTx& tx, Run& run, const Kick& kick);
	void take_success(LedgerTx& tx, Run& run, const FlowState& state, const Kick& kick);
	bool retry(LedgerTx& tx, Run& run, const FlowState& state, const Kick& kick);
	void settle_cancel(LedgerTx& tx, Run& run);
	Acted act(const std::string& run_id, const Person& person, const std::function<std::optional<std::string>(LedgerTx&, Run&)>& body);
	bool may_operate(const Run& run, const Person& person) const;
	void request_cancel(LedgerTx& tx, Run& run, const std::string& by, const std::string& reason);

	EngineDeps deps_;
	std::atomic<std::int64_t> generation_ = 0;
	mutable std::mutex flows_mutex_;
	std::map<std::string, FlowDefinition> flows_;	//名前 → 新しい run に使う定義
	std::map<std::string, FlowDefinition> pinned_;	//ダイジェスト → 固定した定義
	std::mutex drive_mutex_;
	std::int64_t next_look_ = 0;	//drive_mutex_ で守る
};

} // namespace concordia::ana
