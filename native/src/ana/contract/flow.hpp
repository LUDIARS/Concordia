// Domain: ana-engine
// フロー定義 (共通 IF 案 §2.1 の 3、中継改訂案 §6.3・§6.4・§6.8)。読み取りと、固定した宣言に対する開始前の検査。
// 任意の式・スクリプト・動的な宛先・上限のないループは書けない。P0 は逐次だけ (提案 C9: 1 つの run に進行中の kick は 1 つ)。
//
// 状態は三種類:
//   ask      1 つの主題を 1 つの提供者へ頼む。判断が要るなら decision を付ける
//   person   サービスを呼ばず、人の判断だけで分岐する
//   end      終端 (completed / failed / cancelled / timed_out)
// ask の result は、宣言された結論のすべてと failed・cancelled・timed_out、判断があれば denied・expired の行き先を必ず持つ。
// 失敗のわけ (宣言の errors の名前) ごとの行き先も書ける。書かなければ failed へ進む。
#pragma once
#include "ana/contract/catalog.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace concordia::ana {

//入力の対応。input はフローの入力、ref は前の工程の確定した出力、constant は検証済みの ID・列挙値。
//written は定義の texts に書いた文で、name は読んだ時に文の SHA-256 に替える
struct Binding {
	enum class Source : std::uint8_t { input, ref, constant, written };
	Source source = Source::input;
	std::string name;
};

struct DecisionSpec {
	std::string role;
	std::string command;	//人に出す操作
	std::string reason;	//止まる理由
	std::int64_t expires_ms = kMaxDurationMs;
};
struct RetrySpec {
	std::int64_t max_attempts = 1;	//初回込み
	std::int64_t backoff_ms = 1000;
};
//同じ読取を間を空けて読み直す (出版待ち・反映待ち、提案 C8)
struct RepollSpec {
	std::vector<std::string> on;	//読み直す結論
	std::int64_t every_ms = 60000;
	std::int64_t max_rounds = 10;
	bool exceeded_blocks = false;	//true: blocked (矛盾) / false: waiting_person (待ち)
	std::string reason;	//待ちの理由名
};
//観測の復旧の予算と、許した代替の読取 (中継改訂案 §6.11)
struct FallbackSpec {
	std::int64_t max_probes = 5;
	std::int64_t backoff_ms = 1000;
	std::int64_t budget_ms = 120000;
	std::optional<std::string> read_subject;
	std::optional<std::int64_t> display_max_age_ms;
};

struct FlowState {
	std::string id;
	std::string summary;
	std::optional<std::string> ask;	//主題
	std::optional<std::string> version;	//主題の版。書けば、同じ版の宣言でしか動かない
	std::map<std::string, Binding> with;
	std::optional<DecisionSpec> decision;
	std::map<std::string, std::string> result;	//結論か終端種別 → 次の状態
	//読んだ値が指すべき値 (出力の名前 → 値)。違えば別の物を読んでいるので、進まず人に渡す
	std::map<std::string, Binding> expect;
	std::optional<RetrySpec> retry;
	std::optional<RepollSpec> repoll;
	FallbackSpec fallback;
	std::int64_t max_visits = 1;	//同じ状態へ入れる回数 (ループの上限)
	std::int64_t stalled_after_ms = 600000;
	std::optional<RunStatus> end;
};

struct CriterionBinding {
	std::string criterion;	//TaskBasis.criteria の id
	std::string state;
	std::string outcome;
};

//公開の証跡が指すべき、この run の変更。人が許可した版と違う変更の証跡で完了させない
struct PublicationSpec {
	Binding change;	//id
	Binding head;	//commit
	Binding pr;	//id
};

//終わったときに返す値。型を書き、completed で終わる全部の道で揃うことを確かめる (省略できる値は、どこかの工程が出す物なら足りなくてよい)
struct OutputSpec {
	Field field;
	Binding from;
};
//周期で始めるときの間隔と、そのときの入力
struct EverySpec {
	std::int64_t ms = kMaxDurationMs;
	Json inputs = Json::object();
};

struct FlowDefinition {
	std::string flow;
	std::int64_t rev = 1;
	std::string summary;
	bool by_person = false;
	bool by_schedule = false;
	std::vector<std::string> on;	//始めるきっかけになる通知の主題
	bool once_per_entity = false;
	std::optional<EverySpec> every;	//by_schedule のときだけ。無ければ、時刻は始める側が決める
	Fields inputs;
	std::map<std::string, OutputSpec> outputs;
	std::map<std::string, std::string> texts;	//サービスに頼む文。SHA-256 → 文。エンジンは運ばず、受け取る提供者がここから引く
	std::string initial;
	std::vector<FlowState> states;
	std::vector<CriterionBinding> criteria;
	//実装ワーク: 搬送受領・審査・正規出版・remote の実測が揃うまで completed にしない (共通 IF 案 §8.5)
	std::optional<PublicationSpec> publication;
	Json raw;
	std::string digest;

	[[nodiscard]] const FlowState* state(std::string_view id) const;
};

Checked<FlowDefinition> parse_flow(const Json& value);

//失敗で終わった工程の行き先。わけの行き先が書いてあればそこ、無ければ failed。kind は、確かめた結果の error.kind
const std::string& after_failure(const FlowState& state, const Action& action, const std::string& kind);

//主題を固定した提供者の Action に引く。答える提供者が無い・複数なら nullptr
using ActionResolver = std::function<const Action*(std::string_view subject)>;

//全経路の型・終端の分岐・参照・判断の行き先・代替の同等性・終端への到達を検査する。空なら始めてよい
std::vector<ContractError> check_flow(const FlowDefinition& flow, const ActionResolver& resolve);

//人の判断が要るか (提供側の宣言かフローのどちらかが求めれば要る)。role はフローの指定が優先
struct ApprovalNeed {
	bool required = false;
	std::string role;
};
ApprovalNeed approval_need(const FlowState& state, const Action* action);

} // namespace concordia::ana
