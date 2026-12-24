// Domain: governance
// 組織の登録簿 (部署・チーム・依頼者メモ・子会社) の表と、その読み書きの土台 (計画の決定 59、P9)。
// 表は TS 版 (src/db/schema.ts) と同じ形。無ければ同じ形で作り、あれば要る列を確かめる (移行の台帳は回さない)。
// 口は行をそのまま JSON で返すので、行は列の順の JSON で持つ。値は必ず bind で渡す。
// Thread-safety: thread-safe (1 つの Database を mutex で守る。transaction の中では渡された Tx だけを使う)
#pragma once
#include <lapilli/json.hpp>
#include <lapilli/sqlite.hpp>

#include <concepts>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace concordia::org {

using lapilli::json::Json;

//表が無ければ作る。あるのに列が足りなければ std::runtime_error (TS 版の移行が済んでいない DB)
void ensure_schema(lapilli::sqlite::Database& db);
//1 つの表について同じことをする。ddl は表と索引
void ensure_table(lapilli::sqlite::Database& db, const char* name, const char* ddl);

//C++ 版が書かない TS 版の表 (use_cases・delegation_templates・subsidiary_delegations) があるか
bool has_table(lapilli::sqlite::Database& db, const std::string& table);

//mutex を持った状態で SQL を流す口。Store::read / write が渡す
class Tx {
public:
	Tx(lapilli::sqlite::Database& db, const std::vector<std::string>& integers) : db_(db), integers_(integers) {}
	//SELECT。params は文字列・数・null だけ。行は列の順の JSON (数の列は Store に渡した物か integers に挙げた物)
	std::vector<Json> query(const std::string& sql, const std::vector<Json>& params = {}, const std::vector<std::string>& integers = {});
	std::optional<Json> first(const std::string& sql, const std::vector<Json>& params = {}, const std::vector<std::string>& integers = {});
	//変えた行数
	std::int64_t exec(const std::string& sql, const std::vector<Json>& params = {});
	bool has_table(const std::string& table) { return org::has_table(db_, table); }

private:
	lapilli::sqlite::Database& db_;
	const std::vector<std::string>& integers_;
};

//組織の表で数として読む列 (時刻は epoch ms)
const std::vector<std::string>& integer_columns();

class Store {
public:
	//integers は数として読む列の名前
	explicit Store(lapilli::sqlite::Database db, std::vector<std::string> integers = integer_columns()) : db_(std::move(db)), integers_(std::move(integers)) {}

	template <std::invocable<Tx&> F>
	auto read(F&& run) {
		const std::lock_guard lock(mutex_);
		Tx tx(db_, integers_);
		return std::forward<F>(run)(tx);
	}
	//BEGIN IMMEDIATE の中で行う。run が投げれば戻す
	template <std::invocable<Tx&> F>
	auto write(F&& run) {
		const std::lock_guard lock(mutex_);
		lapilli::sqlite::Transaction guard(db_);
		Tx tx(db_, integers_);
		auto result = std::forward<F>(run)(tx);
		guard.commit();
		return result;
	}

private:
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::vector<std::string> integers_;
};

//行の列を読む小さな口
std::optional<std::string> text_of(const Json& row, const char* column);
inline Json or_null(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

//ID に付ける uuid (ハイフン無し) と今の時刻。テストで差し替える
struct Clock {
	std::function<std::int64_t()> now_ms;
	std::function<std::string()> new_uuid;	//ハイフン付きの uuid

	[[nodiscard]] std::string id(const std::string& prefix) const;
};

} // namespace concordia::org
