// Domain: http-interface
// @implements SPEC-CC-DECLARATIVE-UI-ANSWER
#include "http/card_answer_way.hpp"

#include "nexus/intake.hpp"
#include "taskflow/runtime.hpp"

#include <string>

namespace concordia::http {

using lapilli::Json;

namespace {

Json none(const char* why) { return {{"kind", "none"}, {"why", why}}; }

} // namespace

Json card_answer_way(const control_cards::ControlCard& card, const hub::Viewer& viewer) {
	if (card.state != control_cards::CardState::open) return none("このカードはもう閉じています。");
	if (card.source_kind.starts_with(taskflow::kTriageCardSourcePrefix)) {
		if (!viewer.is_admin) return none("管理者だけが答えられます。");
		return {{"kind", "options"}, {"who", "管理者だけが答えられます。"},
			{"options", Json::array({Json{{"label", std::string(taskflow::kTriageApproveOption)}, {"confirm", "対象のタスクを全部、取り消し (cancelled) にします。よいですか？"}}, Json{{"label", std::string(taskflow::kTriageHoldOption)}}})}};
	}
	if (!card.source_kind.starts_with(nexus::kCardSourcePrefix)) return none("元の所で片づくと、このカードは自動で閉じます。");
	if (!card.owner_user_id || card.owner_user_id->starts_with(nexus::kUnmappedOwnerPrefix)) return none("拠点の持ち主が Cc に登録されていないので、ここでは答えられません。");
	if (!viewer.user_id || *viewer.user_id != *card.owner_user_id) return none("このカードの持ち主本人だけが答えられます。");
	return {{"kind", "text"}, {"who", "このカードの持ち主本人だけが答えられます。"}};
}

} // namespace concordia::http
