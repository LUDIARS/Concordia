// Lictor の会話状況リレーの受け口の保存 (sessions / session_events / transcript_logs / session_stats)。
// 表は TS 版 src/db/schema.ts の DDL (sessions は後から足された列 active_repos・team_id・department_id・
// escalation_mode を含む最終形)。無ければ同じ形で作り、あれば要る列を確かめて足りない後付け列だけ足す。
// 接続 1 本を mutex で守る。時刻は epoch 秒 (TS 版と同じ)。WS の接続保持は http/ws_server、
// chat / delegation は持たない。
#pragma once
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::sessions {

struct BindingConflict : std::exception {};

class SessionSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_session_schema(lapilli::sqlite::Database& db);

//sessions の 1 行。metadata / active_repos は JSON 文字列のまま
struct SessionRow {
	std::string id;
	std::string provider;
	std::string repo_path;
	std::optional<std::string> repo_origin;
	std::optional<std::string> branch;
	std::string host;
	std::int64_t started_at = 0;
	std::optional<std::int64_t> ended_at;
	std::string status = "active";
	std::int64_t last_seen_at = 0;
	std::optional<std::string> current_task;
	std::optional<std::string> transcript_path;
	std::optional<std::string> metadata;
	std::int64_t ws_clients = 0;
	std::optional<std::string> target_project;
	std::string active_repos = "[]";
	std::optional<std::string> team_id;
	std::optional<std::string> department_id;
	std::int64_t escalation_mode = 0;
};

struct RegisterSessionInput {
	std::string id;
	std::string provider;
	std::string repo_path;
	std::optional<std::string> repo_origin;
	//外側の nullopt は「送られていない」(既存行では上書きしない)
	std::optional<std::optional<std::string>> branch;
	std::string host;
	std::optional<std::optional<std::string>> transcript_path;
	std::optional<std::string> metadata;	//JSON 文字列
	std::optional<std::optional<std::string>> target_project;
	std::optional<std::string> active_repos;	//JSON 文字列
};

struct RegisterSessionResult {
	SessionRow row;
	bool created = false;
};

//PATCH /v1/sessions/:id の列の書き換え。外側の optional が「書く」、内側の nullopt が NULL
struct SessionPatch {
	std::optional<std::string> current_task;
	std::optional<std::string> branch;
	std::optional<std::string> repo_path;
	std::optional<std::optional<std::string>> repo_origin;
	std::optional<std::optional<std::string>> transcript_path;
	std::optional<std::optional<std::string>> target_project;
	std::optional<std::string> active_repos;	//JSON 文字列
};

struct SessionEventRow {
	std::int64_t id = 0;
	std::int64_t ts = 0;
	std::string kind;
	std::string payload;	//JSON 文字列
};

struct SessionCounts {
	std::int64_t events = 0;
	std::int64_t transcripts = 0;
	std::int64_t stats = 0;
};

class SessionRepository {
public:
	//ensure_session_schema を済ませた接続を渡す
	explicit SessionRepository(lapilli::sqlite::Database db);

	//新規は active で作る。既存のprovider・host・リポジトリ・対象projectは固定。
	//一致時のみ、active でなければ active に戻す (TS 版の再登録)。metadata は新規のときだけ焼く
	RegisterSessionResult register_session(const RegisterSessionInput& input, std::int64_t now_sec);
	std::optional<SessionRow> find(const std::string& id);
	//新しい順 (started_at 降順)。status で絞れる
	std::vector<SessionRow> list(const std::optional<std::string>& status, std::int64_t limit);
	//列の書き換え + last_seen_at。lost なら active に戻す (生きている traffic の証拠、TS 版 reviveIfLost)。
	//行が無ければ nullopt
	std::optional<SessionRow> patch(const std::string& id, const SessionPatch& patch, std::int64_t now_sec);
	//metadata へ浅く混ぜる (値が null のキーは消す)。行が無ければ false
	bool merge_metadata(const std::string& id, const std::string& metadata_json);
	//終了 (status=ended、ended_at=now)。既に ended でも同じ答えを返す。行が無ければ nullopt
	std::optional<SessionRow> end(const std::string& id, std::int64_t now_sec);
	//session-end-done。lost なら ended にする。行が無ければ false
	bool session_end_done(const std::string& id, std::int64_t now_sec);
	//last_seen_at を進める (active のときだけ)。行が無ければ false
	bool touch(const std::string& id, std::int64_t now_sec);
	//WS /ws の接続。ws_clients を 1 増やし last_seen_at を進め、lost なら active へ戻す
	//(TS 版 attachWsServer の登録)。行が無ければ nullopt、あれば増えた後の ws_clients
	std::optional<std::int64_t> ws_connected(const std::string& id, std::int64_t now_sec);
	//WS /ws の切断。ws_clients を 1 減らし (0 未満にしない) last_seen_at を進める。
	//行が無ければ nullopt、あれば減った後の ws_clients
	std::optional<std::int64_t> ws_disconnected(const std::string& id, std::int64_t now_sec);

	//session_events へ 1 件。セッションが無ければ false
	bool append_event(const std::string& session_id, std::int64_t ts, const std::string& kind, const std::string& payload_json);
	//直近の event (新しい順)
	std::vector<SessionEventRow> recent_events(const std::string& session_id, std::int64_t limit);
	//transcript_logs へ 1 件。(session_id, seq) の重複は保存せず false (冪等)。セッションが無ければ nullopt
	std::optional<bool> append_transcript(const std::string& session_id, std::int64_t seq, std::int64_t ts,
		const std::string& kind, const std::string& payload_json);
	//session_stats へ 1 件 (POST /v1/stat/:id)。セッションが無ければ nullopt、あれば行 id
	std::optional<std::int64_t> append_stat(const std::string& session_id, std::int64_t ts, const std::string& payload_json);
	SessionCounts counts(const std::string& session_id);
	//競合確認の母集団 (active の全部)
	std::vector<SessionRow> list_active();

private:
	std::optional<SessionRow> find_locked(const std::string& id);
	bool exists_locked(const std::string& id);
	void revive_if_lost_locked(const SessionRow& row, std::int64_t now_sec);

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::sessions
