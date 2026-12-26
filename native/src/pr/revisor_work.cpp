// Domain: revisor-local-pr
#include "pr/revisor_work.hpp"

namespace concordia::pr {

std::string describe_settled(const RevisorSettled& settled) {
	if (settled.waited || settled.what != RevisorSettled::What::merge) return {};
	const auto name = settled.repository.empty() || settled.number <= 0 ? "local PR " + settled.local_pr_id
																		 : settled.repository + " の local PR #" + std::to_string(static_cast<long long>(settled.number));
	if (settled.end == RevisorSettled::End::done) return "✅ " + name + " をマージしました。";
	if (settled.end == RevisorSettled::End::failed) return "⚠️ " + name + " はマージできませんでした: " + settled.failure.detail;
	return "⚠️ " + name + " のマージの結果が分かりません。Revisor の画面で確かめてください。";
}

} // namespace concordia::pr
