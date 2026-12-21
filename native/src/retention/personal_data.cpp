// 人ごとの個人データの書き出しと削除 (P7k)。説明は personal_data.hpp。
#include "retention/personal_data.hpp"

#include "shared/iso_time.hpp"

namespace concordia::retention {

namespace {

using lapilli::Json;
using lapilli::sqlite::Database;

bool alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool all_of(std::string_view text, std::size_t max, bool (*allowed)(char)) {
	if (text.empty() || text.size() > max) return false;
	for (const char c : text) {
		if (!allowed(c)) return false;
	}
	return true;
}

bool roster_platform(std::string_view platform) { return platform == "discord" || platform == "slack"; }

} // namespace

bool is_person_id(std::string_view platform, std::string_view user_id) {
	if (platform == "github") return all_of(user_id, 39, [](char c) { return alnum(c) || c == '-'; });
	if (platform == "cernere") return all_of(user_id, 128, [](char c) { return alnum(c) || c == '.' || c == '_' || c == ':' || c == '-'; });
	return all_of(user_id, 64, alnum);
}

const std::vector<std::string>& ts_only_person_stores() {
	static const std::vector<std::string> stores = {"chat_messages", "session_messages", "session_events", "conversation_inputs",
		"chat_message_reactions", "team_discussion_messages", "subsidiary_requests", "knowledge_search_requests", "participants", "requester_profiles",
		"consultation_intakes", "bounty_reporters", "private_consultations", "hideouts", "github_actors", "sessions", "consult_intake_vouchers",
		"consult_requester_blocks", "org_budget_person_links", "org_budget_people", "org_budget_limits", "org_budget_usage", "org_budget_reservations",
		"org_budget_ledger", "org_budget_refusals", "org_budget_admin_log"};
	return stores;
}

PersonExport export_person(Database& db, const std::string& platform, const std::string& user_id, std::int64_t now_ms) {
	PersonExport out;
	out.platform = platform;
	out.platform_user_id = user_id;
	out.exported_at = shared::format_iso_ms(now_ms);
	if (!roster_platform(platform)) return out;
	auto statement = db.prepare(
		"SELECT platform, platform_user_id, display_name, profile_name, role, note, first_seen_at, last_seen_at, updated_at FROM staff_members "
		"WHERE platform = ? AND platform_user_id = ?");
	statement.bind_all(platform, user_id);
	statement.for_each([&out](const lapilli::sqlite::Statement& row) {
		out.staff_members.push_back(Json{{"platform", row.column_text(0)}, {"platform_user_id", row.column_text(1)}, {"display_name", row.column_text(2)},
			{"profile_name", row.column_text(3)}, {"role", row.column_text(4)}, {"note", row.column_text(5)}, {"first_seen_at", row.column_int64(6)},
			{"last_seen_at", row.column_int64(7)}, {"updated_at", row.column_int64(8)}});
	});
	return out;
}

std::int64_t erase_person(Database& db, const std::string& platform, const std::string& user_id, std::int64_t now_ms) {
	lapilli::sqlite::Transaction transaction(db);
	std::int64_t erased = 0;
	if (roster_platform(platform)) {
		auto remove = db.prepare("DELETE FROM staff_members WHERE platform = ? AND platform_user_id = ?");
		remove.bind_all(platform, user_id);
		erased = static_cast<std::int64_t>(remove.run().changes);
	}
	//件数は C++ 版が触った保管庫の分だけ (TS 版は全部の保管庫を 0 で並べる)
	auto record = db.prepare("INSERT INTO privacy_erasure_log (kind, platform, counts_json, created_at) VALUES ('person_erase', ?, ?, ?)");
	record.bind_all(platform, lapilli::json::stringify(Json{{kPersonStoreStaffMembers, erased}}), now_ms);
	record.run();
	transaction.commit();
	return erased;
}

} // namespace concordia::retention
