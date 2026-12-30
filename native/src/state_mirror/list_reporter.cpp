// Domain: state-mirror
// @spec 子から受けた状態の写し
#include "state_mirror/list_reporter.hpp"

#include "shared/iso_time.hpp"

namespace concordia::state_mirror {

ReportStep ListReporter::step() {
	reason_.clear();
	if (!outbox_.empty()) return outbox_.flush(reason_);
	const auto now = ports_.now_ms();
	auto items = ports_.items();
	std::map<std::string, std::string> next;
	for (const auto& item : items) next[item.at("subject").get<std::string>()] = item.dump();
	if (outbox_.wants_whole(now)) {
		sent_ = std::move(next);
		outbox_.restart(ports_.new_epoch(), now, std::move(items));
		return outbox_.flush(reason_);
	}
	std::vector<Json> changed;
	for (auto& item : items) {
		const auto subject = item.at("subject").get<std::string>();
		const auto before = sent_.find(subject);
		if (before == sent_.end() || before->second != next.at(subject)) changed.push_back(std::move(item));
	}
	for (const auto& [subject, body] : sent_) {
		if (!next.contains(subject)) changed.push_back(Json{{"subject", subject}, {"revision", shared::format_iso_ms(now)}, {"removed", true}});
	}
	sent_ = std::move(next);
	if (!changed.empty()) outbox_.change(now, std::move(changed));
	else if (outbox_.wants_confirm(now)) outbox_.confirm(now);
	else return ReportStep::Quiet;
	return outbox_.flush(reason_);
}

} // namespace concordia::state_mirror
