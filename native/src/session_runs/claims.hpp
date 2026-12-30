// Domain: session-runs
// 鍵と実行権の判断 (spec/feature/session-runs.md 第 4・5 章)。I/O も時計も持たない純関数だけ。台帳 (ledger) が同じ取引の中で使う。
// - 起動を許すのは 1 度だけ。応答を失った送り直しにも、もう一度は許さない (CC-RUN-INV-02)
// - 実行権は 1 つのランナーだけ。同じ乱数の送り直しには同じ答え (CC-RUN-INV-03)
// - 期限が切れたら unknown にし、渡し直さない。だから同じ持ち主の遅れた結果は受け取れる (CC-RUN-INV-04・05)
#pragma once
#include "session_runs/catalog.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::session_runs {

inline constexpr std::int64_t kLaunchWithinMs = 15LL * 60 * 1000;	//発行から起動まで
inline constexpr std::int64_t kClaimWithinMs = 15LL * 60 * 1000;	//起動から claim まで
inline constexpr std::int64_t kRunLeaseMs = 5LL * 60 * 1000;	//報告が途絶えたとみなすまで

enum class RunState { Reserved, Launching, Claimed, Running, Succeeded, Failed, Cancelled, Denied, Expired, Unknown };
std::string_view name_of(RunState value);
std::optional<RunState> parse_run_state(std::string_view text);

enum class KeyState { Issued, Bound, Closed, Expired, Revoked };
std::string_view name_of(KeyState value);
std::optional<KeyState> parse_key_state(std::string_view text);

//要求 1 件と、その鍵。鍵の値は持たない
struct Run {
	std::string request_id;
	std::string attempt_id;
	std::string epoch;
	std::string request_hash;
	std::string workflow_id;
	std::string workflow_version;
	std::string service;
	std::string operation;
	std::string profile;
	std::string target;
	Kind kind = Kind::OneShot;
	RunState state = RunState::Denied;
	std::optional<std::string> reason;
	KeyState key = KeyState::Revoked;
	std::int64_t launch_by = 0;
	std::optional<std::int64_t> claim_by;	//起動を許したときに決まる
	std::optional<std::int64_t> lease_expires_at;	//claim のときに決まり、報告で延びる
	std::optional<std::int64_t> expires_at;	//claim のときに決まり、延びない
	std::optional<std::string> holder_hash;	//ランナーの乱数のハッシュ
	std::optional<std::string> key_hash;
	std::optional<std::string> outcome_hash;	//受け付けた結果の印
	std::optional<bool> last_health_ok;
	bool cancel_requested = false;
	bool resolved = false;	//unknown に、人が結論を書いた
	bool restored = false;	//台帳を戻したことで unknown になった
	[[nodiscard]] bool active() const { return state == RunState::Reserved || state == RunState::Launching || state == RunState::Claimed || state == RunState::Running; }
	[[nodiscard]] bool held() const { return state == RunState::Claimed || state == RunState::Running; }
};

//断る理由。相手にそのまま返す
enum class Refusal {
	UnknownAttempt,
	StaleEpoch,
	LedgerHalted,
	NotAllowedHere,	//その拠点・その起動先に縛った鍵ではない
	BindingMismatch,	//縛った値のどれかが違う
	AlreadyLaunched,
	NotLaunched,	//起動を許す前
	KeyExpired,
	KeyRevoked,
	AlreadyClaimed,
	LeaseLost,
	RunOver,
	ContractVersion,
	CapabilityMismatch,
	KeyUnavailable,	//Cc の秘密が変わり、同じ鍵を作れない
	HealthNotExpected,	//one-shot に health は無い
	AlreadyFinished,	//違う結果を受け付け済み
};
std::string_view name_of(Refusal value);

//鍵の値。秘密・番号・世代・ランナーの乱数から決まるので、同じランナーには同じ値を返せる
std::string derive_key(std::string_view secret, std::string_view attempt_id, std::string_view epoch, std::string_view nonce);

//期限で変わる分を当てはめる。変えたら true
bool expire(Run& run, std::int64_t now);

//nullopt なら許す
std::optional<Refusal> launch_refusal(const Run& run, const LaunchAsk& ask, std::string_view current_epoch, std::int64_t now);

struct ClaimDecision {
	std::optional<Refusal> refusal;
	bool repeated = false;	//同じランナーの送り直し
};
ClaimDecision decide_claim(const Run& run, const ClaimAsk& ask, std::string_view nonce_hash, const std::map<std::string, std::string>& requirements, std::string_view current_epoch,
	std::int64_t now);

std::optional<Refusal> report_refusal(const Run& run, const Report& report, std::string_view current_epoch, std::int64_t now);

struct FinishDecision {
	std::optional<Refusal> refusal;
	bool duplicate = false;
};
//鍵が合うことは、呼ぶ側が先に確かめる
FinishDecision decide_finish(const Run& run, std::string_view outcome_hash, std::string_view current_epoch);

//ランナーが名乗った結果を、そのまま信じずに決める
struct Settled {
	RunState state = RunState::Failed;
	std::optional<std::string> reason;
};
Settled settle(const Run& run, const Finish& finish);
//service の health が劣化なら、名乗りが ready でも degraded
ProductState observed_product(const Run& run, const Report& report);

} // namespace concordia::session_runs
