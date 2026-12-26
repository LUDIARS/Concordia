// Domain: runtime-orchestration
// 差し込みの文・ユースケース・配布の口を組み立てる (計画の決定 71)。組織モードで DB があるときだけ中身を持つ。
// Thread-safety: 起動のとき、口を開く前に 1 度だけ作る。つないだ口はどの糸からも呼べる (org::Store が守る)。
#pragma once
#include "http/routes.hpp"
#include "org/store.hpp"

#include <lapilli/sqlite.hpp>

#include <memory>
#include <string>

namespace concordia::app {

//表を確かめて開く。ルールの表 (dictionary::ensure_rules_schema) は先に作っておく
std::unique_ptr<org::Store> open_sharing_store(lapilli::sqlite::Database db);

//store は null でもよい (口は 503)。deps.org・deps.nexus.sites・deps.project_codes をつないだ後に呼ぶ
void connect_sharing(http::RouteDeps& deps, org::Store* store, const std::string& base_url);

} // namespace concordia::app
