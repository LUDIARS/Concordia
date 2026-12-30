// Domain: ana-engine
// 運営エンジンの入口の型と、外から渡す口。
#pragma once
#include "ana/ledger/ledger.hpp"
#include "ana/services/registry.hpp"

#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

//設計で未決だった選択。既定は狭い側 (spec/feature/ana-cc.md §2)
struct Policy {
	std::string tenant;
	std::string rev = "1";	//変えると、開いている判断は新しい版で出し直す
	bool approval_survives_disconnect = true;	//U5
	bool query_needs_subject = true;	//U13
	bool terminal_event_suffices = false;	//U14
	std::int64_t clock_skew_ms = 2000;
	std::int64_t accept_window_ms = 30000;	//送ってから受け付けてよい間
	std::int64_t poll_ms = 5000;	//進行中の実行を見る間隔
	std::int64_t slow_poll_ms = 60000;	//代替に替えた後の元の読取・取消後の公開を見る間隔
	std::int64_t max_reissues = 3;	//未受付確定の後の出し直し
	std::int64_t cancel_valid_ms = 600000;
	std::int64_t max_cancel_tries = 5;
};

//操作した人。verified は Cc 宛ての本人認証が成立したこと (通知のボタンだけなら false)
struct Person {
	std::string id;
	bool verified = false;
};

//本人の区間ごとの委譲。値は揮発で、Cc は保存しない。無ければ nullopt (送らずに再認証を待つ)
class DelegationVault {
public:
	virtual ~DelegationVault() = default;
	virtual std::optional<std::string> proof(const std::string& person, const Pin& pin, const std::string& project) = 0;
};

//実装ワークの完了を見る口 (evidence/ が実装する)。足りない・食い違う理由は人に見せる
struct GateVerdict {
	enum class Next : std::uint8_t { wait, blocked };	//wait: 公開待ち / blocked: 人が照合する
	bool complete = false;
	Next next = Next::blocked;
	std::string message;
};
using CompletionGate = std::function<GateVerdict(const PublicationBundle&)>;
//開始・取消・一時停止をしてよい役割の名前
inline constexpr const char* kOperatorRole = "operator";
//その人が、このプロジェクトでこの役割を受けてよいか
using RoleCheck = std::function<bool(const std::string& person, const std::string& role, const std::string& project)>;

struct EngineDeps {
	LedgerStore& store;
	ServiceRegistry& services;
	DelegationVault& vault;
	RoleCheck roles;
	CompletionGate gate;
	std::function<std::int64_t()> now;
	std::function<std::string(std::string_view prefix)> new_id;
	//取消を頼んだ後に決まっていない公開を、読むだけで確かめる (結果は add_evidence へ)。空なら人が確かめ直すまで待つ
	std::function<void(const Work&, const std::string& pr)> look_at_publication;
	std::function<void()> changed;	//記録が変わった後 (カードと画面の更新)。空でよい
	Policy policy;
};

// Optional event admission guard. Compare against the exact declarations selected by fix().
struct EventPin {
	std::string tenant, actor_hash;
	std::string digest;
	std::map<std::string, Pin> actions;
};

struct StartRequest {
	std::string project;
	std::string flow;
	std::optional<std::string> flow_digest;	//始める人が確かめた定義。今の定義と違えば始めない
	std::string start_key;
	std::string by = "person";	//person / schedule / event
	Person person;
	std::string entity;	//同じ対象の並行を防ぐ鍵
	std::string title;
	std::optional<TaskBasis> basis;
	std::optional<PublicationTarget> publication;
	Json inputs = Json::object();
	//完了条件の id → フローの条件の id。同じ id なら省ける
	std::map<std::string, std::string> criteria;
	//タスクの前提が満たされていることを、始める人が確かめた (Cc に確かめる口は無い)
	bool preconditions_confirmed = false;
	std::optional<EventPin> event_pin;
	std::optional<std::string> replay_of;	//同じ版と同じ入力でもう一度動かす、もとの run
};
struct StartFailure {
	std::string code;	//unknown-flow / forbidden / invalid / unready / busy / conflict / needs-mapping / needs-confirmation
	std::string message;
	std::vector<ContractError> errors;
};
struct Started {
	Run run;
	bool existing = false;	//同じ開始の鍵で既に受けていた
};

struct AnswerRequest {
	std::string decision;
	std::int64_t rev = 1;
	DecisionChoice choice = DecisionChoice::hold;
	Person person;
	std::string reason;	//取消の理由 (request_cancel のとき)
};
enum class AnswerOutcome : std::uint8_t {
	allowed, denied, held, expired, replayed, cancelling,	//受けた
	not_found, unverified, forbidden, conflict, superseded, stale,	//受けなかった (何も消費しない)
};
std::string_view name_of(AnswerOutcome value);
struct AnswerReply {
	AnswerOutcome outcome = AnswerOutcome::not_found;
	std::string message;
	std::optional<Run> run;
};

//人の操作の結果。受けなければ理由
using Acted = std::expected<Run, std::string>;

} // namespace concordia::ana
