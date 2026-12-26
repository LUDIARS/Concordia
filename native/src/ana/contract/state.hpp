// Domain: ana-engine
// 四つの層の状態と許す遷移 (共通 IF 案 §7.1、中継改訂案 §6.10)。純関数だけ。
//   提供者の実行 ExecStatus / Cc の kick の観測 KickObservation と処分 KickDisposition / Cc の run RunStatus / 判断 DecisionStatus
// 取消・失敗・期限停止・観測不能は別の値で、互いに読み替えない (CC-RELAY-INV-23)。
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

namespace concordia::ana {

//提供者が持つ 1 回の実行。終端は不変
enum class ExecStatus : std::uint8_t { accepted, running, succeeded, failed, cancelled, timed_out };
//残った効果
enum class Effect : std::uint8_t { none, committed, partial, unknown };
//Cc から見た kick
enum class KickObservation : std::uint8_t { prepared, sent, accepted, running, unknown, terminal };
//Cc 側の送信予定の処分。提供者の結果ではない (失敗件数に数えない)
enum class KickDisposition : std::uint8_t { none, withdrawn_before_send, not_accepted };
enum class RunStatus : std::uint8_t { running, waiting_person, blocked, paused, cancelling, completed, failed, cancelled, timed_out };
enum class DecisionStatus : std::uint8_t { open, consumed, denied, expired, superseded };
//人の選択 (提案 C3)。取消要求は判断を消費せず、取消の経路で受ける
enum class DecisionChoice : std::uint8_t { allow, deny, hold, request_cancel };

std::string_view name_of(ExecStatus value);
std::string_view name_of(Effect value);
std::string_view name_of(KickObservation value);
std::string_view name_of(KickDisposition value);
std::string_view name_of(RunStatus value);
std::string_view name_of(DecisionStatus value);
std::string_view name_of(DecisionChoice value);

std::optional<ExecStatus> parse_exec_status(std::string_view text);
std::optional<Effect> parse_effect(std::string_view text);
std::optional<KickObservation> parse_kick_observation(std::string_view text);
std::optional<KickDisposition> parse_kick_disposition(std::string_view text);
std::optional<RunStatus> parse_run_status(std::string_view text);
std::optional<DecisionStatus> parse_decision_status(std::string_view text);
std::optional<DecisionChoice> parse_decision_choice(std::string_view text);

constexpr bool is_terminal(ExecStatus value) { return value >= ExecStatus::succeeded; }
constexpr bool is_terminal(RunStatus value) { return value >= RunStatus::completed; }
constexpr bool is_settled(DecisionStatus value) { return value != DecisionStatus::open; }

//提供者の実行: accepted → running → 終端。accepted から直接の終端も可。同じ状態への進捗 (seq だけ進む) は非終端で可
bool can_move(ExecStatus from, ExecStatus to);
//kick の観測: 未送信の巻き戻しと終端からの移動は無い。unknown へは送った後だけ、unknown からは事実が確かめられたときだけ
bool can_move(KickObservation from, KickObservation to);
//run: 終端からは動かない。cancelling から running / waiting_person / paused へは戻らない (取消の意図は撤回しない)
bool can_move(RunStatus from, RunStatus to);

//判断への入力に対する扱い (共通 IF 案 §5.2.1 の表)
enum class AnswerVerdict : std::uint8_t {
	consume,        //許可: 承認消費の束を保存する
	deny,           //拒否: kick を作らず、拒否の遷移先へ
	keep_open,      //保留: 何も消費しない
	expire,         //期限後に受領した: 期限切れの遷移先へ
	replay,         //同じ人の同じ選択: 保存済みの結果を返す
	conflict,       //別の選択か別の人: 拒む
	not_open,       //期限切れ・置換の後: 拒む
	cancel_path,    //取消要求: 判断を変えず取消の経路へ
};
struct AnswerInput {
	DecisionStatus status = DecisionStatus::open;
	DecisionChoice choice = DecisionChoice::hold;
	//消費・拒否のときに記録した選択と人
	std::optional<DecisionChoice> settled_choice{};
	bool same_person = false;
	//Cc が回答を受領した時刻が期限を過ぎているか (押した時刻は使わない)
	bool past_expiry = false;
};
AnswerVerdict judge_answer(const AnswerInput& input);

//取消中の run に確定した終端が来たときの run の行き先 (中継改訂案 §6.10「run の終端」)
struct CancelSettleInput {
	ExecStatus status = ExecStatus::cancelled;
	Effect effect = Effect::none;
	//この終端で最後の必須処理と完了条件が揃ったか
	bool completes_run = false;
};
RunStatus settle_while_cancelling(const CancelSettleInput& input);

} // namespace concordia::ana
