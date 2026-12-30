// Domain: gen5-flow
// Gen5 の状態の JSON (TS 版 GET /v1/gen5/projects/:code/status と同じ形)
#pragma once
#include "gen5/status_service.hpp"

#include <lapilli/json.hpp>

namespace concordia::gen5 {

lapilli::Json signal_json(const Signal& signal);
lapilli::Json project_status_json(const ProjectStatus& status);

} // namespace concordia::gen5
