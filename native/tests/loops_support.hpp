// Domain: workflow-loops
// ループの見える化のテストで使う道具: 使い捨ての DB に、元の台帳の表を「それぞれの持ち主の作り方」で作る。
#pragma once
#include "loops/model.hpp"
#include "org/store.hpp"
#include "settings_support.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace concordia::test {

inline constexpr std::int64_t kNoon = 1798167600000;	//2026-12-25 12:00 (日本時間)
inline constexpr std::int64_t kMinute = 60'000;
inline constexpr std::int64_t kHour = 60 * kMinute;
inline constexpr std::int64_t kDay = 24 * kHour;

//SQL を流すだけの DB
struct Ledgers {
	TempDb files;
	org::Store tables{files.open(), {}};

	std::int64_t run(const std::string& sql, const std::vector<Json>& params = {}) {
		return tables.write([&](org::Tx& tx) { return tx.exec(sql, params); });
	}
	template <class Ensure>
	void create(Ensure&& ensure) {
		auto db = files.open();
		ensure(db);
	}
	template <class Read>
	auto read(Read&& read) { return tables.read(std::forward<Read>(read)); }
};

inline loops::Item item(const std::string& key, const std::string& code, std::int64_t since = 0) {
	loops::Item out;
	out.key = key;
	out.project = "Cc";
	out.label = "題 " + key;
	out.code = code;
	if (since > 0) out.since = since;
	return out;
}

inline Json sprint_projection(const std::string& sprint, const std::string& phase, bool held = false, bool closed = false) {
	return Json{{"version", 1}, {"dialogueKey", "actio:team:" + sprint}, {"teamId", "team"}, {"sprintId", sprint}, {"sprintName", "秘密の名前 " + sprint}, {"phase", phase}, {"revision", 1},
		{"sourceFingerprint", std::string(64, 'a')}, {"held", held}, {"closed", closed}, {"reason", ""}, {"summary", ""}, {"taskIds", Json::array()}, {"actioPath", "/tasks/planning"}};
}

} // namespace concordia::test
