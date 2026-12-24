// Domain: runtime-orchestration
// 保存期間の掃除と DB の手入れの組み立てと寿命 (計画の決定 47、P7k)。人ごとの個人データの口 (/v1/privacy) も同じ接続と鍵を使う
#pragma once
#include "retention/policy.hpp"
#include "shared/periodic.hpp"

#include <lapilli/sqlite.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace concordia::app {

struct RetentionRuntimeDeps {
	std::string db_path;
	lapilli::sqlite::OpenOptions db_options;
	bool sweep = false;	//CONCORDIA_RETENTION=1: 掃除・WAL の見張り・空き領域の点検を回す
	retention::RetentionPolicy policy;
	std::function<void(const std::string&)> log;
};

//Thread-safety: thread-compatible (作る・start・stop は持ち主の 1 本の糸から。db の接続は mutex を取ってから使う)。再入: 掃除の中から stop を呼ばない (自分の糸を待つ)
class RetentionRuntime {
public:
	//表を整える。DB の失敗は例外
	explicit RetentionRuntime(RetentionRuntimeDeps deps);
	~RetentionRuntime() { stop(); }
	RetentionRuntime(const RetentionRuntime&) = delete;
	RetentionRuntime& operator=(const RetentionRuntime&) = delete;

	lapilli::sqlite::Database& db() { return db_; }
	std::mutex& mutex() { return mutex_; }

	void start();
	void stop();

private:
	lapilli::sqlite::Database db_;
	std::mutex mutex_;	//db_ を使う間だけ取る
	std::unique_ptr<shared::Periodic> sweep_;
	std::unique_ptr<shared::Periodic> wal_guard_;
	std::unique_ptr<shared::Periodic> vacuum_check_;
};

} // namespace concordia::app
