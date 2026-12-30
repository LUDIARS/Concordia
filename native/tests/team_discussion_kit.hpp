// Domain: team-discussion-conversation
// チームの議論のテストで共に使う期待値・偽の Discord・記録の置き場 (team_discussion・team_discussion_answer・team_discussion_sources)
#pragma once
#include "app/discussion_runtime.hpp"
#include "discussion/link_reader.hpp"
#include "discussion/local_search.hpp"
#include "org/registry.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"
#include "shared/text.hpp"
#include "shared/unicode.hpp"
#include "thinking_support.hpp"

#include <filesystem>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/process.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

namespace concordia::test::discussion_kit {

using namespace concordia;
using namespace concordia::discussion;
using concordia::knowledge_search::knowledge_terms;
using concordia::knowledge_search::normalize_tag;
using concordia::test::load_fixture;
using concordia::test::same;
using concordia::test::TempDb;

inline const Json& fixture() {
	static const Json kData = load_fixture("team-discussion.json");
	return kData;
}

inline std::string text(const Json& row, const char* key) { return row.at(key).is_null() ? std::string() : row.at(key).get<std::string>(); }
inline std::optional<std::string> maybe(const Json& row, const char* key) { return row.at(key).is_null() ? std::nullopt : std::optional(row.at(key).get<std::string>()); }
inline Json day_json(const Day& day) { return Json{{"date", day.date}, {"start", day.start}, {"end", day.end}}; }

inline std::vector<Material> materials(const Json& rows) {
	std::vector<Material> out;
	for (const auto& row : rows) out.push_back({text(row, "pageId"), text(row, "title"), text(row, "text"), maybe(row, "url")});
	return out;
}
inline Json material_json(const std::vector<Material>& pages) {
	Json out = Json::array();
	for (const auto& page : pages) out.push_back(Json{{"pageId", page.page_id}, {"title", page.title}, {"text", page.text}, {"url", page.url ? Json(*page.url) : Json(nullptr)}});
	return out;
}
inline Json answer_json(const Answer& answer) {
	if (answer.kind == Answer::Kind::reply) return Json{{"kind", "reply"}, {"content", answer.content}};
	return Json{{"kind", answer.kind == Answer::Kind::none ? "none" : "invalid"}};
}
inline Audience audience_of(const Json& row) { return row.at("audience") == "ai" ? Audience::ai : Audience::human; }

//期待値の道具の world と同じ Discord。書き込みは順に writes へ残す
struct FakeDiscord {
	std::int64_t now = 0;
	int next_id = 0;
	bool hidden = false;
	Json fail = Json::object();
	Json writes = Json::array();
	std::vector<Json> history;	//新しい順
	std::map<std::string, Json> current;	//読み直したときの投稿

	static std::string flake(std::int64_t at, int n) { return std::to_string(((at - 1420070400000LL) << 22) + n); }
	static lapilli::http::ClientResponse answer(int status, const Json& body) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.body = body.is_null() ? std::string() : lapilli::json::stringify(body);
		return out;
	}
	std::optional<lapilli::http::ClientResponse> failing(const std::string& name) {
		if (!fail.contains(name)) return std::nullopt;
		const auto what = fail.at(name);
		fail.erase(name);
		if (what.is_string()) throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "network");
		return answer(what.at("status"), Json{{"message", "x"}, {"code", what.at("code")}});
	}

	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const auto guild = fixture().at("guild").get<std::string>();
		const auto bot = fixture().at("bot").get<std::string>();
		const std::string base = "https://discord.com/api/v10";
		const auto path = request.url.substr(base.size(), request.url.find('?') - base.size());
		const auto parts = lapilli::text::split(path, '/');	//先頭は空
		const auto body = lapilli::json::try_parse(request.body).value_or(Json(nullptr));
		if (path == "/users/@me") return answer(200, Json{{"id", bot}});
		if (path == "/guilds/" + guild) return answer(200, Json{{"id", guild}, {"owner_id", "1"}, {"roles", Json::array({Json{{"id", guild}, {"name", "@everyone"}, {"permissions", hidden ? "1024" : "66560"}}})}});
		if (path == "/guilds/" + guild + "/members/" + bot) return answer(200, Json{{"user", Json{{"id", bot}}}, {"roles", Json::array()}});
		if (parts.size() < 3 || parts[1] != "channels") return answer(404, Json{{"code", 0}});
		const auto channel = parts[2];
		if (parts.size() == 3) {
			if (auto failed = failing("channel:" + channel)) return *failed;
			for (auto row : fixture().at("channels")) {
				if (row.at("id") != channel) continue;
				row["guild_id"] = guild;
				return answer(200, row);
			}
			return answer(404, Json{{"code", 10003}});
		}
		if (parts.size() > 5 && parts[5] == "reactions") {
			if (auto failed = failing("react")) return *failed;
			LAPILLI_CHECK_EQ(parts[6] + "/" + parts[7], "%F0%9F%A4%96/@me");
			writes.push_back(Json{{"op", "react"}, {"channel", channel}, {"message", parts[4]}, {"body", Json{{"emoji", "🤖"}}}});
			return answer(204, nullptr);
		}
		if (request.method == "GET" && parts.size() == 5) {
			if (auto failed = failing("message")) return *failed;
			return current.contains(parts[4]) ? answer(200, current.at(parts[4])) : answer(404, Json{{"code", 10008}});
		}
		if (request.method == "GET") {
			if (auto failed = failing("history")) return *failed;
			Json rows = Json::array();
			for (const auto& message : history) {
				if (message.at("channel") == channel) rows.push_back(message);
			}
			return answer(200, rows);
		}
		if (request.method == "PATCH") {
			if (auto failed = failing("edit")) return *failed;
			writes.push_back(Json{{"op", "edit"}, {"channel", channel}, {"message", parts[4]}, {"body", body}});
			return answer(200, Json{{"id", parts[4]}});
		}
		if (body.contains("message_reference")) {
			if (auto failed = failing("reply")) return *failed;
			writes.push_back(Json{{"op", "reply"}, {"channel", channel}, {"body", body}});
			return answer(200, Json{{"id", flake(now, 900 + ++next_id)}});
		}
		if (auto failed = failing("send")) return *failed;
		writes.push_back(Json{{"op", "send"}, {"channel", channel}, {"body", body}});
		const Json made{{"id", flake(now, 500 + ++next_id)}, {"channel", channel}, {"author", Json{{"id", bot}}}, {"embeds", body.at("embeds")}};
		history.insert(history.begin(), made);
		if (fail.contains("lost")) {
			fail.erase("lost");
			throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::timeout, "lost");
		}
		return answer(200, made);
	}
	std::shared_ptr<const teams::Guild> guild() {
		notify::DiscordRestConfig config;
		config.token = "t";
		return std::make_shared<const teams::Guild>(std::make_shared<const notify::DiscordRest>(config, [this](const auto& request) { return handle(request); }, [](auto) {}), fixture().at("guild").get<std::string>());
	}
};

struct World {
	TempDb files;
	FakeDiscord discord;
	std::unique_ptr<DiscussionStore> store;
	std::shared_ptr<const teams::Guild> guild;
	std::unique_ptr<PostCollector> collector;
	std::atomic<bool> stopping{false};
	Json warnings = Json::array();

	World() {
		auto org_db = files.open();
		org::ensure_schema(org_db);
		for (const auto& sql : fixture().at("seed")) org_db.exec(sql.get<std::string>());
		auto db = files.open();
		ensure_discussion_schema(db);
		guild = discord.guild();
		store = std::make_unique<DiscussionStore>(std::move(db), guild->id());
		collector = std::make_unique<PostCollector>(*store, guild);
	}
	void exec(const std::string& sql) {
		files.open().exec(sql);
	}
	Json rows(const std::string& table) {
		const auto integers = integer_columns();
		return Json(store->raw().read([&](org::Tx& tx) { return tx.query("SELECT * FROM " + table + " ORDER BY 1,2,3,4,5"); }));
	}
	Json take(Json& list) {
		Json out = std::move(list);
		list = Json::array();
		return out;
	}
};

} // namespace concordia::test::discussion_kit
