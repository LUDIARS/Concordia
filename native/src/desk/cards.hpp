// Domain: request-desk
// 依頼窓口の確認の要る依頼を管制カードにする (TS 版 src/control-cards/sources.ts の deskIssues の 2 つの出所と
// card-sync.ts の開閉の写し)。
//   desk-project-selection  routing_issue = project (人間の判断: 対象プロジェクトを選ぶ)
//   desk-routing-issue      それ以外の routing_issue (人間のアクション: 台帳・Actio の結果を確かめる)
// source_key は desk:<依頼 ID>。一覧から消えた開いたカードは source_resolved で閉じる。破棄したカードは開き直さない。
// 開いた・閉じたカードを返す (依頼スレッドの知らせに使う)。C++ 版は巡回の 1 分を待たず、依頼が変わるたびにも呼ぶ。
#pragma once
#include "control_cards/repository.hpp"
#include "desk/repository.hpp"

#include <functional>
#include <string>
#include <vector>

namespace concordia::desk {

inline constexpr std::string_view kProjectSelectionSource = "desk-project-selection";
inline constexpr std::string_view kRoutingIssueSource = "desk-routing-issue";

struct DeskCardChange {
	std::string kind;	//opened | closed
	control_cards::ControlCard card;
};

//依頼 1 件のカードの元 (TS 版 sources.ts の写し)
control_cards::CardSourceItem desk_card_item(const DeskRequest& request, const std::function<std::string(const std::string& path)>& web_url);
bool is_desk_card(const control_cards::ControlCard& card);
//desk:<id> の id (desk の出所でなければ空)
std::string desk_request_id_of(const control_cards::ControlCard& card);

std::vector<DeskCardChange> sync_desk_cards(control_cards::ControlCardRepository& cards, DeskRepository& desk,
	const std::function<std::string(const std::string& path)>& web_url, const std::function<std::string()>& new_id, std::int64_t now);

} // namespace concordia::desk
