// Domain: auto-loop
// オートループの選び方 (TS 版 src/auto-loop/{policy,scope-policy,stampede-policy,effective-state}.ts の写し。計画の決定 82)。
//   - 普段: 未着手で、プロジェクトかカテゴリが入の作業を、優先度 → 作成の古い順
//   - 突撃 (スタンピード): 切り替えに関わらず、未着手で未割り当ての作業を作成の新しい順。枠は 5
// TS 版との違い: 作成の時刻が読めない作業は、普段の並びでも同じ優先度の最後に置く (TS 版は比べ方が決まらず、並びが不定だった)。
// Thread-safety: 純関数だけ。
#pragma once
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::auto_loop {

inline constexpr int kDefaultLimit = 3;
inline constexpr int kStampedeLimit = 5;	//CC-AL-INV-11
inline constexpr int kCardLimit = 5;	//同時に待つ判断カード (CC-AL-INV-12)
inline constexpr int kInspectAhead = 5;	//1 回の巡回で新しく点検する件数
inline constexpr const char* kReportTime = "04:00";

struct Candidate {
	std::string project;	//Cc のプロジェクトのコード
	std::string reference;	//actio:<id>
	std::string title;
	std::string status;	//pending・delegated・done・cancelled
	std::optional<std::string> priority;
	std::string created_at;
	std::optional<std::string> category;	//カンマ区切り
	bool assigned = false;
};

using Labels = std::set<std::string>;

//カンマ区切りのラベルを、前後の空白を落として重なり無しで
std::vector<std::string> category_labels(const std::optional<std::string>& category);
//1 つのラベルとして使えるか。使えなければ nullopt
std::optional<std::string> category_label(std::string_view value);
bool is_target(const std::string& project, const std::optional<std::string>& category, const Labels& projects, const Labels& categories);

std::vector<Candidate> order_candidates(const std::vector<Candidate>& candidates, const Labels& projects, const Labels& categories);
std::vector<Candidate> order_stampede(const std::vector<Candidate>& candidates);

int loop_limit(bool stampede, int configured);
//設定の値 (auto_loop.max_concurrency) から普段の上限
int configured_limit(const std::optional<std::string>& raw);
bool can_reserve(std::int64_t limit, std::int64_t reserved);

//作業の中身の要約値 (TS 版 actioTaskRevision)。題名・本文・優先度のどれかが変われば変わる
std::string task_revision(const std::string& title, const std::string& body, const std::optional<std::string>& priority);
//4:00 (日本時間) 区切りの業務日
std::string business_date(std::int64_t now_ms);

//巡回しているかと、作業を渡せない理由。個人契約と使用量は Nexus の側で見るので、ここには無い
struct StopReason {
	std::string code;
	std::string text;
};
struct EffectiveInput {
	bool enabled = false;	//旗
	bool running = false;	//巡回の糸
	bool has_taker = false;	//作業を受け取れる Nexus がいるか
};
struct EffectiveState {
	bool running = false;
	std::vector<StopReason> reasons;
};
EffectiveState effective_state(const EffectiveInput& input);

} // namespace concordia::auto_loop
