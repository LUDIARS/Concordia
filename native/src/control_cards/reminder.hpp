// Domain: control-cards
// 管制カードの催促 (spec/feature/control-cards.md の CC-V5-INV-05)。TS 版 reminder-policy.ts / reminder-runner.ts の写し。
//   - 同じカードへの催促は最短 30 分あける。深夜帯 (23:00〜翌 05:00、サーバーの現地時刻) は出さない
//   - メンションは担当者 1 人だけ (構造化フィールドの Discord ID)。本文の mention は無効化する
//   - 送れたときだけ記録して次の予定 (24 時間後) を入れる。送れなければ remind_at は動かさない
//   - C++ 版の追加 (計画の決定 28): 持ち主の付いたカード (Nexus のカードなど個人のもの) は、共有の管制チャンネルには出さない
//   - 起動の提案を写したカード (出所 owner-task・kaizen-proposal・agent-proposal) は個別に催促しない (TS 版 0c80000d3、CC-UL-INV-09。
//     毎朝のまとめで扱う。C++ 版はそのまとめを持たないが、TS 版と同じ DB のカードを重ねて催促しないよう同じ決まりにする。計画の決定 50)
#pragma once
#include "control_cards/repository.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::control_cards {

inline constexpr std::int64_t kReminderMinIntervalMs = 30LL * 60 * 1000;
inline constexpr std::int64_t kReminderRepeatMs = kDefaultRemindAfterMs;
//TS 版 CONTROL_CARDS_TICK_MS と同じ
inline constexpr std::int64_t kReminderTickMs = 60LL * 1000;

enum class ReminderDecision { send, closed, proposal_card, not_due, too_soon, quiet_hours };
const char* reminder_decision_name(ReminderDecision decision);

//起動の提案を写したカードの出所か (TS 版 isProposalCardSource)
bool is_proposal_card_source(std::string_view source_kind);

ReminderDecision decide_reminder(const ControlCard& card, std::optional<std::int64_t> last_sent_at, std::int64_t now_ms, bool quiet);
std::int64_t next_remind_at(std::int64_t now_ms);
std::string neutralize_mentions(std::string_view text);
std::optional<std::string> reminder_mention(const std::optional<std::string>& assignee);
std::string render_reminder(const ControlCard& card, std::int64_t now_ms, std::int64_t raised_at);
//サーバーの現地時刻で 23:00〜翌 05:00 か (TS 版 isQuietHours)
bool is_quiet_hours_local(std::int64_t now_ms);

struct ReminderInput {
	const ControlCard& card;
	const std::string& text;
	std::optional<std::string> mention_user_id;
};

struct ReminderPorts {
	ControlCardRepository& repo;
	//送れた届け先の名前 (記録用)。送れなければ nullopt。例外は捕まえて次のカードへ進む
	std::function<std::optional<std::string>(const ReminderInput&)> deliver;
	std::function<std::int64_t()> now;
	std::function<bool(std::int64_t)> is_quiet;
	std::function<void(const std::string&)> warn;
};

//催促したカードの ID
std::vector<std::string> run_reminders(const ReminderPorts& ports);

} // namespace concordia::control_cards
