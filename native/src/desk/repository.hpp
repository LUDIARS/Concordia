// Domain: request-desk
// desk_requests の保存 (TS 版 src/desk/repository.ts の写し)。遷移は revision の CAS で行い、負けたら nullopt を返す。
// 表は TS 版の移行 156 (v5-desk-cards) と 162 (desk-actio-routing) の後の形。無ければ同じ形で作り、あれば列を確かめる。
// C++ 版で足す列 requester_trusted (持ち主からの依頼か) だけは無ければ ALTER TABLE ADD COLUMN で足す (TS 版は読まない)。
// 接続 1 本を mutex で守る (HTTP の糸・振り分けの糸・Discord の糸から呼ぶ)。
#pragma once
#include "desk/policy.hpp"

#include <lapilli/sqlite.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::desk {

class DeskSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_desk_schema(lapilli::sqlite::Database& db);

struct NewDeskRequest {
	std::string id;
	std::string request_key;
	std::string origin;
	std::string requester;
	std::string provider;
	std::string body;
	std::int64_t routing_enabled = 1;
	std::optional<std::string> requested_project;
	bool requester_trusted = false;
};

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: 呼び返しは無い
class DeskRepository {
public:
	//ensure_desk_schema を済ませた接続を渡す
	explicit DeskRepository(lapilli::sqlite::Database db);

	std::optional<DeskRequest> find(const std::string& id);
	std::optional<DeskRequest> find_by_key(const std::string& key);
	//新しい順
	std::vector<DeskRequest> list(std::int64_t limit);
	//振り分けの対象で、予定の時刻を過ぎた最初の 1 件 (TS 版 dueForRouting)
	std::optional<DeskRequest> due_for_routing(std::int64_t now);
	//確認の要る依頼 (カードの出所、古い順)
	std::vector<DeskRequest> routing_issues();
	//同じ受付キーが既にあれば Error (SQLITE_CONSTRAINT) を投げる
	DeskRequest insert(const NewDeskRequest& input, std::int64_t now);
	//許されない遷移・他者が先に進めた (revision 違い) なら nullopt
	std::optional<DeskRequest> transition(const DeskRequest& current, const DeskRequestPatch& patch, std::int64_t now);
	//Discord の依頼スレッドを覚える。既に別のスレッドがあれば変えない
	bool attach_thread(const std::string& id, const std::string& thread_id);

private:
	std::optional<DeskRequest> find_locked(const std::string& id);
	std::mutex mutex_;
	lapilli::sqlite::Database db_;
};

} // namespace concordia::desk
