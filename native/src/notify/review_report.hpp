// Domain: chat-platforms
// 審査レポートの文書と配送 (計画の決定 46、P7j)。TS 版の次の写し:
//   - src/discord/test-forum-report.ts (reviewDocuments: PR 本文・審査履歴の各記録 (無ければ取得状況と各チェック)・審査結果の文書)
//   - src/discord/test-forum-report-legacy-keys.ts (2026-09-12 版の footer 受領印の鍵。表示には使わない)
//   - src/discord/test-forum-report-delivery.ts (投稿への分け方と、配送済みでないものだけを送る)
//   - src/discord/test-forum-report-receipts.ts (受領の照合: 台帳が正本、応答を失った pending はスレッドの履歴の Bot の投稿と本文・添付の全文で照合)
// 文書の同一性は内部の鍵 (sha256) が持ち、表示の文言を直しても配送済みの文書を送り直さない。投稿には受領印もハッシュも出さない。
// 鍵は TS 版と同じ JSON.stringify の並びから作るので、TS 版が配送した文書を C++ 版がもう一度送ることはない。
#pragma once
#include "notify/test_forum.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace concordia::notify {

struct ReviewDocument {
	std::string key;	//配送の同一性 (内部のみ)
	std::vector<std::string> legacy_message_keys;
	std::string title;
	std::string text;
	std::string file_stem;	//添付のファイル名 (拡張子なし、ASCII)
};
std::vector<ReviewDocument> review_documents(const TestForumCandidate& candidate);

struct ReportAttachment {
	std::string name;
	std::string text;
};
struct ReviewReportMessage {
	std::string key;
	std::vector<std::string> legacy_keys;
	std::string content;
	std::optional<ReportAttachment> attachment;
};
//1,500 (UTF-16 の単位) を超える本文は 1,200 のプレビューにし、全文を UTF-8 のテキストで添付する
std::vector<ReviewReportMessage> report_messages(const std::vector<ReviewDocument>& documents);

//---- 受領 ----
struct ReportReceipt {
	std::string key;
	std::string state;	//pending | delivered
	std::optional<std::string> message_id;
	std::int64_t attempted_at_ms = 0;
};

struct ThreadReportAttachment {
	std::string name;
	std::int64_t size = 0;	//Discord の報告するバイト数
	std::function<std::string()> read_text;	//照合が要るときだけ読む。読めなければ投げる
};
struct ThreadReportPost {
	std::string id;
	std::int64_t created_at_ms = 0;
	std::string content;
	std::vector<ThreadReportAttachment> attachments;
	std::optional<std::string> legacy_receipt_key;
};

//スレッド 1 本の台帳 (TS 版 ThreadReceiptLedger)
struct ThreadReceiptLedger {
	std::function<std::vector<ReportReceipt>()> list;
	std::function<bool()> legacy_imported;
	std::function<void(const std::vector<std::string>&)> import_legacy;
	std::function<void(const std::string&, std::int64_t)> mark_pending;
	std::function<void(const std::string&, const std::optional<std::string>&)> mark_delivered;
	std::function<void(const std::string&)> forget;
};

inline constexpr std::int64_t kReceiptClockSkewMs = 2 * 60 * 1000;
//照合に読む履歴の始まり。nullopt は読まなくてよい (旧受領印を取り込んでいないスレッドは全履歴 = 0)
std::optional<std::int64_t> receipt_history_window(const std::vector<ReportReceipt>& receipts, bool legacy_imported);
//配送済みの鍵 (history が nullopt なら台帳の delivered だけ)
std::set<std::string> settle_receipts(const std::vector<ReviewReportMessage>& messages, const std::vector<ReportReceipt>& receipts, bool legacy_imported,
	const std::optional<std::vector<ThreadReportPost>>& history, const ThreadReceiptLedger& ledger);

//配送の口 (TS 版 ReviewReportDelivery)。read_receipts は何かを送る前に読み終える (読めないのは空の履歴ではない)
struct ReviewReportDelivery {
	std::function<std::set<std::string>(const std::vector<ReviewReportMessage>&)> read_receipts;
	std::function<void(const ReviewReportMessage&)> send;
};
void deliver_review_documents(const std::vector<ReviewDocument>& documents, const ReviewReportDelivery& delivery);

} // namespace concordia::notify
