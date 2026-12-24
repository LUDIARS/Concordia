// Domain: ana-engine
// Actio が示すゴール・前提・完了条件の、版を固定した写し (共通 IF 案 §2.1 の 2)。進捗は持たない。
#pragma once
#include "ana/contract/primitives.hpp"

#include <string>
#include <vector>

namespace concordia::ana {

struct Criterion {
	std::string id;
	std::string definition_ref;	//条件の本文への参照か、保護した写しのダイジェスト
};
struct TaskBasis {
	std::string tenant;
	std::string project;
	std::string task_id;
	std::string revision;	//安定した版。無ければ対象項目を正規化したダイジェスト (小文字 hex)
	std::string goal;	//人に見せる一文
	std::vector<std::string> preconditions;
	std::vector<Criterion> criteria;
	//条件の本文が曖昧で、人が条件と証跡の対応を決めるまで始められない
	bool needs_human_mapping = false;
	bool operator==(const TaskBasis& other) const { return tenant == other.tenant && project == other.project && task_id == other.task_id && revision == other.revision; }
};

Json to_json(const TaskBasis& value);
Checked<TaskBasis> parse_task_basis(const Json& value, const std::string& path);

} // namespace concordia::ana
