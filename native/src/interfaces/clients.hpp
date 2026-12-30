// Domain: http-interface
// クライアントの鍵 (CLI・MCP が管理トークンの代わりに使う) と、鍵で書いた操作の記録。表は C++ 版だけの物。
// 平文は発行の答えにだけ出て、DB には SHA-256 だけを残す。人の権限 (human) は与えられない。
// Thread-safety: thread-safe (org::Store が守る)。
#pragma once
#include "interfaces/catalog.hpp"
#include "org/store.hpp"

#include <optional>
#include <string>
#include <vector>

namespace concordia::interfaces {

struct Client {
	std::string id;
	std::string name;
	std::vector<std::string> grants;	//"cards:read"・"*:read" など
	std::optional<std::string> owner_user_id;	//結んだ持ち主。読む物だけ、その人の分が見える

	[[nodiscard]] bool allows(const Operation& operation) const;
};

//形が正しく、与えてよい権限か
bool is_grant(std::string_view text);

class ClientStore {
public:
	ClientStore(lapilli::sqlite::Database db, org::Clock clock);

	struct Issued {
		Json client;
		std::string token;
	};
	Issued create(const std::string& name, const std::vector<std::string>& grants, const std::optional<std::string>& owner_user_id);
	//失効していない鍵だけ。最後に使った時刻も書く (1 分に 1 度まで)
	std::optional<Client> verify(const std::string& token);
	bool revoke(const std::string& id);
	Json list();

	void record_call(const std::string& client_id, const std::string& operation, int status);
	Json calls(std::int64_t limit);
	//90 日を過ぎた記録を消す
	void sweep();

private:
	org::Store store_;
	org::Clock clock_;
};

} // namespace concordia::interfaces
