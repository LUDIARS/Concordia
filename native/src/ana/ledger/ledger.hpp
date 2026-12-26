// Domain: ana-engine
// 型のある読み書き。鍵の作り方 (一意・検索) はここだけに書く。
//   一意: 開始の鍵 / 1 つの対象に進行中の run は 1 つ / 1 つの task に進行中の work は 1 つ / kick は (idem, 試行, 出し直し) ごとに 1 つ
//         / 1 つの工程に開いた判断は 1 つ / 1 つの判断に許可は 1 つ / 知らせは (報告者, eventId) と (kick, 試行, 実行, seq) ごとに 1 つ
#pragma once
#include "ana/ledger/records.hpp"
#include "ana/ledger/store.hpp"

namespace concordia::ana::ledger {

std::optional<Work> work(LedgerTx& tx, const std::string& id);
std::optional<Run> run(LedgerTx& tx, const std::string& id);
std::optional<Kick> kick(LedgerTx& tx, const std::string& id);
std::optional<Decision> decision(LedgerTx& tx, const std::string& key);
std::optional<Approval> approval(LedgerTx& tx, const std::string& id);

void save(LedgerTx& tx, const Work& value);
void save(LedgerTx& tx, const Run& value);
void save(LedgerTx& tx, const Kick& value);
void save(LedgerTx& tx, const Decision& value);
void save(LedgerTx& tx, const Approval& value);

//終端でない run
std::vector<Run> open_runs(LedgerTx& tx);
std::vector<Run> recent_runs(LedgerTx& tx, std::int64_t limit);
std::vector<Run> runs_of(LedgerTx& tx, const std::string& work);
std::vector<Kick> kicks_of_work(LedgerTx& tx, const std::string& work);
std::vector<Kick> kicks_of_run(LedgerTx& tx, const std::string& run);
//これから送るもの (送信予定)
std::vector<Kick> outbox(LedgerTx& tx);
//提供者の側に決着していない実行が有り得るもの
std::vector<Kick> unresolved(LedgerTx& tx);
//同じ判断の全部の版 (古い順)
std::vector<Decision> versions(LedgerTx& tx, const std::string& decision_id);
std::vector<Decision> open_decisions(LedgerTx& tx);

//進行中の work (tenant, project, task)
std::optional<std::string> work_of_task(LedgerTx& tx, const std::string& tenant, const std::string& project, const std::string& task);
std::optional<std::string> run_of_start(LedgerTx& tx, const std::string& tenant, const std::string& project, const std::string& flow, const std::string& start_key);

//固定した定義と宣言。中身のダイジェストで引き、書き換えない
void keep_flow(LedgerTx& tx, const FlowDefinition& flow);
std::optional<Json> flow_json(LedgerTx& tx, const std::string& digest);
void keep_catalog(LedgerTx& tx, const Catalog& catalog);
std::vector<Json> catalogs(LedgerTx& tx);

//work の公開の証跡 (まだ無ければ対象だけの空の束)
PublicationBundle evidence(LedgerTx& tx, const Work& work);
void save_evidence(LedgerTx& tx, const PublicationBundle& bundle);

//受けた知らせ。body は受領の内容と扱い
struct InboxEvent {
	std::string tenant;
	std::string reporter;
	std::string event_id;
	std::string kick;
	std::int64_t attempt = 1;
	std::string execution;
	std::int64_t seq = 1;
	std::string digest;	//内容 (要求ごとに変わる ctx を除く)
	std::string receipt;
	std::int64_t received_at = 0;
};
struct KnownEvent {
	std::string digest;
	std::string receipt;
};
std::optional<KnownEvent> event_by_id(LedgerTx& tx, const std::string& tenant, const std::string& reporter, const std::string& event_id);
std::optional<KnownEvent> event_by_seq(LedgerTx& tx, const std::string& kick, std::int64_t attempt, const std::string& execution, std::int64_t seq);
void save_event(LedgerTx& tx, const InboxEvent& event);
//kick について受けた seq (昇順ではない)
std::vector<std::int64_t> event_seqs(LedgerTx& tx, const std::string& kick);

} // namespace concordia::ana::ledger
