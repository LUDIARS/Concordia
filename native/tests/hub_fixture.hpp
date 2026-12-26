// Domain: service-hub
// Hub のテストで使う、型に合う hub-status の応答 (spec/design/hub-status.md §2 の例と同じ形)
#pragma once
#include <lapilli/json.hpp>

#include <string>

namespace concordia::test {

inline lapilli::Json sample_status(const std::string& code = "actio", const std::string& observed = "2026-12-14T09:00:00.000Z") {
	return lapilli::Json::parse(R"({
		"schema": "ludiars.hub-status/v1",
		"service": { "code": ")" + code + R"(", "name": "Actio", "version": "2.4.0", "revision": "1a2b3c4" },
		"observedAt": ")" + observed + R"(",
		"state": "ok",
		"summary": "未着手 12 件、進行中 3 件",
		"metrics": [
			{ "key": "tasks.pending", "label": "未着手", "value": 12, "unit": "件" },
			{ "key": "tasks.in_progress", "label": "進行中", "value": 3, "unit": "件" }
		],
		"attention": [
			{ "id": "task:5075ba3e", "kind": "human_judgment", "title": "仕様の選択が要る",
			  "since": "2026-12-14T08:12:00.000Z", "link": "https://example.test/tasks/5075ba3e", "owner": null }
		],
		"links": { "ui": "https://example.test/" },
		"futureField": { "ignored": true }
	})");
}

//2026-12-14T09:00:00.000Z
inline constexpr std::int64_t kObservedMs = 1797238800000;

} // namespace concordia::test
