// Domain: harness-ledger
// 開発ツールの判定の記録 (harness.event) を管制が残す台帳 (spec/feature/harness-ledger.md)。追記だけで、受けた記録は書き換えない。
//   harness_attempts  1 つの試行と、続けて受けた最後の番号
//   harness_events    判定の記録。1 件は、1 回の判定で当たった 1 つの規則
//   harness_gaps      送れないと言われた番号と、食い違って置けなかった番号
//   harness_conflicts 同じ番号・同じ ID で中身が違った、などの記録
// 控えて送り直すのは、判定した側 (Nexus) だけ。ここは、続けて受けた最後の番号を答える。
// 実行の結果と、判定と、収集の様子は別の物。ここの値から、実行の成否も合格も決めない。
// Thread-safety: thread-safe (org::Store が 1 本にする)。DB を使えなければ throw し、何も受けたことにしない
#pragma once
#include "org/store.hpp"
#include "session_runs/answers.hpp"

#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace concordia::harness_ledger {

using lapilli::json::Json;

//番号は、この組ごとに 1 から続く
struct AttemptKey {
	std::string org_id;
	std::string environment_id;
	std::string worker_id;
	std::string workflow_run_id;	//運営エンジンの実行の番号
	std::string node_id;	//定義の工程の名前
	std::int64_t attempt = 1;	//その実行のその工程へ出した働きかけを、1 から数えた番号

	auto operator<=>(const AttemptKey&) const = default;
};

struct Ports {
	//管制が、その子にその試行を渡したか。終わった試行でも true。遅れて届く記録を捨てないため
	std::function<bool(const AttemptKey& key)> assigned;
	std::function<std::int64_t()> now_ms;
};

struct AttemptsQuery {
	std::optional<std::string> workflow_run_id{};
	std::optional<std::string> worker_id{};
	std::int64_t limit = 100;	//1..500。新しく受けた順
	//その試行が終わったか。終わったのに最後の番号が届いていなければ、収集不明にする。無ければ、どれも動いている途中とみなす
	std::function<bool(const AttemptKey& key)> ended{};
};
struct EventsQuery {
	std::string workflow_run_id;
	std::optional<std::string> node_id{};
	std::optional<std::int64_t> attempt{};
	std::optional<std::string> rule_id{};
	std::optional<std::string> severity{};
	std::optional<std::string> decision{};
	std::int64_t offset = 0;
	std::int64_t limit = 100;	//1..500
};

class Ledger {
public:
	//assigned が無ければ std::invalid_argument。照らせない記録は受けない
	Ledger(lapilli::sqlite::Database db, Ports ports);

	//束を 1 つ受ける。worker は接続で確かめた子の名前。答えの本文は {acked, conflicts}
	//  400 invalid_body・403 wrong_worker・403 not_assigned は、送り直しても通らない
	session_runs::CallAnswer take(const std::string& worker, const std::string& text);

	//試行ごとの件数と、収集の様子。見せてよい範囲は、呼ぶ側が先に決める
	//  [{orgId, …, attempt, acked, lastSequence, collection, reasons, evaluations{allow, warn, deny, deniedWithWarning}, receivedAt}]
	//  collection は complete (最後まで揃った)・collecting (動いている途中で、抜けは無い)・unknown (収集不明。reasons に理由)
	Json attempts(const AttemptsQuery& query);
	//1 件ずつ、試行と番号の順。間の番号がまだ届いていない物は held が true
	Json events(const EventsQuery& query);

private:
	Ports ports_;
	org::Store store_;
};

void ensure_schema(lapilli::sqlite::Database& db);

} // namespace concordia::harness_ledger
