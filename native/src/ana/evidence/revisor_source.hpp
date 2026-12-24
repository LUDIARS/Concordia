// Domain: ana-engine
// Revisor の local PR の記録 (GET /v1/local-prs/:id) から、審査と公開の証跡を作る。読むだけ (GET 以外は出さない)。
// 確かめた実物は LUDIARS/Revisor 5def65e3 (src/server.mjs・state-store.mjs・local-pr-service.mjs・local-reporter.mjs)。
//   - pr/revisor.hpp の一覧は公開の項目を落とし、pr/revisor_write.hpp の単一取得は決着済みを覚えた写しで返す
//     (merged のまま deferred → published に変わるのを見落とす) ので、記録をそのまま毎回読む
//   - status が merged・checkStatus が test_ok というだけでは published にも合格にもしない (バイパスでも同じ値になる)
//   - 今の Revisor が返さない項目は埋めずに missing に名前を残す: 公開受領証・push した SHA・統合時の base・squash の親・
//     公開先の remote、審査側では取り込み直前の最終検査の結果・人が許可したマージの記録・審査計画の ID
#pragma once
#include "ana/ledger/publication.hpp"
#include "pr/revisor.hpp"

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

//業務の失敗の名前 (提供者の宣言の errors と同じ)
enum class RevisorFailure : std::uint8_t {
	unavailable,	//届かない・待ち切れた・記録として読めない
	pr_not_found,
	target_mismatch,	//PR の repo か base が、work に固定した対象と違う
	review_mismatch,	//指定した審査版が、いまの審査版と違うか読めない
};
std::string_view name_of(RevisorFailure value);

//審査の結論 (review.evidence.read の結論の名前)。判定は Revisor のもので、Cc で計算し直さない
enum class ReviewState : std::uint8_t { checking, changes_required, waiting_person, eligible, blocked };
std::string_view name_of(ReviewState value);

struct ReviewReading {
	ReviewState state = ReviewState::blocked;
	std::string head_sha;	//Revisor がいま審査の対象としている HEAD
	std::optional<ReviewEvidence> evidence;	//審査が終わるまで、または必須の値が欠けていれば無い
	std::vector<std::string> missing;	//Revisor から読めなかった項目
	Json record;	//要約 (項目 ID と元の名前の対応を含む)。詳細ログは写さない
};
struct PublicationReading {
	PublicationEvidence evidence;
	std::optional<std::int64_t> merged_at;
	std::vector<std::string> missing;
};

//応答の pullRequest を読む純関数
std::expected<ReviewReading, RevisorFailure> read_review(const Json& pull_request, const PublicationTarget& target, const std::string& review_id);
std::expected<PublicationReading, RevisorFailure> read_publication(const Json& pull_request, const PublicationTarget& target, const std::string& review_id);

struct RevisorSourceOptions {
	std::function<std::string()> base_url;	//http://127.0.0.1:<port> (pr::RevisorReader::base_url)。解決できなければ throw
	pr::RevisorFetch fetch;	//空なら lapilli::http::fetch
};

class RevisorSource {
public:
	explicit RevisorSource(RevisorSourceOptions options) : options_(std::move(options)) {}
	//PR 1 件の記録を写さずに読む
	std::expected<Json, RevisorFailure> pull_request(const std::string& pr_id, std::int64_t timeout_ms) const;

private:
	RevisorSourceOptions options_;
};

} // namespace concordia::ana
