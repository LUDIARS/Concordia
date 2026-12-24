// Domain: governance
// PR のキュー (TS 版 src/pr/queue.ts) と、その Markdown (TS 版 src/pr/render.ts)、PR キューのチャンネルに置く本文
// (TS 版 src/api/chat-read-models.ts の getPrQueueSnapshot・truncateForDiscord) の写し。
//   - バケット: approved → マージ可、reviewing / changes_requested → 進行中、ほか → レビュー待ち
//   - 並び: マージ可 → 進行中 → レビュー待ち、同じ中では CI の失敗が先、次に更新の新しい順 (安定な並べ替え)
//   - 文字数は TS 版と同じく UTF-16 の単位で数える (題名の 80 字・チャンネルの 2000 字)
#pragma once
#include "pr/records.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::pr {

enum class Bucket { ready, needs_review, in_progress };
Bucket bucket_of(const std::string& review_state);
const char* bucket_name(Bucket bucket);

struct PrQueue {
	std::int64_t generated_at = 0;
	std::vector<PrRecord> ready;
	std::vector<PrRecord> needs_review;
	std::vector<PrRecord> in_progress;
	std::vector<PrRecord> merged_recent;
	std::vector<PrRecord> queue;	//active を対応の優先順に
};

//TS 版 buildPrQueue (generated_at は now_sec)
PrQueue build_queue(PrRecordsRepository& repo, std::int64_t now_sec, std::int64_t merged_recent_limit = 10);
//TS 版の GET /v1/prs の repo / author の絞り込み (空なら絞らない)。数は絞った後で数え直す
PrQueue filter_queue(const PrQueue& queue, const std::string& repo, const std::string& author);
//{ generated_at, counts, grouped, queue }
lapilli::Json queue_json(const PrQueue& queue);

struct RenderOptions {
	std::string heading = "PR Queue";
	std::size_t per_section = 12;
	std::size_t merged_limit = 5;
	bool show_timestamp = true;
	std::size_t all_active_limit = 20;
	//担当のメンション (無ければ nullopt)。最近マージの節には使わない
	std::function<std::optional<std::string>(const PrRecord&)> mention_for;
};

//TS 版 renderPrQueueMarkdown
std::string render_queue_markdown(const PrQueue& queue, const RenderOptions& options = {});

//TS 版 truncateForDiscord (UTF-16 で limit を超えたら "\n...(truncated)" を付けて、半分より後ろの改行で切る)
inline constexpr std::size_t kPrQueueContentLimit = 2000;
std::string truncate_for_discord(const std::string& text, std::size_t limit = kPrQueueContentLimit);

//PR キューのチャンネルの本文 (担当は作成者のセッションのチャンネルへのリンク)。channel_for は作成者ごとに 1 回だけ呼ぶ
std::string queue_channel_content(const PrQueue& queue, const std::function<std::optional<std::string>(const std::string& session_id)>& channel_for);

} // namespace concordia::pr
