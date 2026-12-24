// Domain: sprint-dialogues
// P9 の 4 段め (計画の決定 62): スプリントの判断の口・台帳・Discord への配達・ボタンと窓が TS 版 (native/parity/tools/sprints.mjs) と同じか。
// Discord は期待値と同じ状態を REST の形で返す偽物。守りと書き込みの切り替えは C++ 版のテストで見る。
#include "http/sprint_routes.hpp"
#include "settings_support.hpp"
#include "shared/number_text.hpp"
#include "sprints/delivery.hpp"
#include "sprints/input.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <regex>

using namespace concordia;
using namespace concordia::test;

namespace {

const std::string kGuild = "100000000000000001";
const std::string kBot = "100000000000000060";
const std::string kUser = "100000000000000050";
constexpr std::size_t kArchivedPage = 2;	//期待値の偽物と同じ頁の大きさ

struct FakeDiscord {
	Json state;
	Json fail = Json::object();
	long long next_id = 0;

	static lapilli::http::ClientResponse answer(int status, const Json& body) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.body = lapilli::json::stringify(body);
		return out;
	}
	std::string new_id() { return std::to_string(next_id++); }
	Json* thread(const std::string& id) {
		for (auto& row : state.at("threads")) {
			if (row.at("id") == id) return &row;
		}
		return nullptr;
	}
	static Json thread_json(const Json& row) {
		return Json{{"id", row.at("id")}, {"guild_id", kGuild}, {"parent_id", row.at("parent")}, {"name", row.at("name")},
			{"thread_metadata", Json{{"archived", row.at("archived")}, {"archive_timestamp", row.value("archived_at", Json("2026-12-01T00:00:00.000Z"))}}}};
	}
	static Json message_json(const Json& row) {
		Json out{{"id", row.at("id")}, {"author", Json{{"id", row.at("author")}}}, {"content", row.at("content")}};
		if (row.contains("webhook")) out["webhook_id"] = row.at("webhook");
		return out;
	}
	//1 回だけ落とす。lost は書いた後に応答を失う
	lapilli::http::ClientResponse write(const char* op, const std::function<Json()>& run) {
		const auto failing = fail.value(op, Json(nullptr));
		fail.erase(op);
		if (failing.is_number()) return answer(failing.get<int>(), Json{{"message", "x"}});
		auto body = run();
		if (failing == "lost") throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::timeout, "response lost");
		return answer(200, body);
	}

	Json active(const std::string&) {
		Json rows = Json::array();
		for (const auto& row : state.at("threads")) {
			if (row.at("archived") == false) rows.push_back(thread_json(row));
		}
		return Json{{"threads", rows}};
	}
	Json archived(const std::string& forum, const std::string& before) {
		std::vector<Json> rows;
		for (const auto& row : state.at("threads")) {
			if (row.at("parent") == forum && row.at("archived") == true && (before.empty() || row.at("archived_at").get<std::string>() < before)) rows.push_back(row);
		}
		std::sort(rows.begin(), rows.end(), [](const Json& a, const Json& b) { return a.at("archived_at").get<std::string>() > b.at("archived_at").get<std::string>(); });
		Json out = Json::array();
		for (std::size_t i = 0; i < std::min(rows.size(), kArchivedPage); ++i) out.push_back(thread_json(rows[i]));
		return Json{{"threads", out}, {"has_more", rows.size() > kArchivedPage}};
	}
	static Json history(const Json& thread, const std::string& before, std::size_t limit) {
		Json out = Json::array();
		bool open = before.empty();
		for (auto it = thread.at("messages").rbegin(); it != thread.at("messages").rend() && out.size() < limit; ++it) {
			if (open) out.push_back(message_json(*it));
			else open = it->at("id") == before;
		}
		return out;
	}
	Json post(Json& thread, const lapilli::http::ClientRequest& request) {
		Json body;
		Json file = nullptr;
		if (request.form) {
			body = lapilli::json::parse(request.form->at(0).bytes);
			file = request.form->at(1).bytes;
		} else {
			body = lapilli::json::parse(request.body);
		}
		LAPILLI_CHECK(body.at("enforce_nonce") == true);
		LAPILLI_CHECK(body.at("allowed_mentions").at("parse").empty());
		thread["messages"].push_back(Json{{"id", new_id()}, {"author", kBot}, {"content", body.at("content")}, {"nonce", body.at("nonce")}, {"file", file}});
		return message_json(thread["messages"].back());
	}

	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const auto target = request.url.substr(notify::kDiscordApiBase.size());
		const auto mark = target.find('?');
		const auto path = target.substr(0, mark);
		const auto query = lapilli::url::parse_query(mark == std::string::npos ? "" : target.substr(mark + 1));
		const auto before = lapilli::url::query_get(query, "before").value_or("");
		const auto parts = lapilli::text::split(path.substr(1), '/');
		const auto& method = request.method;
		if (path == "/users/@me") return answer(200, Json{{"id", kBot}});
		if (path == "/guilds/" + kGuild + "/threads/active") return answer(200, active(""));
		if (path == "/guilds/" + kGuild + "/channels") {
			if (method == "GET") return answer(200, state.at("channels"));
			return write("forum", [&] {
				const auto body = lapilli::json::parse(request.body);
				state["channels"].push_back(Json{{"id", new_id()}, {"type", body.at("type")}, {"name", body.at("name")}, {"topic", body.at("topic")}, {"parent_id", body.at("parent_id")}});
				return state["channels"].back();
			});
		}
		if (path.ends_with("/threads/archived/public")) return answer(200, archived(parts[1], before));
		if (parts.size() == 3 && parts[2] == "threads") {
			return write("thread", [&] {
				const auto body = lapilli::json::parse(request.body);
				const auto id = new_id();
				state["threads"].push_back(Json{{"id", id}, {"name", body.at("name")}, {"parent", parts[1]}, {"archived", false},
					{"messages", Json::array({Json{{"id", id}, {"author", kBot}, {"content", body.at("message").at("content")}, {"components", body.at("message").at("components")}}})}});
				return thread_json(state["threads"].back());
			});
		}
		auto* row = thread(parts[1]);
		if (!row) return answer(404, Json{{"message", "x"}});
		if (parts.size() == 2) {
			if (method == "PATCH") (*row)["archived"] = lapilli::json::parse(request.body).at("archived");
			return answer(200, thread_json(*row));
		}
		if (parts.size() == 3 && method == "POST") return write("send", [&] { return post(*row, request); });
		if (parts.size() == 3) return answer(200, history(*row, before, static_cast<std::size_t>(shared::require_integer<int>(lapilli::url::query_get(query, "limit").value()))));
		for (auto& message : row->at("messages")) {
			if (message.at("id") != parts[3]) continue;
			if (method == "GET") return answer(200, message_json(message));
			return write("edit", [&] {
				const auto body = lapilli::json::parse(request.body);
				message["content"] = body.at("content");
				message["components"] = body.at("components");
				return message_json(message);
			});
		}
		return answer(404, Json{{"message", "x"}});
	}
};

lapilli::http::ServerRequest request_of(const std::string& method, const std::string& target, const Json& body = nullptr) {
	lapilli::http::ServerRequest request;
	const auto mark = target.find('?');
	request.method = method;
	request.path = target.substr(0, mark);
	request.query = mark == std::string::npos ? "" : target.substr(mark + 1);
	request.remote_address = "127.0.0.1";
	if (!body.is_null()) request.body = lapilli::json::stringify(body);
	return request;
}

//Discord の失敗の文は TS 版 (discord.js) と違うので、そろえてから比べる
Json normal(const Json& value) {
	static const std::regex kFailure("Error: discord (responded [0-9]+|request failed: [a-z_ ]+)");
	return lapilli::json::parse(std::regex_replace(lapilli::json::stringify(value), kFailure, "Discord"));
}

struct World {
	TempDb files;
	std::int64_t now = 0;
	FakeDiscord discord;
	std::vector<std::string> tickets;
	std::unique_ptr<sprints::Ledger> ledger;
	std::unique_ptr<sprints::Delivery> delivery;
	http::SprintRouteDeps routes;
	sprints::InputDeps input;

	World() {
		auto db = files.open();
		sprints::ensure_schema(db);
		ledger = std::make_unique<sprints::Ledger>(std::move(db), [this] { return now; });
		routes = {ledger.get(), true};
		notify::DiscordRestConfig config;
		config.token = "t";
		sprints::DeliveryDeps deps;
		deps.ledger = ledger.get();
		deps.forum.emplace(std::make_shared<const notify::DiscordRest>(config, [this](const lapilli::http::ClientRequest& r) { return discord.handle(r); }), kGuild);
		deps.parent_id = [] { return std::optional<std::string>("100000000000000090"); };
		deps.origin = "https://actio.example";
		deps.stopped = [] { return false; };
		deps.log = [](const std::string& line) { std::cerr << line << "\n"; };
		delivery = std::make_unique<sprints::Delivery>(std::move(deps));
		input = {ledger.get(), kGuild, [](const std::string& user) { return user == kUser; }, [this] { return now; },
			[this] {
				tickets.push_back("ticket-" + std::to_string(tickets.size() + 1));
				return tickets.back();
			}};
	}
};

//券の番号は、窓に出た順に期待値と対応させる (承認の券は表に出ない)
struct Tickets {
	std::vector<std::string> seen;
	std::string real(const std::string& custom) const {
		const auto at = custom.find("{ticket");
		return at == std::string::npos ? custom : custom.substr(0, at) + seen.at(shared::require_integer<unsigned long>(custom.substr(at + 7, custom.find('}', at) - at - 7)) - 1);
	}
	Json shown(Json data) {
		if (!data.contains("custom_id")) return data;
		seen.push_back(data.at("custom_id").get<std::string>().substr(4));
		data["custom_id"] = "sdm:{ticket" + std::to_string(seen.size()) + "}";
		return data;
	}
};

Json interaction_json(const Json& step, const std::string& custom_id, bool modal) {
	Json data{{"custom_id", custom_id}};
	if (modal) {
		data["components"] = Json::array();
		for (const auto& [name, value] : step.at("fields").items()) {
			data["components"].push_back(Json{{"type", 1}, {"components", Json::array({Json{{"type", 4}, {"custom_id", name}, {"value", value}}})}});
		}
	} else {
		data["component_type"] = 2;
	}
	return Json{{"type", modal ? 5 : 3}, {"id", step.at("id")}, {"token", "tok"}, {"application_id", "100000000000000002"}, {"guild_id", step.at("guild")}, {"channel_id", step.at("channel")},
		{"member", Json{{"user", Json{{"id", step.at("user")}}}}}, {"message", Json{{"id", step.at("message")}}}, {"data", data}};
}

Json interact(World& world, Tickets& tickets, const Json& step) {
	const bool modal = step.contains("modal");
	const auto custom = tickets.real(step.at(modal ? "modal" : "press").get<std::string>());
	const auto data = interaction_json(step, custom, modal);
	std::optional<Json> answer;
	if (modal) {
		const auto submit = notify::parse_modal_submit(data);
		LAPILLI_CHECK(submit.has_value());
		answer = sprints::answer_modal(world.input, *submit);
	} else {
		const auto press = notify::parse_component_interaction(data);
		LAPILLI_CHECK(press.has_value());
		answer = sprints::answer_button(world.input, *press);
	}
	LAPILLI_CHECK(answer.has_value());
	if (answer->at("type") == 9) return Json{{"modal", tickets.shown(answer->at("data"))}};
	LAPILLI_CHECK_EQ(answer->at("data").at("flags").get<int>(), 64);
	return Json{{"message", answer->at("data").at("content")}};
}

Json tick(World& world, const Json& step) {
	if (step.contains("seeded")) world.discord.state = step.at("seeded");
	world.discord.fail = step.at("fail");
	world.discord.next_id = shared::require_integer<long long>(step.at("next").get<std::string>());
	world.delivery->deliver();
	Json dialogues = Json::array();
	for (const auto& d : world.ledger->list()) {
		dialogues.push_back(Json{{"status", d.delivery_status}, {"error", d.last_error ? Json(*d.last_error) : Json(nullptr)}, {"delivered", d.delivered_revision}});
	}
	return Json{{"state", world.discord.state}, {"dialogues", dialogues}};
}

Json projection() {
	return Json{{"version", 1}, {"dialogueKey", "actio:t:s"}, {"teamId", "t"}, {"sprintId", "s"}, {"sprintName", "一"}, {"phase", "planning"}, {"revision", 1},
		{"sourceFingerprint", std::string(64, 'a')}, {"held", false}, {"closed", false}, {"reason", ""}, {"summary", ""}, {"taskIds", Json::array()}, {"actioPath", "/tasks/planning"}};
}

} // namespace

LAPILLI_TEST("口・配達・ボタンと窓の一続きの手順が TS 版と同じになる") {
	const auto fixture = load_fixture("sprints.json");
	World world;
	Tickets tickets;
	world.discord.state = fixture.at("start");
	int index = 0;
	for (const auto& step : fixture.at("steps")) {
		const auto name = "step " + std::to_string(index++);
		world.now = step.at("at").get<std::int64_t>();
		if (step.contains("http")) {
			const auto response = http::handle_sprints(world.routes, request_of(step.at("http").get<std::string>(), step.at("target").get<std::string>(), step.at("body")));
			LAPILLI_CHECK(response.has_value());
			LAPILLI_CHECK_EQ(response->status, step.at("status").get<int>());
			LAPILLI_CHECK(same(normal(lapilli::json::parse(response->body)), step.at("answer"), name + " " + step.at("target").get<std::string>()));
		} else if (step.contains("tick")) {
			LAPILLI_CHECK(same(normal(tick(world, step)), Json({{"state", step.at("state")}, {"dialogues", step.at("dialogues")}}), name + " tick"));
		} else {
			LAPILLI_CHECK(same(interact(world, tickets, step), step.at("answer"), name));
		}
	}
	LAPILLI_CHECK(index > 80);
}

LAPILLI_TEST("Actio の口は同じ機械からの、中継でもブラウザでもない要求だけ") {
	World world;
	const std::string key = "/v1/sprint-dialogues/actio%3At%3As";
	for (const char* header : {"origin", "sec-fetch-site", "forwarded", "x-forwarded-for", "cf-connecting-ip"}) {
		auto request = request_of("GET", key);
		request.headers.emplace_back(header, "x");
		LAPILLI_CHECK_EQ(http::handle_sprints(world.routes, request)->status, 403);
	}
	auto remote = request_of("GET", key);
	remote.remote_address = "192.168.0.9";
	LAPILLI_CHECK_EQ(http::handle_sprints(world.routes, remote)->status, 403);
	const auto local = http::handle_sprints(world.routes, request_of("GET", key));
	LAPILLI_CHECK_EQ(local->status, 404);
	LAPILLI_CHECK(local->headers.back() == (std::pair<std::string, std::string>("cache-control", "no-store")));
}

LAPILLI_TEST("書き込みは切り替えるまで断る") {
	World world;
	world.routes.write_enabled = false;
	const std::string key = "/v1/sprint-dialogues/actio%3At%3As";
	LAPILLI_CHECK_EQ(http::handle_sprints(world.routes, request_of("PUT", key, projection()))->status, 503);
	LAPILLI_CHECK_EQ(http::handle_sprints(world.routes, request_of("POST", "/v1/sprint-dialogues/events/a/ack", Json::object()))->status, 503);
	LAPILLI_CHECK_EQ(http::handle_sprints(world.routes, request_of("GET", "/v1/sprint-dialogues/events"))->status, 200);
	LAPILLI_CHECK(world.ledger->list().empty());
	world.routes.ledger = nullptr;
	LAPILLI_CHECK_EQ(http::handle_sprints(world.routes, request_of("GET", key))->status, 503);
	LAPILLI_CHECK(!http::handle_sprints(world.routes, request_of("GET", "/v1/sprint")).has_value());
}

LAPILLI_TEST("ほかの部品には答えない") {
	World world;
	notify::ComponentInteraction press;
	press.custom_id = "test-forum:x";
	LAPILLI_CHECK(!sprints::answer_button(world.input, press).has_value());
	LAPILLI_CHECK(!sprints::answer_modal(world.input, {press, {}}).has_value());
	LAPILLI_CHECK(!notify::parse_modal_submit(Json{{"type", 3}}).has_value());
}
