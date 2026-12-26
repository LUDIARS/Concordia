// Domain: gen5-flow
#include "gen5/keys.hpp"

#include "gen5/steps.hpp"

#include <lapilli/crypto.hpp>

namespace concordia::gen5 {

std::string gen5_digest(std::string_view value) {
	return lapilli::crypto::sha256_hex(value).substr(0, 24);
}

std::string gen5_event_key(std::string_view kind, std::string_view origin_key, std::string_view suffix) {
	std::string key = std::string(kCcSource) + ":" + std::string(kind) + ":" + gen5_digest(origin_key);
	if (!suffix.empty()) key += ":" + gen5_digest(suffix);
	return key;
}

std::string gen5_job_key(JobKind kind, std::string_view origin_key) {
	const auto name = [kind]() -> std::string {
		switch (kind) {
		case JobKind::Proposal: return "proposal";
		case JobKind::Adoption: return "adoption";
		case JobKind::Implement: return "implement";
		case JobKind::Replay: return "replay";
		}
		return "proposal";
	}();
	return name + ":" + gen5_digest(origin_key);
}

std::string gen5_proposal_id(std::string_view origin_event_key) {
	return "cc-gen5-" + gen5_digest(origin_event_key);
}

std::string merge_return_origin_key(std::string_view observation_key, std::string_view status) {
	return "merge-return:" + std::string(status) + ":" + std::string(observation_key);
}

} // namespace concordia::gen5
