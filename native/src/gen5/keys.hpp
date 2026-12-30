// Domain: gen5-flow
// 送り手が積む記録・ジョブ・Conflux への提案の決定的なキー (TS 版 src/gen5-flow/domain/driver-keys.ts の写し)。
// 同じ元の出来事からは何度呼んでも同じキーになる。sha256 の先頭 24 桁に縮める。
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace concordia::gen5 {

std::string gen5_digest(std::string_view value);
//"cc:<kind>:<digest(origin)>[:<digest(suffix)>]" (suffix が空なら付けない)
std::string gen5_event_key(std::string_view kind, std::string_view origin_key, std::string_view suffix = {});

enum class JobKind { Proposal, Adoption, Implement, Replay };
std::string gen5_job_key(JobKind kind, std::string_view origin_key);
std::string gen5_proposal_id(std::string_view origin_event_key);
std::string merge_return_origin_key(std::string_view observation_key, std::string_view status);

} // namespace concordia::gen5
