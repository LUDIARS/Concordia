// Domain: governance
// 起動の提案と本人の券の表 (TS 版 src/launch-proposals/repository.ts・src/db/owner-tickets-repo.ts。計画の決定 70、P9-8)。
// 表は TS 版と同じ形。無ければ作り、あれば列を確かめる。DB の失敗は、口の側が launch_proposal_unavailable の 503 にする。
// 拠点へ転送する列 (target_site_id など) は TS 版の行を読むために持つだけで、C++ 版は書かない (決定 70)。
// Thread-safety: thread-safe (org::Store が守る)
#pragma once
#include "proposals/domain.hpp"

namespace concordia::proposals {

//launch_proposals・owner_tickets・owner_device_keys・owner_entry_receipts
void ensure_schema(lapilli::sqlite::Database& db);
std::vector<std::string> integer_columns();

struct Created {
	Json proposal;
	bool created = false;
};
//source_key で 1 件に決まる。ある提案は変えない
Created create_or_find(org::Store& store, const org::Clock& clock, const Draft& draft, std::int64_t days);

std::optional<Json> find_proposal(org::Store& store, const std::string& id);
bool has_source_key(org::Store& store, const std::string& source_key);

struct ListQuery {
	std::optional<std::string> state;
	std::optional<std::string> kind;
	std::int64_t limit = 200;
	std::int64_t offset = 0;
};
std::vector<Json> list_proposals(org::Store& store, const ListQuery& query);

//持ち主だと確かめた入口。券の issued_via と evidence を決める
enum class OwnerProof { admin_token, widget_device, remote_caller };

struct Approval {
	enum class Kind { launch, replay, replay_failed };
	Kind kind = Kind::launch;
	Json proposal;
};
//1 つのトランザクションで、券を発行して使い、工程などを書いて approved にする。無ければ・断る状態なら ProposalError
Approval approve(org::Store& store, const org::Clock& clock, const std::string& id, const RunRequest& request, OwnerProof proof, const std::string& issued_by);
//積んだ台帳のタスクを提案と券に書く
Json mark_launched(org::Store& store, std::int64_t now, const std::string& id, const std::string& launched_as);
Json mark_launch_failed(org::Store& store, std::int64_t now, const std::string& id, const std::string& error);
Json dismiss(org::Store& store, std::int64_t now, const std::string& id, const std::optional<std::string>& reason);
//出し手の取り下げ。pending か launch_failed のときだけ dismissed にする。変えたら true
bool withdraw(org::Store& store, std::int64_t now, const std::string& id, const std::string& reason);
//期限の過ぎた pending を expired にした件数
std::int64_t expire_pending(org::Store& store, std::int64_t now);

//管制カードにする行 (kind の全件、古い順に source_key・project・title・state・created_at)
std::vector<Json> card_rows(org::Store& store, const std::string& kind);

//朝のまとめの材料。種類ごとの件数と、新しい順に per_kind 件の題名
struct DigestItems {
	std::vector<std::pair<std::string, std::string>> items;	//kind・title
	std::vector<std::pair<std::string, std::int64_t>> counts;
};
DigestItems digest_items(org::Store& store, std::int64_t now, std::int64_t per_kind);

//券の一覧 (新しい順)
std::vector<Json> list_tickets(org::Store& store, const std::optional<std::string>& proposal_id, std::int64_t limit, std::int64_t offset);

//本人の入口の POST の控え。同じ request_id の送り直しに最初の答えを返す
struct Receipt {
	int status = 200;
	Json body;
};
std::optional<Receipt> find_receipt(org::Store& store, const std::string& endpoint, const std::string& request_id);
void save_receipt(org::Store& store, std::int64_t now, const std::string& endpoint, const std::string& request_id, const Receipt& receipt);

} // namespace concordia::proposals
