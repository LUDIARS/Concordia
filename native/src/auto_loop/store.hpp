// Domain: auto-loop
// オートループの状態の表 (計画の決定 87)。ループは各自の Nexus が回し、ここは「どの Nexus が、どの作業を持っているか」の正本だけを持つ。
//   nexus_loop_sites    拠点ごとの最後の状況 (受けた本文のまま)
//   nexus_loop_claims   作業 1 つにつき 1 行。いま持っている拠点か、最後の結果
//   nexus_loop_events   日報に数える出来事 (題は持たない)
//   nexus_loop_days・nexus_loop_deliveries  日報を出す日と、送った控え
// TS 版の auto_loop_* の表は読まず、書かない。
// 同じ作業は 1 つの拠点にしか渡さない。結果の分からない作業は、人が空けるまで誰にも渡さない。
// Thread-safety: thread-safe (org::Store が守る)。続けて行う読み書きは 1 つのトランザクションの中。
#pragma once
#include "auto_loop/report.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace concordia::auto_loop {

//報告が途絶えたとみなすまで (観測と同じ)
inline constexpr std::int64_t kSilentAfterMs = 15LL * 60 * 1000;
//終わった作業と日報の出来事を残す日数
inline constexpr std::int64_t kKeepDays = 90;

void ensure_schema(lapilli::sqlite::Database& db);

struct SiteLoop {
	std::string site_id;
	LoopReport report;
	std::int64_t received_at = 0;
	[[nodiscard]] bool fresh(std::int64_t now_ms) const { return now_ms - received_at <= kSilentAfterMs; }
};

struct Claim {
	std::string reference;
	std::string project;
	std::string task_version;
	std::string site_id;
	std::string claim_id;
	std::optional<std::string> card_id;
	std::string state;	//held・unknown (結果が分からない)・released (人が空けた)・Outcome の名前
	std::int64_t claimed_at = 0;
	std::int64_t updated_at = 0;
};

//取れなかった理由。取れたら None
enum class Refusal {
	None,
	LoopNotRunning,	//その拠点から「動いている」という状況が 15 分以内に届いていない
	Held,	//ほかの届け出が持っている
	ResultUnknown,	//前に持っていた拠点の結果が分からない。人が空けるまで渡さない
	AlreadyFinished,	//同じ中身のまま、もう終わっている
	HeldByConcordia,	//依頼窓口・起動の提案・ナレッジフローなどが受け持っている
	ApprovalUsed,	//承認のカードを、もう使った
	ClaimIdReused,	//同じ届け出 ID を、別の作業に使った
};
std::string_view name_of(Refusal value);

struct Delivery {
	std::string channel_id;
	std::int64_t started_at = 0;
	std::optional<std::string> message_id;
};

class Store {
public:
	Store(lapilli::sqlite::Database db, org::Clock clock);
	[[nodiscard]] const org::Clock& clock() const { return clock_; }

	// ---- 状況 ----
	//拠点の状況を置き換え、持っている作業の一覧と突き合わせる。Cc では持っていない届け出の ID を返す (その拠点は止めて人に聞く)
	std::vector<std::string> put_report(const std::string& site_id, std::string_view body, const LoopReport& report);
	std::vector<SiteLoop> sites();	//拠点 ID の順

	// ---- 作業を取る ----
	//同じ拠点の同じ届け出は、何度送っても同じ答え。承認の中身は呼ぶ側が確かめておく
	Refusal claim(const std::string& site_id, const ClaimRequest& request);
	struct Finished {
		std::size_t recorded = 0;
		std::vector<std::string> not_held;	//持っていない届け出
	};
	Finished finish(const std::string& site_id, const std::vector<ClaimResult>& results);
	std::vector<Claim> open_claims();	//held と unknown。取った順

	enum class Release { Released, NotFound, StillHeld };
	//人が、結果の分からない作業を空ける。動いている拠点が持っている作業は空けない
	Release release(const std::string& site_id, const std::string& claim_id);
	//失効した拠点。状況を消し、持っていた作業は結果が分からないとする
	void forget(const std::string& site_id);
	std::int64_t sweep();

	// ---- 日報 ----
	//日付ごと・プロジェクトごとの出来事の件数
	using DayCounts = std::map<std::string, std::map<std::string, std::int64_t>>;
	std::vector<std::string> report_dates(const std::string& before);	//まだ送っていない日
	DayCounts day(const std::string& date);
	std::optional<Delivery> delivery(const std::string& key);
	bool reserve_delivery(const std::string& key, const std::string& channel_id);
	bool retry_delivery(const std::string& key, std::int64_t previous_start);
	void delivered(const std::string& key, const std::string& message_id);

private:
	void event(org::Tx& tx, const std::string& project, const std::string& reference, std::string_view kind) const;
	void mark(org::Tx& tx, const Claim& claim, std::string_view state) const;
	org::Store store_;
	org::Clock clock_;
};

} // namespace concordia::auto_loop
