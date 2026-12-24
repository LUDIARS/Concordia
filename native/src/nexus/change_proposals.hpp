// Domain: nexus-intake
// Nexus からの辞書の更新の提案 (計画の決定 71「メモリとスキルの整理はNexusでやってCcに更新提案出来るようにする」)。本文の読み取りと表 nexus_change_proposals。
//   - 提案は中身の案であって、受けただけでは辞書は変わらない。採用と却下は人がする (proposal_review)
//   - メモリは本人が選んで送った分だけ。承諾の印 (sharedByOwner: true) が無ければ受けない
//   - 明らかな鍵の形を含む提案は受けない (secret_shapes)
//   - 中身は他人が書いた文として扱う。並べて見せるだけで、書かれた指示を実行することはない
// 表は C++ 版だけの表。時刻は epoch ms。
// Thread-safety: ProposalStore は thread-safe (org::Store が 1 本にする)。parse_change_proposal は状態を持たない。
#pragma once
#include "nexus/report_body.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

inline constexpr std::int64_t kDefaultProposalDays = 180;
inline constexpr std::size_t kMaxPendingProposals = 100;	//拠点ごと
inline constexpr std::size_t kProposalResultBatch = 100;

struct ChangeProposal {
	std::string proposal_id;
	std::string kind;	//skill / memory / rule / inject
	std::string key;	//対象の名前
	std::optional<std::string> base_version;	//元の版。無いのは「新しく作る」
	std::string content;	//新しい中身の全体
	std::string reason;
	std::int64_t proposed_at = 0;
	bool shared_by_owner = false;
};

Parsed<ChangeProposal> parse_change_proposal(std::string_view text, std::int64_t now_ms);
//種類と対象の名前だけの検査 (版を尋ねる口で使う)
bool is_proposal_kind(std::string_view kind);
bool is_proposal_key(std::string_view key);

struct ProposalRow {
	std::string id;	//Cc の側の ID
	std::string site_id;
	ChangeProposal proposal;
	std::string state;	//pending / accepted / rejected
	std::int64_t received_at = 0;
	std::optional<std::int64_t> decided_at;
	std::optional<std::string> decided_by;
	std::optional<std::string> note;	//採用の一言か、却下の理由
	std::optional<std::string> result_version;	//採用で出来た (か、もう同じ中身だった) 版
};

struct ProposalDecision {
	bool accepted = false;
	std::string actor;
	std::optional<std::string> note;
	std::optional<std::string> result_version;
};

class ProposalStore {
public:
	struct PutResult {
		enum class Status { stored, duplicate, id_reused, too_many_pending } status = Status::stored;
		std::string id;
		std::string state;
	};

	//表が無ければ作る。keep_days は決まった提案を残す日数 (待っている提案は消さない)
	ProposalStore(lapilli::sqlite::Database db, std::int64_t keep_days);

	//同じ拠点の同じ proposalId は、中身も同じなら何もせず今の状態を返す
	PutResult put(const std::string& site_id, const ChangeProposal& proposal, std::int64_t now_ms, const std::function<std::string()>& new_id);
	std::optional<ProposalRow> find(const std::string& id);
	//受けた新しい順。sites が nullopt なら全部、state・kind は空なら絞り込まない
	std::vector<ProposalRow> list(const std::optional<std::vector<std::string>>& sites, const std::string& state, const std::string& kind, std::int64_t limit);
	//待っている物だけを決める。もう決まっていれば false。
	//メモリの中身は、決めた後はここに残さない (採用した分は辞書の側だけにある)
	bool decide(const std::string& id, const ProposalDecision& decision, std::int64_t now_ms);

	//その拠点へまだ渡していない結果 (決まった順)
	std::vector<ProposalRow> undelivered(const std::string& site_id);
	std::int64_t ack(const std::string& site_id, const std::vector<std::string>& proposal_ids, std::int64_t now_ms);
	std::int64_t sweep(std::int64_t now_ms);

private:
	org::Store store_;
	std::int64_t keep_ms_;
};

} // namespace concordia::nexus
