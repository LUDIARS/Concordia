// Domain: org-dictionary
// ユースケース (部署の仕事の型) と、人の訂正 (TS 版 src/db/{use-cases,use-case-corrections}-repo.ts・src/dialogue/use-case-service.ts。計画の決定 71)。
// 表 use_cases・use_case_corrections は TS 版と同じ形。部署が使っているユースケースは消せず、廃止だけができる。
// Thread-safety: org::Store が守る
#pragma once
#include "dictionary/builtin.hpp"
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace concordia::dictionary {

void ensure_use_case_schema(lapilli::sqlite::Database& db);

//断る理由 (use_case_not_found・use_case_slug_taken・use_case_in_use)
struct UseCaseRefusal {
	std::string error;
	std::optional<std::int64_t> references;
};
struct UseCaseResult {
	Json row;	//断ったら null
	std::optional<UseCaseRefusal> refusal;
};

std::vector<Json> list_use_cases(org::Store& store, bool include_archived);
std::optional<Json> find_use_case(org::Store& store, const std::string& id);
//input は検査を通った本文。書いていない欄は format の雛形で埋める
UseCaseResult create_use_case(org::Store& store, const org::Clock& clock, const Json& input);
UseCaseResult update_use_case(org::Store& store, const org::Clock& clock, const std::string& id, const Json& patch);
UseCaseResult archive_use_case(org::Store& store, const org::Clock& clock, const std::string& id, bool archived);
UseCaseResult delete_use_case(org::Store& store, const std::string& id);
//口が返す形 (0/1 を真偽に直し、archived と format_name を足す)
Json use_case_json(const Json& row);

struct CorrectionQuery {
	bool all_companies = true;
	std::optional<std::string> subsidiary_id;	//all_companies でないとき。無ければ本社
	bool include_inactive = false;
};
std::vector<Json> list_corrections(org::Store& store, const std::string& use_case_id, const CorrectionQuery& query);
Json create_correction(org::Store& store, const org::Clock& clock, const std::string& use_case_id, const Json& input);
//use_case_id の訂正でなければ nullopt
std::optional<Json> update_correction(org::Store& store, const org::Clock& clock, const std::string& use_case_id, const std::string& id, const Json& patch);
bool delete_correction(org::Store& store, const std::string& use_case_id, const std::string& id);
bool has_correction(org::Store& store, const std::string& use_case_id, const std::string& id);

} // namespace concordia::dictionary
