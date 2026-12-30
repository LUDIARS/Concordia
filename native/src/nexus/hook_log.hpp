// Domain: nexus-intake
// 各自の Nexus から受けたフックの記録 (計画の決定 71「Hookのログは見れるように。ただ直近の管理はNexusかな」)。本文の読み取りと表 nexus_hook_events。
//   - 受けるのは、フックの名前・道具の種類・許可か拒否か・理由の決まった語・時刻・走行 ID・プロジェクトだけ
//   - コマンドの文・ファイルの道と中身・会話の欄は無い (知らない鍵は断る)。名前の欄も英数字と _ - だけなので、文や道は入らない
//   - 同じ拠点の同じ eventId は 1 度だけ残す (再送は捨てる)。保存期間を過ぎた物は受けず、見せず、掃除で消す
// 表は C++ 版だけの表。TS 版の harness_session_audit は生のコマンドを持つので、読まず書かない。時刻は epoch ms。
// Thread-safety: HookLogStore は thread-safe (org::Store が 1 本にする)。parse_hook_report は状態を持たない。
#pragma once
#include "nexus/report_body.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

inline constexpr std::int64_t kDefaultHookLogDays = 30;

struct HookEvent {
	std::string event_id;
	std::string run_id;
	std::string hook;	//gate・PreToolUse など
	std::string event;	//inject / gate / block / start_prompt / override
	std::string decision;	//allow / deny / warn
	std::optional<std::string> tool;	//道具の種類 (Bash・Edit など)
	std::optional<std::string> reason_code;	//理由の決まった語 (no-main-push など)
	std::optional<std::string> project_key;
	std::int64_t occurred_at = 0;
	std::int64_t duration_ms = 0;
};

Parsed<std::vector<HookEvent>> parse_hook_report(std::string_view text, std::int64_t now_ms);

struct HookQuery {
	std::optional<std::vector<std::string>> sites;	//nullopt は全部
	std::optional<std::string> run_id;
	std::optional<std::string> decision;
	std::optional<std::string> event;
	std::int64_t limit = 100;
};

class HookLogStore {
public:
	using Json = lapilli::json::Json;
	struct ApplyResult {
		std::size_t accepted = 0;
		std::size_t ignored = 0;	//再送と、保存期間を過ぎた物
	};

	//表が無ければ作る。keep_days は保存期間 (起きた時刻から)
	HookLogStore(lapilli::sqlite::Database db, std::int64_t keep_days);

	ApplyResult apply(const std::string& site_id, const std::vector<HookEvent>& events, std::int64_t now_ms);
	//起きた時刻の新しい順。行は TS 版の HarnessAuditRow と同じ鍵 (持たない action・repo・reason は空) に site_id を足した物
	std::vector<Json> recent(const HookQuery& query, std::int64_t now_ms);
	//{decision, count} の並び。TS 版と同じく絞り込みに関わらず数えるが、見せてよい拠点の分だけ
	std::vector<Json> summary(const std::optional<std::vector<std::string>>& sites, std::int64_t now_ms);
	//保存期間を過ぎた行を消す。消した件数
	std::int64_t sweep(std::int64_t now_ms);

private:
	[[nodiscard]] std::int64_t cutoff(std::int64_t now_ms) const;
	org::Store store_;
	std::int64_t keep_days_;
};

} // namespace concordia::nexus
