// Domain: governance
#include "staff/repository.hpp"

#include <algorithm>
#include <chrono>

namespace concordia::staff {

using lapilli::sqlite::Statement;

namespace {

constexpr const char* kCreate = R"SQL(
CREATE TABLE staff_members (
  platform         TEXT    NOT NULL,
  platform_user_id TEXT    NOT NULL,
  display_name     TEXT    NOT NULL DEFAULT '',
  profile_name     TEXT    NOT NULL DEFAULT '',
  role             TEXT    NOT NULL DEFAULT 'staff',
  note             TEXT    NOT NULL DEFAULT '',
  first_seen_at    INTEGER NOT NULL,
  last_seen_at     INTEGER NOT NULL,
  updated_at       INTEGER NOT NULL,
  PRIMARY KEY (platform, platform_user_id)
);
CREATE INDEX IF NOT EXISTS idx_staff_members_role ON staff_members(role, last_seen_at DESC);
)SQL";

const std::vector<std::string> kRequired = {
	"platform", "platform_user_id", "display_name", "profile_name", "role", "note", "first_seen_at", "last_seen_at", "updated_at",
};

constexpr const char* kColumns =
	"platform, platform_user_id, display_name, profile_name, role, note, first_seen_at, last_seen_at, updated_at";

std::string trim(std::string_view text) {
	const auto first = text.find_first_not_of(" \t\n\r\v\f");
	if (first == std::string_view::npos) return {};
	const auto last = text.find_last_not_of(" \t\n\r\v\f");
	return std::string(text.substr(first, last - first + 1));
}

std::optional<StaffMember> read_member(const Statement& s) {
	//platform が discord / slack 以外の行は名簿として扱わない (TS 版の型の外)
	const auto platform = parse_platform(s.column_text(0));
	if (!platform) return std::nullopt;
	StaffMember m;
	m.platform = *platform;
	m.platform_user_id = s.column_text(1);
	m.display_name = s.column_text(2);
	m.profile_name = s.column_text(3);
	//役職の列に想定外の値が入っていても権限を与えないよう staff に丸める
	m.role = parse_role(s.column_text(4)).value_or(StaffRole::staff);
	m.note = s.column_text(5);
	m.first_seen_at = s.column_int64(6);
	m.last_seen_at = s.column_int64(7);
	m.updated_at = s.column_int64(8);
	return m;
}

std::size_t role_index(StaffRole role) {
	switch (role) {
	case StaffRole::staff: return 0;
	case StaffRole::manager: return 1;
	case StaffRole::executive: return 2;
	}
	return 0;
}

} // namespace

void ensure_staff_schema(lapilli::sqlite::Database& db) {
	lapilli::sqlite::Transaction tx(db);
	const auto columns = db.table_columns("staff_members");
	if (columns.empty()) {
		db.exec(kCreate);
	} else {
		std::string missing;
		for (const auto& name : kRequired) {
			if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
		}
		if (!missing.empty()) throw StaffSchemaError("staff_members lacks columns: " + missing + " (apply the TS migrations first)");
	}
	tx.commit();
}

StaffRepository::StaffRepository(lapilli::sqlite::Database db, std::function<std::int64_t()> clock_ms)
	: db_(std::move(db)), clock_ms_(std::move(clock_ms)) {}

std::int64_t StaffRepository::now() const {
	if (clock_ms_) return clock_ms_();
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void StaffRepository::touch_locked(const TouchStaffMember& input, const std::string& user_id) {
	const auto at = now();
	auto stmt = db_.prepare(R"SQL(
INSERT INTO staff_members(platform, platform_user_id, display_name, profile_name, role, note, first_seen_at, last_seen_at, updated_at)
VALUES (?, ?, ?, ?, 'staff', '', ?, ?, ?)
ON CONFLICT(platform, platform_user_id) DO UPDATE SET
  display_name = CASE WHEN excluded.display_name <> '' THEN excluded.display_name ELSE staff_members.display_name END,
  profile_name = CASE WHEN excluded.profile_name <> '' THEN excluded.profile_name ELSE staff_members.profile_name END,
  last_seen_at = excluded.last_seen_at
)SQL");
	stmt.bind_all(std::string(platform_name(input.platform)), user_id, trim(input.display_name), trim(input.profile_name), at, at, at);
	stmt.step();
}

std::optional<StaffMember> StaffRepository::find_locked(Platform platform, std::string_view user_id) {
	const auto id = trim(user_id);
	if (id.empty()) return std::nullopt;
	auto stmt = db_.prepare(std::string("SELECT ") + kColumns + " FROM staff_members WHERE platform = ? AND platform_user_id = ?");
	stmt.bind_all(std::string(platform_name(platform)), id);
	auto row = stmt.first(read_member);
	return row ? *row : std::nullopt;
}

std::optional<StaffMember> StaffRepository::update_locked(Platform platform, std::string_view user_id, const StaffMemberPatch& patch) {
	const auto current = find_locked(platform, user_id);
	if (!current) return std::nullopt;
	auto stmt = db_.prepare("UPDATE staff_members SET role = ?, note = ?, updated_at = ? WHERE platform = ? AND platform_user_id = ?");
	stmt.bind_all(std::string(role_name(patch.role.value_or(current->role))), patch.note.value_or(current->note), now(),
		std::string(platform_name(platform)), current->platform_user_id);
	stmt.step();
	return find_locked(platform, current->platform_user_id);
}

std::optional<StaffMember> StaffRepository::touch(const TouchStaffMember& input) {
	const auto id = trim(input.platform_user_id);
	if (id.empty()) return std::nullopt;
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	touch_locked(input, id);
	auto out = find_locked(input.platform, id);
	tx.commit();
	return out;
}

std::optional<StaffMember> StaffRepository::find(Platform platform, std::string_view user_id) {
	const std::lock_guard lock(mutex_);
	return find_locked(platform, user_id);
}

std::optional<StaffRole> StaffRepository::role_of(Platform platform, std::string_view user_id) {
	const std::lock_guard lock(mutex_);
	const auto member = find_locked(platform, user_id);
	const std::optional<StaffRole> local = member ? std::optional<StaffRole>(member->role) : std::nullopt;
	std::optional<std::string> raw;
	if (!db_.table_columns("schema_meta").empty()) {
		auto stmt = db_.prepare("SELECT value FROM schema_meta WHERE key = ?");
		stmt.bind_all(std::string(kHqStaffRolesKey));
		raw = stmt.first([](const Statement& s) { return s.column_text(0); });
	}
	return higher_role(local, hq_role_of(parse_hq_staff_roles(raw), platform, trim(user_id)));
}

std::vector<StaffMember> StaffRepository::list(std::optional<Platform> platform) {
	const std::lock_guard lock(mutex_);
	std::vector<StaffMember> out;
	const std::string base = std::string("SELECT ") + kColumns + " FROM staff_members ";
	auto stmt = db_.prepare(platform ? base + "WHERE platform = ? ORDER BY last_seen_at DESC" : base + "ORDER BY last_seen_at DESC");
	if (platform) stmt.bind_all(std::string(platform_name(*platform)));
	stmt.for_each([&out](const Statement& s) {
		if (auto member = read_member(s)) out.push_back(std::move(*member));
	});
	return out;
}

std::optional<StaffMember> StaffRepository::update(Platform platform, std::string_view user_id, const StaffMemberPatch& patch) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	auto out = update_locked(platform, user_id, patch);
	tx.commit();
	return out;
}

std::optional<StaffMember> StaffRepository::upsert_manual(const TouchStaffMember& input, StaffRole role, const std::optional<std::string>& note) {
	const auto id = trim(input.platform_user_id);
	if (id.empty()) return std::nullopt;
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	touch_locked(input, id);
	const auto created = find_locked(input.platform, id);
	if (!created) return std::nullopt;
	auto out = update_locked(input.platform, created->platform_user_id, {role, note.value_or(created->note)});
	tx.commit();
	return out;
}

bool StaffRepository::remove(Platform platform, std::string_view user_id) {
	const auto id = trim(user_id);
	if (id.empty()) return false;
	const std::lock_guard lock(mutex_);
	auto stmt = db_.prepare("DELETE FROM staff_members WHERE platform = ? AND platform_user_id = ?");
	stmt.bind_all(std::string(platform_name(platform)), id);
	stmt.step();
	return db_.changes() > 0;
}

std::map<Platform, RoleCounts> StaffRepository::counts_locked() {
	std::map<Platform, RoleCounts> out{{Platform::discord, {0, 0, 0}}, {Platform::slack, {0, 0, 0}}};
	auto stmt = db_.prepare("SELECT platform, role, COUNT(*) FROM staff_members GROUP BY platform, role");
	stmt.for_each([&out](const Statement& s) {
		const auto platform = parse_platform(s.column_text(0));
		const auto role = parse_role(s.column_text(1));
		if (!platform || !role) return;
		out[*platform][role_index(*role)] = s.column_int64(2);
	});
	return out;
}

std::map<Platform, RoleCounts> StaffRepository::counts() {
	const std::lock_guard lock(mutex_);
	return counts_locked();
}

std::int64_t StaffRepository::count_by_capability(Platform platform, StaffCapability capability) {
	const std::lock_guard lock(mutex_);
	const auto by_role = counts_locked()[platform];
	std::int64_t total = 0;
	for (const auto role : kStaffRoles) {
		if (capability_allowed(role, capability)) total += by_role[role_index(role)];
	}
	return total;
}

} // namespace concordia::staff
