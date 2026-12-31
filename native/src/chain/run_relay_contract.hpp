// Domain: service-chain
// ワーカー用 Cc が、台帳の口 (起動役とランナー) を管制の Cc へ取り次ぐ操作 (契約 0x0c)。形は spec/feature/session-run-relay.md。
// 要求 {call, site, token, body} か {call, proof, body}、応答 {status, body}。
// call=recover は、ワーカーが預かった結果を届ける。proof は空で、相手は接続で確かめる。body は口の本文の文字列のままで、間では読まない。
#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace concordia::chain {

inline constexpr std::uint16_t kRunRelayVersion = 1;
inline constexpr std::uint16_t kRunRelayLauncher = 0x0c10;
inline constexpr std::uint16_t kRunRelayAttempt = 0x0c11;
//仮の番号 (AIFormat の表に載せるまで)。params は {body}
inline constexpr std::uint16_t kRunRelayState = 0x0c12;	//子が見た状態の写し (state_mirror)
inline constexpr std::uint16_t kRunRelayHarness = 0x0c13;	//開発ツールの判定の記録 (harness_events)

//取り次ぎの種類。どの道でも同じ
//Think (考える仕事)・Loop (オートループ)・Review (審査の頼み) は公開の道だけ。Tailscale の道には操作を作っていない
enum class RelayCall { Launcher, Attempt, State, Harness, Think, Loop, Review };

inline constexpr const char* kRunRelayRecover = "recover";

//Cernere の登録で、ワーカーに要る権限
inline constexpr const char* kRunRelayScope = "session-run:relay";
inline constexpr const char* kStatePutScope = "state:put";
inline constexpr const char* kHarnessPutScope = "harness:put";
constexpr const char* scope_of(RelayCall call) { return call == RelayCall::State ? kStatePutScope : call == RelayCall::Harness ? kHarnessPutScope : kRunRelayScope; }
//ワーカーの名前 (Cernere の登録の名前) の頭
inline constexpr const char* kWorkerPrefix = "concordia_worker_";

//名前の決まり: Cernere の storage_slug (小文字で始まる英数字と下線、50 文字まで) のうち、この頭で始まる物
constexpr bool is_worker_name(std::string_view name) {
	const std::string_view prefix = kWorkerPrefix;
	return name.starts_with(prefix) && name.size() > prefix.size() && name.size() <= 50 && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
}

inline constexpr std::size_t kRunRelayMaxBody = std::size_t{256} * 1024;	//口の本文 1 つ
inline constexpr std::size_t kThinkMaxBody = std::size_t{1000} * 1024;	//考える仕事の本文。封筒と合わせて 1 MiB に収まる物だけが届く
inline constexpr std::chrono::milliseconds kRunRelayWait{15000};	//管制の答えを待つ上限

} // namespace concordia::chain
