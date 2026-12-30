// Domain: testing-traffic
// 試験の占有 (service_test_claims) の台帳と、宣言の開け閉め (P7f)。TS 版の次の写し:
//   - src/db/testing-claims-repo.ts (宣言・解放・一覧。1 時間より古い未解放の宣言は放置とみなして数えない)
//   - src/testing/claim-lifecycle.ts (宣言の開け閉めを 1 か所で行う。TS 版は開け閉めのイベントを出し、宣言したセッションの
//     チャンネルへ投稿した (platform/operational-claim.ts)。C++ 版の Cc にはセッションが無いので、開いた・閉じた宣言を返すだけ)
//   - src/api/testing.ts の交通整備の文 (同じサービスを別の宣言者がテスト中のときの警告)
// 宣言は強制の錠ではなく一報 (advisory)。ぶつかっても宣言は通し、見えるようにするのが目的。
// TS 版はぶつかったとき両方のセッションへ警告を inject したが、C++ 版の Cc にはセッションが無いので、
// 管制カード (出所 testing-conflict、鍵は testing-conflict:<サービス>) と Discord の管制チャンネルの知らせに変える (計画の決定 36・42)。
// 表は TS 版と同じ DDL で、無ければ作り、あれば列を確かめる (決定 10)。
// チェックアウトの錠 (checkouts/lock) は list_active_claims でこの表を読む。
#pragma once
#include "control_cards/card.hpp"

#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::checkouts {

//TS 版 TestClaimRow
struct TestClaim {
	std::int64_t id = 0;
	std::string service;
	std::string session_id;
	std::optional<std::string> branch;
	std::string note;
	std::int64_t started_at = 0;
	std::optional<std::int64_t> released_at;
};

//これより古い未解放の宣言は放置とみなす (秒)
inline constexpr std::int64_t kTestClaimTtlSec = 60 * 60;

lapilli::Json claim_json(const TestClaim& claim);

class ClaimsSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

//無ければ TS 版と同じ DDL で作る。あれば列を確かめ、足りなければ ClaimsSchemaError
void ensure_claims_schema(lapilli::sqlite::Database& db);

//生きている宣言 (TS 版 listActive)。表が無ければ nullopt (読めない)
std::optional<std::vector<TestClaim>> list_active_claims(lapilli::sqlite::Database& db, std::int64_t now_sec);

struct ClaimResult {
	TestClaim claim;
	std::vector<TestClaim> conflicts;
	//同じ宣言者が同じサービスで持っていた生きている宣言 (上書きで閉じた)
	std::vector<TestClaim> replaced;
};

//接続 1 本を mutex で守る (HTTP の糸・見回りの糸から呼ぶ)
//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class ClaimsRepository {
public:
	//ensure_claims_schema を済ませた接続を渡す
	explicit ClaimsRepository(lapilli::sqlite::Database db);

	//宣言 (TS 版 openTestingClaim)。同じサービスを別の宣言者がテスト中なら conflicts に入れる (宣言は通す)。
	//同じ宣言者の同じサービスの未解放の宣言は閉じてから新しく入れる。1 つの書き込みのトランザクションで行う
	ClaimResult claim(const std::string& service, const std::string& session_id, const std::optional<std::string>& branch,
		const std::string& note, std::int64_t now_sec);
	struct ReleaseResult {
		std::int64_t released = 0;	//閉じた行の数 (期限切れの残骸を含む。TS 版の戻り値)
		std::vector<TestClaim> active;	//閉じた行のうち生きていたもの (TS 版で投稿の対象になるもの)
	};
	//解放 (TS 版 releaseTestingClaims)。service が無ければその宣言者の全部
	ReleaseResult release(const std::string& session_id, const std::optional<std::string>& service, std::int64_t now_sec);
	//生きている宣言 (新しい順)。表が消えていれば nullopt
	std::optional<std::vector<TestClaim>> list_active(std::int64_t now_sec);
	std::vector<TestClaim> list_unreleased();
	bool has_active_claim(const std::string& session_id, std::int64_t now_sec);
	//期限切れ (1 時間より古い) の未解放の宣言を閉じる (C++ 版で足した見回り。TS 版は読むときに数えないだけ)。閉じた行を返す
	std::vector<TestClaim> expire(std::int64_t now_sec);

private:
	std::vector<TestClaim> query_locked(const std::string& sql, const std::vector<lapilli::Json>& args);

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

// ---- 本文 ----

//TS 版 api/testing.ts の警告の文。宣言した側へ (holders は既にテスト中の宣言)
std::string conflict_text_for_claimer(const std::string& service, const std::vector<TestClaim>& conflicts);
//既にテスト中の側へ
std::string conflict_text_for_holder(const std::string& service, const std::string& claimer, const std::string& note);

// ---- 交通整備のカード (C++ 版で足した出所) ----

inline constexpr const char* kTestingConflictSource = "testing-conflict";

//生きている宣言から、宣言者が 2 人以上いるサービスのカードを作る (鍵は testing-conflict:<サービス>)。サービスの名前の順
std::vector<control_cards::CardSourceItem> testing_conflict_cards(const std::vector<TestClaim>& active);

} // namespace concordia::checkouts
