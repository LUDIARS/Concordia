// Domain: ana-engine
// 台帳の永続化の口 (W03)。記録・一意の札・履歴・担当の世代だけを扱い、業務の規則を持たない。
// D18 の保存先 (Horreum 経由の PostgreSQL か KVS) に差し替えられるように狭くしてある。実装が守ること:
//   - transact の中の読み書きは直列化でき、全部残るか全部残らない。例外で抜けたら何も残さない
//   - 一意の札は同時に 1 つの記録だけが持つ。別の記録が持っていれば UniqueConflict
//   - 保存できたか分からないときは例外を投げる (成功を返さない)
// 契約の試験は native/tests/ana/ledger_store_test.cpp。新しい実装はこれに通してから使う。
#pragma once
#include "ana/contract/primitives.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace concordia::ana {

class UniqueConflict : public std::runtime_error {
public:
	UniqueConflict(std::string scope, std::string owner) : std::runtime_error("ana ledger: unique conflict: " + scope), scope_(std::move(scope)), owner_(std::move(owner)) {}
	[[nodiscard]] const std::string& scope() const { return scope_; }
	//札を持っている記録の id
	[[nodiscard]] const std::string& owner() const { return owner_; }

private:
	std::string scope_;
	std::string owner_;
};

//記録を引くための鍵。保存のたびに全部を渡す (前の鍵は置き換わる)
struct RecordKeys {
	using Key = std::pair<std::string, std::string>;	//範囲の名前と値
	std::vector<Key> unique;
	std::vector<Key> lookup;
};

//追記だけの履歴。表示・監査・計測に使う
struct HistoryEntry {
	std::int64_t seq = 0;	//追記で決まる
	std::int64_t at = 0;
	std::string run;
	std::string kind;
	Json body = Json::object();
};

//実行の担当。世代が進んだら、前の担当の更新は受けない
struct Lease {
	std::int64_t generation = 0;
	std::string owner;
};

class LedgerTx {
public:
	virtual ~LedgerTx() = default;
	virtual std::optional<Json> load(std::string_view kind, std::string_view id) = 0;
	virtual void save(std::string_view kind, std::string_view id, const Json& body, const RecordKeys& keys) = 0;
	//lookup の値が一致する記録を、作った順に
	virtual std::vector<Json> find(std::string_view kind, std::string_view scope, std::string_view value) = 0;
	//新しい順
	virtual std::vector<Json> recent(std::string_view kind, std::int64_t limit) = 0;
	//一意の札を持つ記録の id
	virtual std::optional<std::string> owner(std::string_view scope, std::string_view value) = 0;
	virtual void append(const HistoryEntry& entry) = 0;
	//古い順。run が空なら全部
	virtual std::vector<HistoryEntry> history(std::string_view run, std::int64_t after_seq, std::int64_t limit) = 0;
	//種類ごとの件数 (since 以後)
	virtual std::vector<std::pair<std::string, std::int64_t>> history_counts(std::int64_t since) = 0;
	virtual Lease lease() = 0;
	virtual void set_lease(const Lease& lease) = 0;
};

class LedgerStore {
public:
	virtual ~LedgerStore() = default;
	//複数の糸から呼ばれてよい。body の中から transact を呼ばない
	virtual void transact(const std::function<void(LedgerTx&)>& body) = 0;
};

} // namespace concordia::ana
