// Domain: ana-engine
// 実装ワークの通常経路の完了判定 (共通 IF 案 §8.5.3 の完了条件 1〜3 と §8.5.4)。I/O を持たない純関数。
// 全項目が揃って一致したときだけ complete。欠け (unconfirmed) と食い違い (contradiction) は別の理由で残し、推定で埋めない。
// タスクの完了条件 (Criterion) との突き合わせは engine の役目で、ここでは見ない。
#pragma once
#include "ana/ledger/publication.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::ana {

enum class GapKind : std::uint8_t {
	unconfirmed,	//値がまだ無い・確かめられない
	contradiction,	//値はあるが、条件か他の証跡と食い違う
};
//次の扱い。後の値ほど強く、全体の扱いは一番強いものになる
enum class NextStep : std::uint8_t {
	repoll,	//読み直す (push・マージは重ねない)
	waiting_publication,	//出版待ち。上限内は定期に読み直し、上限の後も blocked にせず人の再照合を待つ
	rework,	//修正工程へ戻す
	blocked,	//人が照合する
};
struct EvidenceGap {
	std::string code;	//安定した機械名
	GapKind kind = GapKind::unconfirmed;
	NextStep next = NextStep::blocked;
	std::string message;	//人が読む理由
};
struct CompletionJudgement {
	bool complete = false;
	std::vector<EvidenceGap> gaps;	//食い違いが先
	std::optional<NextStep> next;	//complete なら無い
	[[nodiscard]] bool has(std::string_view code) const;
};

//審査を迂回したマージを表す blocker の名前 (ReviewItem::name)。通常経路の完了に数えない
inline constexpr std::string_view kBypassMergeItem = "bypass-merge";

struct JudgeOptions {
	//読み直しの上限を使い切ったか。true なら repoll の扱いを blocked に上げる (数えるのは呼ぶ側)
	bool repolls_exhausted = false;
};

CompletionJudgement judge_publication(const PublicationBundle& bundle, const JudgeOptions& options = {});

std::string_view name_of(GapKind value);
std::string_view name_of(NextStep value);

} // namespace concordia::ana
