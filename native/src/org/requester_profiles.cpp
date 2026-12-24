// Domain: governance
// 依頼者メモ (TS 版 src/db/requester-profiles-repo.ts の写し)。中身は記録や知らせに出さない (CC-DLG-INV-04)
#include "org/registry.hpp"

namespace concordia::org {

std::vector<Json> list_requester_profiles(Store& store, const std::optional<std::string>& subsidiary_id) {
	return store.read([&](Tx& tx) {
		return tx.query("SELECT * FROM requester_profiles WHERE subsidiary_id IS ? ORDER BY display_name, platform_user_id", {or_null(subsidiary_id)});
	});
}

Json put_requester_profile(Store& store, const Clock& clock, const Json& input) {
	return store.write([&](Tx& tx) {
		const auto existing = tx.first("SELECT * FROM requester_profiles WHERE subsidiary_id IS ? AND platform = ? AND platform_user_id = ?",
			{input.at("subsidiary_id"), input.at("platform"), input.at("platform_user_id")});
		const auto field = [&](const char* name) { return input.contains(name) ? input.at(name) : existing ? existing->at(name) : Json(""); };
		const auto now = clock.now_ms();
		const auto id = existing ? existing->at("id").get<std::string>() : clock.id("rp_");
		if (existing) {
			tx.exec("UPDATE requester_profiles SET display_name = ?, skill_level = ?, role_title = ?, activities = ?, notes = ?, updated_at = ? WHERE id = ?",
				{field("display_name"), field("skill_level"), field("role_title"), field("activities"), field("notes"), now, id});
		} else {
			tx.exec("INSERT INTO requester_profiles(id, subsidiary_id, platform, platform_user_id, display_name, skill_level, role_title, activities, notes, created_at, "
					"updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
				{id, input.at("subsidiary_id"), input.at("platform"), input.at("platform_user_id"), field("display_name"), field("skill_level"), field("role_title"),
					field("activities"), field("notes"), now, now});
		}
		return tx.first("SELECT * FROM requester_profiles WHERE id = ?", {id}).value();
	});
}

bool delete_requester_profile(Store& store, const std::string& id) {
	return store.write([&](Tx& tx) { return tx.exec("DELETE FROM requester_profiles WHERE id = ?", {id}) > 0; });
}

} // namespace concordia::org
