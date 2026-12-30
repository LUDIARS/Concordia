// Domain: nexus-intake
// 各自の Nexus が報告する作業 (計画の決定 71「自分だけと組織全体と。Nexusから報告もらって出す感じ。」)。本文の読み取りと表 nexus_work_items。
//   - 受けるのは、誰が (拠点)・どのプロジェクトで・何の作業を (短い題)・どの状態か、だけ。会話の本文・コマンド・枝・道・ホスト名の欄は無い
//   - 同じ作業は revision が今より小さい報告を捨てる。complete の報告に無い、終わっていない作業は外す
// 表は C++ 版だけの表。時刻は epoch ms。どこまで見せるかは work_view が決める。
// Thread-safety: WorkStore は thread-safe (org::Store が 1 本にする)。parse_work_report は状態を持たない。
#pragma once
#include "nexus/report_body.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

inline constexpr std::int64_t kDefaultWorkDays = 14;
inline constexpr std::size_t kWorkTitleChars = 80;

struct WorkItem {
	std::string work_id;
	std::int64_t revision = 0;
	std::optional<std::string> run_id;
	std::optional<std::string> project_key;
	std::string title;
	std::string state;	//active / waiting / blocked / done / stopped
	std::optional<std::int64_t> started_at;
	std::int64_t updated_at = 0;
};

struct WorkReport {
	bool complete = false;
	std::vector<WorkItem> items;
};

Parsed<WorkReport> parse_work_report(std::string_view text, std::int64_t now_ms);

struct WorkRow {
	std::string site_id;
	WorkItem item;
	std::int64_t received_at = 0;
};
//done と stopped。もう変わらない
bool is_finished(const std::string& state);

class WorkStore {
public:
	struct ApplyResult {
		std::size_t accepted = 0;
		std::size_t ignored = 0;	//revision が今より古い
		std::size_t removed = 0;	//complete の一覧に無かった
	};

	//表が無ければ作る。keep_days は最後に受けてから見せて残す日数
	WorkStore(lapilli::sqlite::Database db, std::int64_t keep_days);

	ApplyResult apply(const std::string& site_id, const WorkReport& report, std::int64_t now_ms);
	//残っている作業 (変わった時刻の新しい順、同じ時刻は拠点・作業 ID の順)
	std::vector<WorkRow> rows(std::int64_t now_ms);
	//保存期間を過ぎた作業を消す。消した件数
	std::int64_t sweep(std::int64_t now_ms);
	//失効した拠点の作業を消す
	std::int64_t forget(const std::string& site_id);

private:
	org::Store store_;
	std::int64_t keep_ms_;
};

} // namespace concordia::nexus
