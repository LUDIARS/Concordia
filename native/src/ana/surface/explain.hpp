// Domain: ana-engine
// 台帳の記録を人が読む文にする (カード・画面・HTTP が同じ文を使う)。純関数だけ。
// ここで作る文には、入力の値・ID・提供者が返した文を入れない (カードと通知に載るため)。
#pragma once
#include "ana/ledger/records.hpp"
#include "ana/ledger/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::ana::surface {

//答えると何が起きるか
struct Consequences {
	std::string allow;
	std::string deny;
	std::string expire;
	bool writes = false;	//許可が、外のサービスへの書込になる
};
//action は、サービスに頼む工程のときの固定した宣言 (引けなければ nullptr)
Consequences consequences(const FlowDefinition& flow, const FlowState& state, const Action* action);

//止まっている・待っている理由と、人がすること
struct Reason {
	std::string why;
	std::string next;
};
Reason reason_of(const Run& run);

//今の工程が、フローの決めた時間を過ぎても進んでいない (人の答え待ち・一時停止は数えない)
bool stalled(const Run& run, const FlowState& state, std::int64_t now);
//判断カードに答える以外の、人の対応が要る
bool needs_attention(const Run& run, bool is_stalled);

//今いる所。終わりの手前で条件を待つ run に、まだ成り立っていない終わりの文を出さない
std::string place_text(const Run& run, const FlowState& state);
//対象の版: タスクの版・公開先・頼む機能の版
std::string target_text(const Work& work, const Decision& decision);
std::string_view status_text(RunStatus value);
//履歴の 1 行。知らない種類は種類の名前のまま
std::string history_text(const HistoryEntry& entry);
//日本時間の「12/24 09:30」
std::string clock_text(std::int64_t epoch_ms);

} // namespace concordia::ana::surface
