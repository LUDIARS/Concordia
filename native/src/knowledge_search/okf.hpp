// Domain: knowledge-search
// 文書に付ける OKF (Open Knowledge Format) のタグの正規化と検査 (TS 版 src/knowledge-search/okf.ts。計画の決定 71、P9-13)
// Thread-safety: 関数だけ
#pragma once
#include <lapilli/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace concordia::knowledge_search {

using lapilli::json::Json;

struct OkfTags {
	std::string type = "note";	//feature・setup・data・interface・test・plan・article・note
	std::string title;
	std::optional<std::string> domain;
	std::vector<std::string> tags;	//7 個まで
	std::vector<std::string> roles;	//5 個まで
	bool operator==(const OkfTags&) const = default;
};

const std::vector<std::string>& okf_types();
//正規化する。type が分類の外なら note
OkfTags make_okf_tags(OkfTags raw);
Json okf_json(const OkfTags& tags);
//保存した JSON を読む。壊れていれば nullopt
std::optional<OkfTags> read_okf(const std::string& json);
//AI の答え (前後の文を許す) から読む。形が違う・タグが 1 つも無ければ nullopt
std::optional<OkfTags> parse_llm_okf(const std::string& output, const std::string& title);
Json okf_schema();

//文の中の最初の { から最後の } までを JSON として読む
std::optional<Json> embedded_json(const std::string& text);

} // namespace concordia::knowledge_search
