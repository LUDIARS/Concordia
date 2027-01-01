// Domain: ana-engine
// 読む口 (GET /v1/ana/…) の本文を作る。時刻は UTC の文字列、文は日本語、ID と機械名はそのまま載せる (画面は「詳しく」の中にだけ出す)。
// 値は、答える人が対象を確かめるための判断の request と、定義が宣言した出力にだけ載せる (型は ID・版・列挙・成果物の参照などで、業務の本文と資格は入らない)。
#pragma once
#include "ana/surface/runtime.hpp"

#include <optional>
#include <string>

namespace concordia::ana::surface {

Json runs_view(Runtime& runtime, std::int64_t limit);
//無ければ nullopt
std::optional<Json> run_view(Runtime& runtime, const std::string& id);
//同じ版と同じ入力でもう一度動かせない理由。動かせるなら空
std::string replay_problem(LedgerTx& tx, const Run& run);
//person が答えられるものには canAnswer を付ける
Json decisions_view(Runtime& runtime, const Person& person);
//外のエージェントが返した文。正しさは確かめていない
Json reply_json(const AgentTaskReply& reply);
//定義の工程と、それぞれだれがするか
Json outline_json(const FlowDefinition& flow);
Json services_view(const Runtime& runtime);
//始められるかをプロジェクトごとに調べる。project が無ければ、設定に名前のあるプロジェクトの全部
Json flows_view(Runtime& runtime, const std::optional<std::string>& project);
Json metrics_view(Runtime& runtime, std::int64_t since_hours);
//操作の応答に載せる run の要約
Json run_summary(Runtime& runtime, const Run& run);

} // namespace concordia::ana::surface
