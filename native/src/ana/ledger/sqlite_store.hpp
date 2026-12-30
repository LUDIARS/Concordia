// Domain: ana-engine
// 台帳の口の暫定の実装。Horreum の口ができて契約の試験に通ったら差し替える (spec/feature/ana-cc.md の U2)。
// Thread-safety: thread-safe (取引は 1 つずつ)
#pragma once
#include "ana/ledger/store.hpp"

#include <lapilli/sqlite.hpp>

#include <mutex>

namespace concordia::ana {

class SqliteLedgerStore final : public LedgerStore {
public:
	//表を作る。db はこの台帳だけで使う接続
	explicit SqliteLedgerStore(lapilli::sqlite::Database db);
	void transact(const std::function<void(LedgerTx&)>& body) override;

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::ana
