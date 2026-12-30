// Domain: data-retention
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

bool has_web_push_users(Database& db, std::string_view platform) {
	return platform == "cernere" && !db.table_columns("web_push_subscription_users").empty();
}

bool has_team_discussion(Database& db, std::string_view platform) {
	return platform == "discord" && !db.table_columns("team_discussion_messages").empty();
}

bool has_knowledge_search(Database& db, std::string_view platform) {
	return platform == "slack" && !db.table_columns("knowledge_search_requests").empty();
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
	if (has_web_push_users(db, platform)) {
		out.web_push = Json::array();
		auto bound = db.prepare("SELECT client_id, bound_at FROM web_push_subscription_users WHERE user_id = ? ORDER BY bound_at, client_id");
		bound.bind_all(user_id);
		bound.for_each([&out](const lapilli::sqlite::Statement& row) {
			out.web_push->push_back(Json{{"client_id", row.column_text(0)}, {"bound_at", row.column_int64(1)}});
		});
	}
	if (has_team_discussion(db, platform)) {
		out.team_discussion = Json::array();
		auto posts = db.prepare("SELECT team_id, channel_id, message_id, content, revision FROM team_discussion_messages WHERE author_id = ?");
		posts.bind_all(user_id);
		posts.for_each([&out](const lapilli::sqlite::Statement& row) {
			out.team_discussion->push_back(Json{{"team_id", row.column_text(0)}, {"channel_id", row.column_text(1)}, {"message_id", row.column_text(2)},
				{"content", row.column_text(3)}, {"revision", row.column_int64(4)}});
		});
	}
	if (has_knowledge_search(db, platform)) {
		out.knowledge_search = Json::array();
		auto requests = db.prepare("SELECT id, channel, query, state, received_at FROM knowledge_search_requests WHERE user_id = ? ORDER BY id");
		requests.bind_all(user_id);
		requests.for_each([&out](const lapilli::sqlite::Statement& row) {
			out.knowledge_search->push_back(Json{{"id", row.column_int64(0)}, {"channel", row.column_text(1)}, {"query", row.column_text(2)}, {"state", row.column_text(3)}, {"received_at", row.column_int64(4)}});
		});
	}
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

PersonErased erase_person(Database& db, const std::string& platform, const std::string& user_id, std::int64_t now_ms) {
	//Cernere の利用者は名簿に無い。購読の表も無ければ消す物が無く、実行記録も残さない (TS 版の Cernere の分も残さない)
	if (platform == "cernere" && !has_web_push_users(db, platform)) return {};
	lapilli::sqlite::Transaction transaction(db);
	PersonErased erased;
	Json counts = Json::object();
	if (roster_platform(platform)) {
		auto remove = db.prepare("DELETE FROM staff_members WHERE platform = ? AND platform_user_id = ?");
		remove.bind_all(platform, user_id);
		erased.staff_members = static_cast<std::int64_t>(remove.run().changes);
	}
	if (has_web_push_users(db, platform)) {
		//購読そのものも消す (この人のブラウザへ共有の知らせも送らない)
		auto subscriptions = db.prepare("DELETE FROM web_push_subscriptions WHERE endpoint IN (SELECT endpoint FROM web_push_subscription_users WHERE user_id = ?)");
		subscriptions.bind_all(user_id);
		erased.web_push = static_cast<std::int64_t>(subscriptions.run().changes);
		auto users = db.prepare("DELETE FROM web_push_subscription_users WHERE user_id = ?");
		users.bind_all(user_id);
		users.run();
		counts[kPersonStoreWebPush] = *erased.web_push;
	} else {
		counts[kPersonStoreStaffMembers] = erased.staff_members;
	}
	if (has_team_discussion(db, platform)) {
		auto posts = db.prepare("UPDATE team_discussion_messages SET content = '', author_id = 'redacted' WHERE author_id = ?");
		posts.bind_all(user_id);
		erased.team_discussion = static_cast<std::int64_t>(posts.run().changes);
		counts[kPersonStoreTeamDiscussion] = *erased.team_discussion;
	}
	if (has_knowledge_search(db, platform)) {
		auto requests = db.prepare("UPDATE knowledge_search_requests SET query = '', trial_context = NULL, user_id = NULL WHERE user_id = ?");
		requests.bind_all(user_id);
		erased.knowledge_search = static_cast<std::int64_t>(requests.run().changes);
		counts[kPersonStoreKnowledgeSearch] = *erased.knowledge_search;
	}
	//件数は C++ 版が触った保管庫の分だけ (TS 版は全部の保管庫を 0 で並べる)
	auto record = db.prepare("INSERT INTO privacy_erasure_log (kind, platform, counts_json, created_at) VALUES ('person_erase', ?, ?, ?)");
	record.bind_all(platform, lapilli::json::stringify(counts), now_ms);
	record.run();
	transaction.commit();
	return erased;
}

} // namespace concordia::retention
