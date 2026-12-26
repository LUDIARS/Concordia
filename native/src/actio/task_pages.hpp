// Domain: taskflow
// Actio の GET /api/tasks をページごとに読む (TS 版 src/taskflow/actio-task-pages.ts の写し、CC-AT-PAGE-01 / 02)。
// 古い Actio は { tasks } (1 ページ、nextCursor 無し)、新しい Actio は { tasks, nextCursor } (要約だけ)。
// nextCursor が無い・null・空なら最後のページ。同じ cursor が 2 度来たら止める (無限に回らない)。
#pragma once
#include <lapilli/json.hpp>
#include <lapilli/url.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::actio {

//Actio の 1 ページの上限 (超えると 400)
inline constexpr int kTaskPageLimit = 500;
inline constexpr int kMaxTaskPages = 1000;

//1 ページの道: 呼ぶ側の絞り込み・ページの大きさ・続きなら cursor (URLSearchParams の set / delete と同じ)
std::string task_page_path(const lapilli::url::QueryList& query, const std::optional<std::string>& cursor);
//次のページの cursor (最後のページなら nullopt)
std::optional<std::string> next_task_cursor(const lapilli::Json& page);

//1 ページを取る (応答の本文)。失敗は投げる
using TaskPageFetch = std::function<lapilli::Json(const std::string& path)>;
//1 行を確かめて写す (zod の item)。形が違えば nullopt
using TaskItem = std::function<std::optional<lapilli::Json>(const lapilli::Json& item)>;
//ページごとの行。false を返すと読むのをやめる (TS 版の for await の break)
using TaskPageVisitor = std::function<bool(std::vector<lapilli::Json>&& tasks)>;

//ページを順に渡す (TS 版 actioTaskPages)。形が違えば "Invalid Actio task list response"
void for_each_task_page(const TaskPageFetch& fetch, const lapilli::url::QueryList& query, const TaskItem& item,
	const TaskPageVisitor& visit);
//全ページの行 (TS 版 readAllActioTasks)
std::vector<lapilli::Json> read_all_tasks(const TaskPageFetch& fetch, const lapilli::url::QueryList& query, const TaskItem& item);

//URLSearchParams#set (最初の同名を置き換え、残りの同名を消す。無ければ足す)
void query_set(lapilli::url::QueryList& query, const std::string& name, const std::string& value);

} // namespace concordia::actio
