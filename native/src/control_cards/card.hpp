// Domain: control-cards
// 管制カード (spec/feature/control-cards.md)。TS 版 src/control-cards/card-domain.ts の型の写し。
// カードの解決の正本は出所 (CC-V5-INV-02)。C++ 版 (P2) では出所は Hub (source_kind = hub:<code>) だけ。
#pragma once
#include <cstdint>
#include <optional>
#include <string>

namespace concordia::control_cards {

enum class CardState { open, closed, discarded };
enum class CardKind { human_action, human_judgment };

const char* card_state_name(CardState state);
std::optional<CardState> parse_card_state(std::string_view text);
const char* card_kind_name(CardKind kind);

inline constexpr std::size_t kSummaryMaxChars = 300;
//dots が応答しない間の既定の催促 (作成から 24 時間後)
inline constexpr std::int64_t kDefaultRemindAfterMs = 24LL * 60 * 60 * 1000;

struct ControlCard {
	std::string id;
	std::string source_kind;
	std::string source_key;
	CardKind card_kind = CardKind::human_judgment;
	std::string summary;
	std::optional<std::string> human_action;
	std::optional<std::string> session_id;
	std::optional<std::string> project;
	std::optional<std::string> link;
	CardState state = CardState::open;
	std::int64_t raised_at = 0;
	std::optional<std::int64_t> closed_at;
	std::optional<std::string> close_reason;
	std::optional<std::int64_t> discarded_at;
	std::optional<std::string> discard_reason;
	std::string priority = "normal";
	std::optional<std::string> assignee;
	std::optional<std::int64_t> remind_at;
	std::optional<std::string> reminder_text;
	std::optional<std::string> card_group;
	std::optional<std::string> triaged_by;
	std::optional<std::int64_t> triaged_at;
	//個人に紐付く要件の持ち主 (Cernere の利用者 ID、hub-status §4)。C++ 版で足した列
	std::optional<std::string> owner_user_id;
	std::int64_t created_at = 0;
	std::int64_t updated_at = 0;
};

//出所で観測した未解決の 1 件
struct CardSourceItem {
	std::string source_kind;
	std::string source_key;
	CardKind card_kind = CardKind::human_judgment;
	std::string summary;
	std::optional<std::string> human_action;
	std::int64_t raised_at = 0;
	std::optional<std::string> session_id;
	std::optional<std::string> project;
	std::optional<std::string> link;
	std::optional<std::string> owner_user_id;
};

} // namespace concordia::control_cards
