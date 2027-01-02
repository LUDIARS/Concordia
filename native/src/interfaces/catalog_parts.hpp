// Domain: http-interface
// 操作の一覧の行を書く時の言葉 (catalog_table.cpp と、画面のための catalog_screens_*.cpp が使う)。
// Thread-safety: 純関数だけ
#pragma once
#include "interfaces/catalog.hpp"

#include <utility>

namespace concordia::interfaces {

inline Input in_path(const char* name, std::size_t max = 200) { return {Where::Path, text(name, 1, max)}; }
inline Input query(Field field) { return {Where::Query, optional(std::move(field))}; }
inline Input body(Field field) { return {Where::Body, std::move(field)}; }
inline Input body_optional(Field field) { return {Where::Body, optional(std::move(field))}; }

inline Input limit(std::int64_t max) { return query(integer("limit", 1, max)); }
inline Input request_id(const char* name) { return body(described(text(name, 1, 100), "送り直しても 1 度だけにするための ID。結果が分からないときは同じ ID で送り直す")); }

inline Operation read(const char* group, const char* verb, const char* path, const char* summary, std::vector<Input> inputs = {}) {
	return {group, verb, Level::Read, "GET", path, summary, std::move(inputs), Json(nullptr), ""};
}
inline Operation write(const char* group, const char* verb, const char* method, const char* path, const char* summary, std::vector<Input> inputs = {}) {
	return {group, verb, Level::Write, method, path, summary, std::move(inputs), Json(nullptr), ""};
}
inline Operation human(const char* group, const char* verb, const char* method, const char* path, const char* summary, std::vector<Input> inputs = {}, Json fixed = Json(nullptr)) {
	return {group, verb, Level::Human, method, path, summary, std::move(inputs), std::move(fixed), ""};
}
inline Operation web_only(Operation operation, const char* reason) {
	operation.web_only = reason;
	return operation;
}
//画面だけが使う操作。CLI・MCP・クライアントの鍵・Cc の AI・個人の画面には出ない。許すかどうかは、今までどおり口の側が決める
inline constexpr const char* kScreenOnly = "Cc の画面から使う物";
inline Operation screen(Operation operation) { return web_only(std::move(operation), kScreenOnly); }

//画面のまとまりごとの行
void add_screens_control(std::vector<Operation>& out);
void add_screens_review(std::vector<Operation>& out);
void add_screens_talk(std::vector<Operation>& out);
void add_screens_org(std::vector<Operation>& out);
void add_screens_settings(std::vector<Operation>& out);

} // namespace concordia::interfaces
