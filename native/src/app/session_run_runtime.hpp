// Domain: runtime-orchestration
// クラウドのセッションで 1 回だけ動かす台帳の組み立てと寿命 (spec/feature/session-runs.md 第 10 章)。CONCORDIA_SESSION_RUNS=1 のときだけ動く。
// Cc からは起動口を呼ばない。期限切れを当てはめる見回りだけを回す。
// Thread-safety: 作る・connect・start・stop は起動と停止の糸から。つないだ口はどの糸からも呼べる (Ledger が守る)。
#pragma once
#include "config/env.hpp"
#include "http/routes.hpp"
#include "session_runs/ledger.hpp"
#include "shared/periodic.hpp"

#include <lapilli/sqlite.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace concordia::app {

struct SessionRunConfig {
	std::string secret;
	std::filesystem::path epoch_file;
};
//旗が切なら nullopt。要る物が欠ける・DB と同じフォルダを指すときは std::runtime_error。take_secret は環境から読み取って外す
std::optional<SessionRunConfig> read_session_run_config(const config::Env& env, const std::function<std::optional<std::string>(std::string_view)>& take_secret,
	const std::optional<std::string>& db_path);

class SessionRunRuntime {
public:
	SessionRunRuntime(lapilli::sqlite::Database db, SessionRunConfig config, org::Clock clock, std::function<void(const std::string&)> log);
	~SessionRunRuntime() { stop(); }

	//deps.nexus.sites を組み終えた後に 1 度だけ
	void connect(http::RouteDeps& deps);
	//ワーカーの取り次ぎにつなぐ。Runtime より長く持たない
	session_runs::Ledger& ledger() { return ledger_; }
	void start() { sweeper_.start(); }
	void stop() { sweeper_.stop(); }

private:
	std::function<void(const std::string&)> log_;
	session_runs::Ledger ledger_;
	shared::Periodic sweeper_;
};

} // namespace concordia::app
