// Domain: service-deployed-notify
#include "deploy/subsidiary_targets.hpp"

namespace concordia::deploy {

std::vector<SubsidiaryCandidate> subsidiary_candidates(org::Store& store, bool include_intake) {
	std::vector<SubsidiaryCandidate> out;
	for (const auto& row : org::list_subsidiaries(store)) {
		SubsidiaryCandidate common;
		common.subsidiary_id = row.at("id").get<std::string>();
		common.enabled = row.at("enabled") == 1;
		common.projects = org::subsidiary_deploy_projects(store, common.subsidiary_id);
		common.intake_channel_id = org::text_of(row, "channel_id");
		common.bot_token_enc = org::text_of(row, "bot_token_enc");
		const auto add = [&](const std::string& kind, const std::string& target) {
			auto candidate = common;
			candidate.kind = kind;
			candidate.target = target;
			out.push_back(std::move(candidate));
		};
		for (const auto& target : org::subsidiary_deploy_notify(store, common.subsidiary_id)) {
			if (target.at("enabled") == 1) add(target.at("kind").get<std::string>(), target.at("target").get<std::string>());
		}
		if (include_intake && !common.intake_channel_id.value_or("").empty()) add("subsidiary-channel", *common.intake_channel_id);
	}
	return out;
}

} // namespace concordia::deploy
