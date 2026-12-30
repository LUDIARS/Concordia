// Domain: chat-platforms
// 審査レポートの配送の受領の台帳 (計画の決定 46、P7j)。TS 版 src/db/discord-review-report-receipts-repo.ts の写し。
// 表は TS 版と同じ discord_review_report_receipts・discord_review_report_threads (移行 107)。無ければ同じ文で作り、あれば列を確かめる
// (足りなければ起動しない)。受領印を投稿に出さないので、配送済みかどうかは Cc の台帳が正本。
// pending は送信を始めたが応答で確かめられていない行で、次の配送の前にスレッドの履歴と照らす。scope は本社の ""。
// Thread-safety: thread-safe (書き込みは 1 本の mutex で順に行う)
#pragma once
#include "notify/review_report.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::notify {

class ReviewReportSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_review_report_schema(lapilli::sqlite::Database& db);

class ReviewReportReceiptRepository {
public:
	//now_ms は delivered の attempted_at と取り込みの時刻 (ミリ秒)。空なら今の時刻
	ReviewReportReceiptRepository(lapilli::sqlite::Database db, std::string scope = "", std::function<std::int64_t()> now_ms = {});

	std::vector<ReportReceipt> list(const std::string& thread_id);
	bool has_imported_legacy_receipts(const std::string& thread_id);
	//旧受領印で配送済みと確かめた鍵と、取り込みの完了を 1 つの transaction で書く
	void import_legacy_receipts(const std::string& thread_id, const std::vector<std::string>& report_keys);
	//送る直前の記録。配送済みの行は pending へ戻さない
	void mark_pending(const std::string& thread_id, const std::string& report_key, std::int64_t attempted_at_ms);
	void mark_delivered(const std::string& thread_id, const std::string& report_key, const std::optional<std::string>& message_id);
	//届いていないと照らせた pending を捨てる (配送済みは消さない)
	void forget_pending(const std::string& thread_id, const std::string& report_key);

	//スレッド 1 本の台帳の口
	ThreadReceiptLedger ledger(const std::string& thread_id);

private:
	void insert_delivered(const std::string& thread_id, const std::string& report_key, const std::optional<std::string>& message_id, std::int64_t at);
	lapilli::sqlite::Database db_;
	std::string scope_;
	std::function<std::int64_t()> now_ms_;
	std::recursive_mutex mutex_;
};

} // namespace concordia::notify
