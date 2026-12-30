// Domain: federation
// 台帳の行を API の JSON に (TS 版 src/api/federation.ts の /tasks と同じ形、列名は camelCase)。
// 本文 (brief) はどこにも出さない。登録の本文は TS 版の SubmitTaskSchema (zod, strict) と同じ検査をする。
#pragma once
#include "federation/task_ledger.hpp"

#include <lapilli/json.hpp>

#include <optional>
#include <string>

namespace concordia::federation {

lapilli::Json task_view_json(const TaskView& view);
lapilli::Json runner_view_json(const RunnerView& view);
lapilli::Json pending_reasons_json(const std::vector<PendingReason>& reasons);

struct SubmitParse {
	std::optional<SubmitTaskInput> input;
	std::optional<std::string> approval;	//個人情報を渡してよいという人の返事の文。だれの返事かは、口が証明から決める
	lapilli::Json detail;	//{ formErrors: [...], fieldErrors: { field: [...] } }
};

//POST /v1/federation/tasks の本文。前後の空白は落とす (zod の trim と同じ)
SubmitParse parse_submit_task(std::string_view body);

} // namespace concordia::federation
