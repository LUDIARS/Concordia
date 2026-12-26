// Domain: org-dictionary
// 組織の辞書のうちルール (計画の決定 68・69、P9-7)。
//   共通ルール  表 harness_rules (TS 版 src/db/harness-rules-repo.ts)。全体・部署・チームの範囲を持つ
//   運用ルール  表 rules・rules_log・rule_versions (TS 版 src/db/{rules,rule-versions}-repo.ts)。編集のたびに版が増え、前の版へ戻せる
// 引くための置き場であって、ここから何かを動かすことはない (TS 版の巡回チャットと LLM の補完は写さない。Cc は LLM を呼ばない)。
// 表は TS 版と同じ形。無ければ作り、あれば列を確かめる。行は列の順の JSON (org/store.hpp と同じ)。
// Thread-safety: thread-safe (org::Store が守る)
#pragma once
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::dictionary {

using lapilli::json::Json;

void ensure_rules_schema(lapilli::sqlite::Database& db);
//辞書の表で数として読む列
std::vector<std::string> integer_columns();

// ---- 共通ルール ----

struct PolicyQuery {
	bool include_disabled = false;
	std::optional<std::string> team_id;	//全体とこのチーム
	std::optional<std::string> department_id;	//全体とこの部署。無ければ部署の行は出さない
	bool all_scopes = false;
};
std::vector<Json> list_policies(org::Store& store, const PolicyQuery& query);
//input は検査を通った本文
Json create_policy(org::Store& store, const org::Clock& clock, const Json& input);
std::optional<Json> find_policy(org::Store& store, const std::string& id);
Json update_policy(org::Store& store, const org::Clock& clock, const Json& current, const Json& patch);
//消せなければ理由 (not_found・builtin_cannot_delete)
std::optional<std::string> remove_policy(org::Store& store, const std::string& id);

// ---- 運用ルール ----

const std::vector<std::string>& known_event_kinds();
//決まった検査 (LLM は使わない)。通れば nullopt、断るなら理由。rule は rules の行と同じ鍵 (conditions は JSON の文字列)
std::optional<std::string> review_rule(const Json& rule);

struct RuleQuery {
	bool head_office = false;	//本社の分だけ
	std::optional<std::string> subsidiary_id;
};
std::vector<Json> list_rules(org::Store& store, const RuleQuery& query);
std::optional<Json> find_rule(org::Store& store, const std::string& id);
//rule は編集できる列すべて。版 1 も残す
Json insert_rule(org::Store& store, std::int64_t now_sec, const Json& rule, bool enabled);
//expected の版のときだけ書き、版を 1 つ進めて履歴に残す。合わなければ nullopt
std::optional<Json> revise_rule(org::Store& store, std::int64_t now_sec, const std::string& id, std::int64_t expected, const Json& rule, const std::string& note);
Json set_rule_enabled(org::Store& store, std::int64_t now_sec, const Json& current, bool enabled);
bool remove_rule(org::Store& store, std::int64_t now_sec, const std::string& id, const std::optional<std::string>& reason);
void log_rule(org::Store& store, std::int64_t now_sec, const std::string& id, std::string_view action, const std::optional<std::string>& detail);
std::vector<Json> rule_logs(org::Store& store, std::int64_t limit);
std::vector<Json> rule_versions(org::Store& store, const std::string& id);	//新しい順に 50 件
std::optional<Json> rule_version(org::Store& store, const std::string& id, std::int64_t revision);

} // namespace concordia::dictionary
