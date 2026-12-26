// Domain: chat-platforms
// 審査レポートを審査の掲示のスレッドへ届ける Discord 側 (計画の決定 46、P7j)。TS 版 src/discord/test-forum-report-thread.ts の写し。
// 受領は Cc の台帳 (review_report_receipts) が正本で、投稿には受領印もハッシュも出さない。本文・添付からのメンションは常に止める
// (allowed_mentions は空)。応答を失った送り直しは Discord の nonce (鍵の先頭 24 文字、enforce_nonce) でも束ねる。
// 照合に読むのはこの Bot の投稿だけ (人の投稿で受領を偽れない)。旧版の footer「Revisor report • <鍵>」は取り込みのためだけに読む。
// TS 版との違い: discord.js の代わりに REST (メッセージの一覧は 100 件ずつ、添付は multipart)。添付の読み取りは Discord の添付の
// URL (cdn.discordapp.com / media.discordapp.net の https) だけで、15 秒で打ち切る。
#pragma once
#include "notify/discord_rest.hpp"
#include "notify/review_report.hpp"
#include "notify/review_report_receipts.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::notify {

struct ReportThreadAttachment {
	std::string name;
	std::int64_t size = 0;
	std::string url;
};
struct ReportThreadMessage {
	std::string id;
	std::int64_t created_at_ms = 0;
	std::string content;
	std::string author_id;
	std::vector<ReportThreadAttachment> attachments;
	std::vector<std::string> footers;	//embeds[].footer.text
};

inline constexpr std::size_t kReportHistoryPageSize = 100;

//スレッド 1 本の口 (REST か、試験の偽物)。失敗は投げる
struct ReportThreadPort {
	std::function<std::optional<std::string>()> bot_id;
	//新しい順に最大 100 件 (before より古いもの)
	std::function<std::vector<ReportThreadMessage>(const std::optional<std::string>& before)> fetch_page;
	std::function<std::string(const std::string& url)> read_attachment;
	//メンションしない投稿 (nonce を enforce する)。投稿の ID
	std::function<std::string(const ReviewReportMessage& message, const std::string& nonce)> send;
};

ReportThreadPort rest_report_thread_port(const DiscordRest& rest, const std::string& thread_id);

//TS 版 postReviewDocuments
void post_review_documents(const ReportThreadPort& port, const ThreadReceiptLedger& ledger, const std::vector<ReviewDocument>& documents,
	const std::function<std::int64_t()>& now_ms);

} // namespace concordia::notify
