// Domain: http-interface
// 組織の辞書へ書く本文の検査 (PUT /v1/dictionary/:kind/:name)。種類ごとの形は spec/feature/nexus-cc-dictionary.md の第 3 章。
// Thread-safety: 純関数
#pragma once
#include "dictionary/sharing.hpp"

#include <lapilli/http/server.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace concordia::http::sharing {

struct DraftInput {
	dictionary::Draft draft;
	std::int64_t expected_version = 0;	//書いていなければ 0 (新しく作る)
	std::string note;
	std::optional<lapilli::http::ServerResponse> rejection;
};
//名前として使えるか。template は TS 版の呼び名と同じ形
bool is_share_name(std::string_view kind, std::string_view name);
DraftInput read_draft(const lapilli::http::ServerRequest& request, const std::string& kind, const std::string& name);
//版の履歴に残る短い本文: DELETE は {expected_version, note?}、restore は {version, expected_version, note?}
struct StepInput {
	std::int64_t version = 0;
	std::int64_t expected_version = 0;
	std::string note;
	std::optional<lapilli::http::ServerResponse> rejection;
};
StepInput read_step(const lapilli::http::ServerRequest& request, bool with_version);

} // namespace concordia::http::sharing
