// Domain: delegated-thinking
#include "thinking/desk.hpp"

namespace concordia::thinking {

std::string Reply::notice() const {
	switch (outcome) {
		case Outcome::Answered: return {};
		case Outcome::Unavailable:
			if (reason == "disabled") return "考える仕事の委託が切られているため、AI の処理は使えません (CONCORDIA_DELEGATED_THINKING)。";
			if (reason == "closed") return "考える仕事を受ける環境が登録されていないため、AI の処理は使えません。";
			return "委託先の Nexus が使えないため、AI の処理は使えません。";
		case Outcome::BudgetRefused:
			if (reason == "stopped") return "AI の停止スイッチが入っているため、AI の処理を行いませんでした。";
			if (reason == "required_limit_missing") return "AI の予算の上限が決まっていないため、AI の処理を行いませんでした。管理者が WebUI の組織キー予算で決めると使えます。";
			if (reason == "uncountable") return "費用を確かめられないモデルのため、AI の処理を行いませんでした。";
			if (reason == "budget_unavailable") return "AI の予算の記録を使えないため、AI の処理を行いませんでした。";
			return "AI の予算の上限に達したため、AI の処理を行いませんでした。管理者は WebUI の組織キー予算で確かめてください。";
		case Outcome::ModelRefused: return "AI がこの内容を扱えないと答えたため、処理を行いませんでした。";
		case Outcome::Failed:
			if (reason == "expired") return "委託先が時間内に始められなかったため、AI の処理を行いませんでした。";
			return "AI の応答を受け取れませんでした。時間をおいてもう一度お試しください。";
	}
	return {};
}

std::optional<Reply> Desk::read(const ReadWork& /*work*/) {
	Reply out;
	out.outcome = Outcome::Unavailable;
	out.reason = "closed";
	return out;
}

std::optional<Reply> OffDesk::ask(const Work& /*work*/) {
	Reply out;
	out.outcome = Outcome::Unavailable;
	out.reason = "disabled";
	return out;
}
std::optional<Reply> OffDesk::read(const ReadWork& /*work*/) { return ask({}); }

std::string unavailable_notice(const Desk* desk) {
	const auto reason = desk ? desk->unavailable() : std::optional<std::string>("disabled");
	if (!reason) return {};
	Reply reply;
	reply.outcome = *reason == "budget_unavailable" ? Outcome::BudgetRefused : Outcome::Unavailable;
	reply.reason = *reason;
	return reply.notice();
}

} // namespace concordia::thinking
