// Domain: ana-engine
// 実装ワークの証跡の型 (共通 IF 案 §8.5.3)。Cc が持つのは判定に要る要約と参照だけ。詳細ログは複製しない。
// 値が取れない項目は nullopt のまま残す (推定で埋めない)。
#pragma once
#include "ana/contract/primitives.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::ana {

//work に固定する公開の対象。1 つの work は 1 つの repo と 1 つの ref
struct PublicationTarget {
	std::string target_id;
	std::string repo_id;
	std::string repo;	//owner/name
	std::string remote_id;	//登録済み remote の ID
	std::string remote_ref;	//完全な ref (通常 refs/heads/main)
	bool operator==(const PublicationTarget&) const = default;
};

//搬送受領証 (受け入れた側が発行する)
struct TransferReceipt {
	std::string receipt_id;
	std::string work_id;
	std::string change_id;
	std::string artifact_hash;
	std::string route_id;
	std::string receiver_id;
	std::string repo_id;
	std::string local_ref;
	std::string cloud_head_sha;
	std::string local_head_sha;
	bool clean = false;
	std::int64_t received_at = 0;
};

enum class Verdict : std::uint8_t { passed, failed, pending, not_applicable, approved, denied, open, resolved };
struct ReviewItem {
	std::string category;	//check / review / approval / blocker
	std::string name;
	bool required = true;
	Verdict verdict = Verdict::pending;
	std::string revision;
	std::string proof;
};
struct ReviewEvidence {
	std::string pr_id;
	std::string review_revision;
	std::string submitted_head_sha;
	std::string reviewed_head_sha;
	//提出時から SHA が動いたとき、審査側が同等と認めた根拠
	std::optional<std::string> head_lineage_proof;
	std::string plan_ref;
	std::vector<ReviewItem> items;
	bool items_complete = false;	//項目を欠けなく読めたか
};

enum class PushState : std::uint8_t { pending, published, failed, unknown };
struct PublicationEvidence {
	std::string pr_id;
	PushState push_state = PushState::unknown;
	std::optional<std::string> merge_commit_sha;
	std::optional<std::string> pushed_sha;
	std::optional<std::string> integration_base_sha;
	std::optional<std::string> merge_parent_sha;
	std::optional<std::string> publication_id;	//公開受領証
	std::optional<std::int64_t> pushed_at;	//審査側が公開記録を更新した時刻 (push した時刻ではない)
	std::string reason;
};

enum class Relation : std::uint8_t { exact, contains, absent, unknown };
struct RemoteObservation {
	std::string repo_id;
	std::string remote_id;
	std::string ref;
	std::optional<std::string> tip_sha;
	std::string looked_for_sha;
	std::string for_publication_id;	//この公開記録を入力にした照会の後に取った値であること
	Relation relation = Relation::unknown;
	std::int64_t verified_at = 0;
	std::string proof;	//観測した ref・両 SHA・祖先の判定の記録への参照
};

struct PublicationBundle {
	std::string work_id;
	PublicationTarget target;
	std::optional<TransferReceipt> transfer;
	std::optional<ReviewEvidence> review;
	std::optional<PublicationEvidence> publication;
	std::optional<RemoteObservation> remote;
};

std::string_view name_of(Verdict value);
std::string_view name_of(PushState value);
std::string_view name_of(Relation value);
std::optional<Verdict> parse_verdict(std::string_view text);
std::optional<PushState> parse_push_state(std::string_view text);
std::optional<Relation> parse_relation(std::string_view text);

Json to_json(const PublicationBundle& value);
Checked<PublicationBundle> parse_publication_bundle(const Json& value);

} // namespace concordia::ana
