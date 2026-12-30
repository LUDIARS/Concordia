// Domain: governance
// 社員名簿 (staff_members) の保存 (TS 版 src/db/staff-repo.ts の写し)。
// 役職は人間が設定するもので、自動記録 (touch) では上書きしない。役職の列に想定外の値があれば staff に丸める。
// 表は TS 版と同じ形 (migration の後の形)。無ければ同じ形で作り、あれば要る列を確かめる (足りなければ起動しない)。
// 本社から配られた役職は schema_meta から読み、名簿の役職と比べて高いほうを返す (schema_meta が無ければ配られていない扱い)。
// 接続 1 本を mutex で守る。時刻は ms (TS 版の Date.now())。
#pragma once
#include "staff/authorization.hpp"
#include "staff/owner_principal.hpp"
#include "staff/roles.hpp"

#include <lapilli/sqlite.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::staff {

class StaffSchemaError : public std::runtime_error {
public:
	using std::runtime_error::runtime_error;
};

void ensure_staff_schema(lapilli::sqlite::Database& db);

struct StaffMember {
	Platform platform = Platform::discord;
	std::string platform_user_id;
	std::string display_name;
	std::string profile_name;
	StaffRole role = StaffRole::staff;
	std::string note;
	std::int64_t first_seen_at = 0;
	std::int64_t last_seen_at = 0;
	std::int64_t updated_at = 0;
};

struct TouchStaffMember {
	Platform platform = Platform::discord;
	std::string platform_user_id;
	std::string display_name;
	std::string profile_name;
};

struct StaffMemberPatch {
	std::optional<StaffRole> role;
	std::optional<std::string> note;
};

using RoleCounts = std::array<std::int64_t, 3>;	//staff / manager / executive の順

//Thread-safety: thread-safe (公開の操作は全部 mutex_ の中)。再入: clock_ms は鍵の中で呼ぶので、そこから呼び返さない
class StaffRepository {
public:
	//ensure_staff_schema を済ませた接続を渡す
	explicit StaffRepository(lapilli::sqlite::Database db, std::function<std::int64_t()> clock_ms = {});

	//LLM アクセスの記録。初回は staff で作り、以後は表示名・プロファイル名 (空でなければ)・最終アクセス時刻だけを更新する
	std::optional<StaffMember> touch(const TouchStaffMember& input);
	std::optional<StaffMember> find(Platform platform, std::string_view user_id);
	//権限の記録用の役職。未登録は nullopt。本社から配られた役職と比べて高いほう
	std::optional<StaffRole> role_of(Platform platform, std::string_view user_id);
	//最終アクセスの新しい順
	std::vector<StaffMember> list(std::optional<Platform> platform = std::nullopt);
	//役職 / メモの更新。無い行は作らない
	std::optional<StaffMember> update(Platform platform, std::string_view user_id, const StaffMemberPatch& patch);
	//手動の追加 (まだ発言していない人に役職を先付けする)。あれば役職とメモ (指定時) を更新する
	std::optional<StaffMember> upsert_manual(const TouchStaffMember& input, StaffRole role, const std::optional<std::string>& note);
	bool remove(Platform platform, std::string_view user_id);
	std::int64_t count_by_capability(Platform platform, StaffCapability capability);
	std::map<Platform, RoleCounts> counts();

private:
	std::int64_t now() const;
	void touch_locked(const TouchStaffMember& input, const std::string& user_id);
	std::optional<StaffMember> find_locked(Platform platform, std::string_view user_id);
	std::optional<StaffMember> update_locked(Platform platform, std::string_view user_id, const StaffMemberPatch& patch);
	std::map<Platform, RoleCounts> counts_locked();

	std::mutex mutex_;
	lapilli::sqlite::Database db_;
	std::function<std::int64_t()> clock_ms_;
};

} // namespace concordia::staff
