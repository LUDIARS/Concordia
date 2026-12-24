// Domain: governance
// 確認 (develop に入った変更を人が動かして確かめる) の台帳 (P7f)。TS 版の次の写し:
//   - src/db/confirm-runs-repo.ts (confirm_runs の読み書き。1 PR に 1 行で、同じ merge を何度見ても 1 行)
//   - src/inbox/read-model.ts の confirmPendingItems (確認待ちの要約。管制カード「確認待ち」の本文)
// 表は TS 版と同じ DDL (schema.ts と taskflow-v3-instructions.ts の actio_task_ref の追加) で、
// 無ければ作り、あれば列を確かめる (決定 10)。時刻はミリ秒 (TS 版の Date.now())。
#pragma once
#include "control_cards/card.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::release {

//TS 版 ConfirmRunRow (status は pending | confirming | confirmed | rejected | failed)
struct ConfirmRun {
	std::string id;
	std::string repo_origin;
	std::string repo_name;
	std::optional<std::string> service_code;
	std::int64_t pr_number = 0;
	std::string pr_title;
	std::optional<std::string> pr_url;
	std::optional<std::string> develop_sha;
	std::optional<std::string> start_approved_by;
	std::optional<std::string> promotion_approved_by;
	std::string status;
	std::optional<std::int64_t> memoria_task_id;
	std::optional<std::string> error;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
	std::optional<std::string> actio_task_ref;
};

//TS 版の SELECT * と同じ鍵の順 (新しく作った表の列の順)
lapilli::Json confirm_run_json(const ConfirmRun& run);

class ConfirmSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//無ければ TS 版と同じ DDL で作り、actio_task_ref が無ければ足す。列が足りなければ ConfirmSchemaError
void ensure_confirm_schema(lapilli::sqlite::Database& db);

struct CreateConfirmRunInput {
	std::string repo_origin;
	std::string repo_name;
	std::optional<std::string> service_code;
	std::int64_t pr_number = 0;
	std::string pr_title;
	std::optional<std::string> pr_url;
	std::optional<std::string> develop_sha;
};

//error の扱い (TS 版 setStatus の第 3 引数: undefined は今の値のまま)
struct ErrorUpdate {
	bool keep = true;
	std::optional<std::string> value;
	static ErrorUpdate unchanged() { return {}; }
	static ErrorUpdate set(std::optional<std::string> value) { return {false, std::move(value)}; }
};

//接続 1 本を mutex で守る (HTTP・作業の列・見回りの糸から呼ぶ)
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: now_ms と new_id は鍵の中で呼ぶので、そこから呼び返さない
class ConfirmRunsRepository {
public:
	//ensure_confirm_schema を済ませた接続を渡す。now_ms と new_id はテストで差し替える
	ConfirmRunsRepository(lapilli::sqlite::Database db, std::function<std::int64_t()> now_ms, std::function<std::string()> new_id);

	struct Created {
		ConfirmRun row;
		bool created = false;
	};
	//既にあれば作らず既存を返す (TS 版 createIfAbsent)
	Created create_if_absent(const CreateConfirmRunInput& input);
	std::optional<ConfirmRun> find(const std::string& id);
	std::optional<ConfirmRun> find_by_pr(const std::string& repo_origin, std::int64_t pr_number);
	//未決着 (pending / confirming) を古い順
	std::vector<ConfirmRun> list_open();
	std::vector<ConfirmRun> list_open_for_service(const std::string& service_code);
	std::vector<ConfirmRun> list_recent(std::int64_t limit = 100);
	std::optional<ConfirmRun> set_status(const std::string& id, const std::string& status, const ErrorUpdate& error);
	void set_actio_task_reference(const std::string& id, const std::string& reference);
	void set_develop_sha(const std::string& id, const std::optional<std::string>& sha);
	//確認の開始者を記録し、昇格の承認者を消す
	void set_start_approval(const std::string& id, const std::string& principal);
	void set_promotion_approval(const std::string& id, const std::string& principal);

private:
	std::vector<ConfirmRun> query_locked(const std::string& sql, const std::vector<lapilli::Json>& args);
	std::optional<ConfirmRun> find_locked(const std::string& id);
	void exec_locked(const std::string& sql, const std::vector<lapilli::Json>& args);

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::function<std::int64_t()> now_ms_;
	std::function<std::string()> new_id_;
};

// ---- 管制カード「確認待ち」(出所 confirm-pending) ----

inline constexpr const char* kConfirmPendingSource = "confirm-pending";

//TS 版 confirmPendingItems の要約 (120 文字で切る): "起動承認待ち: origin#n title" / "昇格承認待ち: ..."
std::string confirm_pending_summary(const ConfirmRun& run);
//未決着の確認からカードを作る (鍵は confirm-pending:<id>、TS 版 control-cards/sources.ts の fromInbox と同じ形)。
//link は TS 版の /inbox (C++ 版には無い画面) の代わりに /v1/confirm
std::vector<control_cards::CardSourceItem> confirm_pending_cards(const std::vector<ConfirmRun>& open);

} // namespace concordia::release
