// Domain: gen5-flow
// Gen5 の状態が読む DB の源 (TS 版 adapters/signal-source.ts、management/repository.ts、
// conflux/merge-return-repository.ts、db/project-codes-repo.ts の読み取りだけを写す)。
// 読むだけの接続を自分で持つ (lapilli::sqlite の Database は 1 スレッドで使うので、管制カードとは分ける)。
#pragma once
#include "gen5/status_service.hpp"

#include <lapilli/sqlite.hpp>

#include <mutex>
#include <string>

namespace concordia::gen5 {

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class SqliteGen5Store final : public ProjectRegistry, public SignalSource {
public:
	explicit SqliteGen5Store(lapilli::sqlite::Database db);

	//project_codes。表が無ければ登録なし (C++ 版が作った新しい DB)。それ以外の失敗は throw
	std::vector<ProjectCodeCandidate> list() const override;
	//management_events の (source, kind) ごとの最後の 1 件と、受付台帳の最後の記録。読めなければ throw
	std::vector<Signal> signals(const std::string& project_code, const std::vector<ProjectCodeCandidate>& registered) const override;

	std::vector<std::string> event_project_codes() const;
	std::vector<Signal> latest_events_by_source_kind(const std::vector<std::string>& projects) const;
	std::optional<MergeReturnFact> latest_merge_return(const std::string& project_code, bool queued_only) const;

private:
	mutable std::mutex mutex_;
	mutable lapilli::sqlite::Database db_;
};

} // namespace concordia::gen5
