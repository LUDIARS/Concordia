// GLab-UnityHub を本物の HTTP と WebSocket で動かし、Discord の REST の形・権限・切り方を確かめる (計画の決定 67)。
// 段ごとの中身は unity_hub_test.cpp が TS 版と突き合わせている。
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"
#include "unity_hub/runtime.hpp"

#include <lapilli/test/check.hpp>

#include <lapilli/text.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <algorithm>
#include <mutex>
#include <thread>

using namespace concordia;
using namespace concordia::unity_hub;
using namespace std::chrono_literals;
using test::same;
using test::TempDb;

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;

namespace {

const std::string kGuild = "100000000000000001";
const std::string kAlice = "200000000000000001";
const std::string kBob = "200000000000000002";
const std::string kBot = "200000000000000009";
const std::string kGeneral = "300000000000000001";
const std::string kStaff = "300000000000000002";	//役職 staff だけが見える
const std::string kForum = "300000000000000003";
const std::string kPost = "400000000000000001";	//フォーラムの投稿
const std::string kPrivate = "400000000000000002";	//ありすだけが入っている非公開スレッド
const std::string kLocked = "400000000000000003";
const std::string kStaffRole = "500000000000000001";
constexpr std::uint64_t kEveryone = teams::permission::view_channel | teams::permission::read_message_history | teams::permission::send_messages |
	teams::permission::send_messages_in_threads | teams::permission::add_reactions;

struct FakeDiscord {
	std::mutex mutex;
	Json asked = Json::array();	//読む要求は残さない
	bool webhooks_allowed = true;
	Json hooks = Json::array();
	std::vector<std::string> left;

	static lapilli::http::ClientResponse answer(int status, const Json& body) {
		lapilli::http::ClientResponse out;
		out.status = status;
		out.body = body.is_null() ? "" : lapilli::json::stringify(body);
		return out;
	}
	static Json channel(const std::string& id, int type, const char* name, const Json& parent = nullptr) {
		return Json{{"id", id}, {"type", type}, {"name", name}, {"guild_id", kGuild}, {"parent_id", parent}, {"permission_overwrites", Json::array()}};
	}
	static Json person(const std::string& id) {
		Json row{{"user", Json{{"id", id}, {"username", "user" + id.substr(17)}, {"global_name", nullptr}, {"avatar", nullptr}}}, {"nick", nullptr}, {"avatar", nullptr},
			{"roles", Json::array()}};
		if (id == kAlice) {
			row["nick"] = "ありす";
			row["user"]["avatar"] = "a_12";
			row["roles"].push_back(kStaffRole);
		}
		return row;
	}

	lapilli::http::ClientResponse handle(const lapilli::http::ClientRequest& request) {
		const std::lock_guard lock(mutex);
		const auto target = request.url.substr(notify::kDiscordApiBase.size());
		const auto path = target.substr(0, target.find('?'));
		const auto parts = lapilli::text::split(path.substr(1), '/');
		const auto body = request.body.empty() ? Json(nullptr) : lapilli::json::parse(request.body);
		if (request.method != "GET") asked.push_back(Json{{"call", request.method + " " + target}, {"body", body}});
		const auto everyone = std::to_string(kEveryone | (webhooks_allowed ? teams::permission::manage_webhooks : 0));
		if (path == "/guilds/" + kGuild) {
			return answer(200, Json{{"id", kGuild}, {"owner_id", "9"}, {"roles", Json::array({Json{{"id", kGuild}, {"name", "@everyone"}, {"permissions", everyone}},
																			Json{{"id", kStaffRole}, {"name", "staff"}, {"permissions", "0"}}})}});
		}
		if (path == "/guilds/" + kGuild + "/channels") {
			auto staff = channel(kStaff, 5, "staff");
			const auto view = std::to_string(teams::permission::view_channel);
			staff["permission_overwrites"] = Json::array({Json{{"id", kGuild}, {"type", 0}, {"allow", "0"}, {"deny", view}}, Json{{"id", kStaffRole}, {"type", 0}, {"allow", view}, {"deny", "0"}}});
			return answer(200, Json::array({channel(kGeneral, 0, "general"), staff, channel(kForum, 15, "forum")}));
		}
		if (path == "/guilds/" + kGuild + "/threads/active") {
			auto locked = channel(kLocked, 11, "locked", kGeneral);
			locked["thread_metadata"] = Json{{"locked", true}};
			return answer(200, Json{{"threads", Json::array({channel(kPost, 11, "post", kForum), channel(kPrivate, 12, "private", kGeneral), locked})}});
		}
		if (path == "/guilds/" + kGuild + "/members") return answer(200, Json::array({person(kAlice), person(kBob)}));
		if (parts[0] == "guilds" && parts[2] == "members") {
			if (std::find(left.begin(), left.end(), parts[3]) != left.end()) return answer(404, Json{{"code", 10007}, {"message", "Unknown Member"}});
			return answer(200, person(parts[3]));
		}
		if (path == "/users/@me") return answer(200, Json{{"id", kBot}});
		if (parts.size() == 4 && parts[2] == "thread-members") return parts[3] == kAlice ? answer(200, Json{{"user_id", kAlice}}) : answer(404, Json{{"code", 10007}});
		if (parts[0] == "webhooks") return answer(200, Json{{"id", "900000000000000001"}});
		if (parts.size() == 3 && parts[2] == "webhooks") {
			if (request.method == "GET") return answer(200, hooks);
			hooks.push_back(Json{{"id", "800000000000000001"}, {"token", "hook-token"}, {"name", body.at("name")}, {"user", Json{{"id", kBot}}}});
			return answer(200, hooks.back());
		}
		if (parts.size() == 7 && parts[4] == "reactions") return parts[3] == "1" ? answer(404, Json{{"code", 10008}}) : answer(204, nullptr);
		if (parts.size() == 3 && parts[2] == "messages" && request.method == "GET") {
			return answer(200, Json::array({Json{{"id", "1300000000000000000"}, {"content", "やあ"}, {"author", Json{{"id", kAlice}, {"username", "user1"}}},
				{"attachments", Json::array({Json{{"filename", "a.png"}, {"url", "https://cdn/a.png"}}})}, {"message_reference", Json{{"message_id", "7"}}}}}));
		}
		if (parts.size() == 3 && parts[2] == "messages") {
			if (request.form) return answer(200, Json{{"id", "1"}, {"attachments", Json::array({Json{{"filename", request.form->at(1).filename}, {"url", "https://cdn/log"}}})}});
			return answer(200, Json{{"id", "900000000000000002"}});
		}
		return answer(404, Json{{"code", 10003}});
	}
	Json take() {
		const std::lock_guard lock(mutex);
		return std::exchange(asked, Json::array());
	}
};

struct Hub {
	FakeDiscord discord;
	TempDb directory;
	std::string path = directory.dir + "/hub.sqlite";
	std::unique_ptr<HubStore> desk_store = HubStore::open(path, true, shared::now_ms, {});
	TokenDesk desk{{desk_store.get(), kGuild, shared::now_ms, shared::random_uuid, [](std::size_t n) { return lapilli::crypto::random_bytes(n); }}};
	std::unique_ptr<Runtime> runtime;
	std::uint16_t port = 0;

	explicit Hub(std::chrono::milliseconds auth_timeout = 5s) {
		RuntimeDeps deps;
		deps.config = resolve_config(Json{{"guildId", kGuild}, {"bugReportChannelId", kGeneral}, {"notifyUserId", kBob}, {"melpomeneRepos", Json::array({"LUDIARS/CookieClicker"})}},
			config::MapEnv(), "/work");
		deps.config.port = 0;
		deps.store = HubStore::open(path, true, shared::now_ms, {});
		deps.discord = std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{std::string(notify::kDiscordApiBase), "bot"},
			[this](const lapilli::http::ClientRequest& request) { return discord.handle(request); }, [](std::chrono::milliseconds) {});
		deps.find_service = [](const std::string&) { return std::nullopt; };
		deps.fetch = [](const lapilli::http::ClientRequest&) -> lapilli::http::ClientResponse { throw std::runtime_error("no network"); };
		deps.gh = [](const std::vector<std::string>&, std::chrono::milliseconds, std::size_t) { return std::string("https://github.com/LUDIARS/CookieClicker/issues/1\n"); };
		deps.actio = [](const actio::Binding&, const std::string&, const std::string&, const std::optional<Json>&) { return Json(nullptr); };
		deps.binding_of = [](const std::string&) { return std::nullopt; };
		deps.env = [](const std::string&) { return std::nullopt; };
		deps.now_ms = shared::now_ms;
		deps.new_uuid = shared::random_uuid;
		deps.warn = [](const std::string&) {};
		deps.auth_timeout = auth_timeout;
		runtime = std::make_unique<Runtime>(std::move(deps));
		port = runtime->start();
	}
	std::string issue(const std::string& user) { return desk.issue({user, kGuild}, std::nullopt).value->plain; }

	bhttp::response<bhttp::string_body> http(bhttp::verb method, const std::string& target, const std::string& body = {}, const std::vector<std::pair<std::string, std::string>>& headers = {}) const {
		net::io_context ioc;
		beast::tcp_stream stream(ioc);
		stream.connect({net::ip::make_address("127.0.0.1"), port});
		bhttp::request<bhttp::string_body> request(method, target, 11, body);
		request.set(bhttp::field::host, "127.0.0.1");
		for (const auto& [name, value] : headers) request.set(name, value);
		if (request.find(bhttp::field::content_length) == request.end()) request.prepare_payload();
		bhttp::write(stream, request);
		beast::flat_buffer buffer;
		bhttp::response<bhttp::string_body> response;
		bhttp::read(stream, buffer, response);
		return response;
	}
};

struct Client {
	net::io_context ioc;
	websocket::stream<beast::tcp_stream> ws{ioc};
	int next = 0;

	Client(const Hub& hub, const std::optional<std::string>& token) {
		beast::get_lowest_layer(ws).connect({net::ip::make_address("127.0.0.1"), hub.port});
		if (token) ws.set_option(websocket::stream_base::decorator([token](websocket::request_type& request) { request.set("authorization", "Bearer " + *token); }));
		ws.handshake("127.0.0.1", std::string(kSocketPath));
		beast::get_lowest_layer(ws).expires_after(10s);
	}
	//閉じられたら nullopt
	std::optional<Json> read() {
		beast::flat_buffer buffer;
		beast::error_code ec;
		ws.read(buffer, ec);
		if (ec) return std::nullopt;
		return lapilli::json::parse(beast::buffers_to_string(buffer.data()));
	}
	int closed_with() {
		while (read()) {
		}
		return ws.reason().code;
	}
	Json call(const std::string& type, const Json& payload = Json::object()) {
		const auto id = "r" + std::to_string(++next);
		ws.write(net::buffer(lapilli::json::stringify(Json{{"v", 1}, {"id", id}, {"type", type}, {"payload", payload}})));
		while (auto frame = read()) {
			if (frame->value("id", Json(nullptr)) == id) return frame->at("payload");
		}
		return nullptr;
	}
};

Json names_of(const Json& channels) {
	Json out = Json::object();
	for (const auto& row : channels.at("channels")) out[row.at("name").get<std::string>()] = row.at("kind");
	return out;
}

} // namespace

LAPILLI_TEST("HTTP の口: health・無い道・バグ報告 (gzip)・WebSocket にできない要求") {
	Hub hub;
	const auto health = hub.http(bhttp::verb::get, "/health");
	LAPILLI_CHECK(health.result_int() == 200);
	LAPILLI_CHECK(same(lapilli::json::parse(health.body()), Json{{"ok", true}, {"service", "concordia-glab-unity-hub"}, {"connections", 0}, {"geoPolicy", "block"}}, "health"));
	LAPILLI_CHECK(hub.http(bhttp::verb::get, "/v1/other").result_int() == 404);
	LAPILLI_CHECK(hub.http(bhttp::verb::post, "/health").result_int() == 405);
	const std::string report(kReportPath);
	LAPILLI_CHECK(hub.http(bhttp::verb::post, report, "{}").result_int() == 401);
	const std::pair<std::string, std::string> bearer{"authorization", "Bearer " + hub.issue(kAlice)};
	const auto packed = *lapilli::crypto::base64_decode(
		"H4sIAAAAAAAC/6tWKsksyUlVslJQejFh7+PGhY+bupV0FJSS8lMqQYJJIE5RakE+iOMT6uLpGBSs75yfn52Z6pyTmZydWgRSkJOfXgxUEF2tlJeYCzYsUQ8oBpJKzs8rSc0rcUosTjUzAcmYmLg7K9XG1gIArKJ6U3oAAAA=");
	const auto sent = hub.http(bhttp::verb::post, report, packed, {bearer, {"content-encoding", "gzip"}});
	LAPILLI_CHECK(sent.result_int() == 201);
	const auto logs = hub.discord.take();
	LAPILLI_CHECK(logs.size() == 1 && logs[0].at("call") == "POST /channels/" + kGeneral + "/messages");
	LAPILLI_CHECK(hub.http(bhttp::verb::post, report, packed.substr(0, packed.size() / 2), {bearer, {"content-encoding", "gzip"}}).result_int() == 400);
	LAPILLI_CHECK(hub.http(bhttp::verb::post, report, "", {bearer, {"content-length", std::to_string(kMaxReportBytes + 1)}}).result_int() == 413);	//本文を待たずに断る

	LAPILLI_CHECK(hub.http(bhttp::verb::get, "/x", "", {{"connection", "Upgrade"}, {"upgrade", "websocket"}}).body() == "not found");
	const std::string socket(kSocketPath);
	LAPILLI_CHECK(hub.http(bhttp::verb::get, socket).result_int() == 404);
	LAPILLI_CHECK(hub.http(bhttp::verb::get, socket, "", {{"connection", "Upgrade"}, {"upgrade", "h2c"}}).body() == "missing upgrade: websocket");
	LAPILLI_CHECK(hub.http(bhttp::verb::get, socket, "", {{"connection", "Upgrade"}, {"upgrade", "websocket"}, {"sec-websocket-version", "8"}}).body() == "unsupported websocket version");
	LAPILLI_CHECK(hub.http(bhttp::verb::get, socket, "", {{"connection", "Upgrade"}, {"upgrade", "websocket"}, {"sec-websocket-version", "13"}, {"sec-websocket-key", "x"}}).body() ==
		"invalid sec-websocket-key");
}

LAPILLI_TEST("権限のある所だけが見え、投稿は webhook で本人の名前になる") {
	Hub hub;
	Client alice(hub, hub.issue(kAlice));
	Client bob(hub, hub.issue(kBob));
	LAPILLI_CHECK(same(names_of(alice.call("discord.channels.list")),
		Json{{"general", "text"}, {"staff", "announcement"}, {"post", "forum_post"}, {"private", "thread"}, {"locked", "thread"}}, "alice"));
	LAPILLI_CHECK(same(names_of(bob.call("discord.channels.list")), Json{{"general", "text"}, {"post", "forum_post"}, {"locked", "thread"}}, "bob"));
	const auto hidden = bob.call("discord.messages.list", Json{{"channelId", kStaff}});
	LAPILLI_CHECK(hidden.contains("code"));
	LAPILLI_CHECK(bob.call("discord.messages.list", Json{{"channelId", kPrivate}}).contains("code"));
	LAPILLI_CHECK(bob.call("discord.messages.post", Json{{"channelId", kLocked}, {"content", "x"}}).at("code") == "forbidden");

	const auto history = alice.call("discord.messages.list", Json{{"channelId", kGeneral}});
	LAPILLI_CHECK(same(history.at("messages").at(0), Json{{"id", "1300000000000000000"}, {"authorName", "ありす"}, {"content", "やあ"}, {"createdAt", "2024-10-27T07:35:52.832Z"},
		{"attachments", Json::array({Json{{"name", "a.png"}, {"url", "https://cdn/a.png"}}})}, {"replyTo", "7"}}, "message"));

	hub.discord.take();
	alice.call("discord.messages.post", Json{{"channelId", kPost}, {"content", "@everyone やあ"}});
	auto asked = hub.discord.take();
	LAPILLI_CHECK(asked.size() == 2 && asked[0].at("call") == "POST /channels/" + kForum + "/webhooks");
	LAPILLI_CHECK(asked[1].at("call") == "POST /webhooks/800000000000000001/hook-token?wait=true&thread_id=" + kPost);
	LAPILLI_CHECK(same(asked[1].at("body"), Json{{"content", "@everyone やあ"}, {"username", "ありす (Unity)"},
		{"avatar_url", "https://cdn.discordapp.com/avatars/" + kAlice + "/a_12.gif"}, {"allowed_mentions", Json{{"parse", Json::array()}}}}, "webhook"));

	//返信は Bot から出す
	alice.call("discord.messages.post", Json{{"channelId", kGeneral}, {"content", "はい"}, {"replyTo", "1300000000000000000"}});
	asked = hub.discord.take();
	LAPILLI_CHECK(asked.size() == 1 && asked[0].at("body").at("content") == "ありす (Unity): はい");
	LAPILLI_CHECK(asked[0].at("body").at("message_reference").at("message_id") == "1300000000000000000");
	LAPILLI_CHECK(asked[0].at("body").at("allowed_mentions").at("parse").empty());

	alice.call("discord.reactions.add", Json{{"channelId", kGeneral}, {"messageId", "1300000000000000000"}, {"emoji", "👍"}});
	alice.call("discord.reactions.add", Json{{"channelId", kGeneral}, {"messageId", "1300000000000000000"}, {"emoji", "<a:neko:600000000000000001>"}});
	asked = hub.discord.take();
	LAPILLI_CHECK(asked.size() == 2 && asked[0].at("call") == "PUT /channels/" + kGeneral + "/messages/1300000000000000000/reactions/%F0%9F%91%8D/@me");
	LAPILLI_CHECK(asked[1].at("call") == "PUT /channels/" + kGeneral + "/messages/1300000000000000000/reactions/neko:600000000000000001/@me");
	LAPILLI_CHECK(alice.call("discord.reactions.add", Json{{"channelId", kGeneral}, {"messageId", "1300000000000000000"}, {"emoji", "a:b/../c"}}).at("code") == "invalid_request");
	LAPILLI_CHECK(hub.discord.take().empty());
}

LAPILLI_TEST("webhook を作れない場所では Bot が名前を付けて投稿する") {
	Hub hub;
	hub.discord.webhooks_allowed = false;
	Client alice(hub, hub.issue(kAlice));
	alice.call("discord.messages.post", Json{{"channelId", kGeneral}, {"content", "やあ"}});
	const auto asked = hub.discord.take();
	LAPILLI_CHECK(asked.size() == 1 && asked[0].at("call") == "POST /channels/" + kGeneral + "/messages");
	LAPILLI_CHECK(asked[0].at("body").at("content") == "ありす (Unity): やあ");
}

LAPILLI_TEST("購読した投稿が届き、抜けた人・失効したトークンの接続は切れる") {
	Hub hub;
	const auto bob_token = hub.issue(kBob);
	Client alice(hub, hub.issue(kAlice));
	Client bob(hub, bob_token);
	LAPILLI_CHECK(!alice.call("discord.subscribe", Json{{"channelId", kGeneral}}).contains("code"));
	LAPILLI_CHECK(!bob.call("hub.whoami").contains("code"));
	Json message{{"id", "1300000000000000000"}, {"guild_id", kGuild}, {"channel_id", kStaff}, {"content", "見えない"}, {"author", Json{{"id", kBob}, {"username", "user2"}}},
		{"member", Json{{"nick", "ぼぶ"}}}, {"attachments", Json::array()}};
	hub.runtime->on_dispatch({"MESSAGE_CREATE", message});	//購読していない
	message["channel_id"] = kGeneral;
	message["guild_id"] = "9";
	hub.runtime->on_dispatch({"MESSAGE_CREATE", message});	//よそのサーバー
	message["guild_id"] = kGuild;
	message["content"] = "こんにちは";
	hub.runtime->on_dispatch({"MESSAGE_CREATE", message});
	const auto event = alice.read();
	LAPILLI_CHECK(event && event->at("type") == "event" && event->at("payload").at("data").dump().find("こんにちは") != std::string::npos);
	LAPILLI_CHECK(event && event->at("payload").at("data").dump().find("ぼぶ") != std::string::npos);

	{
		const std::lock_guard lock(hub.discord.mutex);
		hub.discord.left.push_back(kAlice);
	}
	hub.runtime->on_dispatch({"GUILD_MEMBER_REMOVE", Json{{"guild_id", kGuild}, {"user", Json{{"id", kAlice}}}}});
	LAPILLI_CHECK(alice.closed_with() == kCloseForbidden);
	LAPILLI_CHECK(Client(hub, hub.issue(kAlice)).closed_with() == kCloseForbidden);

	const auto listed = hub.desk.list({kBob, kGuild});
	LAPILLI_CHECK(listed.value && listed.value->size() == 1);
	hub.desk.revoke({kBob, kGuild}, listed.value->front().display_prefix);
	LAPILLI_CHECK(bob.closed_with() == kCloseUnauthorized);	//2 秒ごとの見張りが切る
}

LAPILLI_TEST("名乗らない・名乗りの誤り・大きすぎるフレーム・終了のときの切り方") {
	Hub hub(300ms);
	LAPILLI_CHECK(Client(hub, std::nullopt).closed_with() == kCloseUnauthorized);
	LAPILLI_CHECK(Client(hub, "glu_wrong").closed_with() == kCloseUnauthorized);

	//最初のフレームで名乗る。確かめている間に送った要求も捨てずに答える
	const auto token = hub.issue(kAlice);
	Client late(hub, std::nullopt);
	late.ws.write(net::buffer(lapilli::json::stringify(Json{{"v", 1}, {"id", "a"}, {"type", "auth"}, {"payload", Json{{"token", token}}}})));
	late.ws.write(net::buffer(lapilli::json::stringify(Json{{"v", 1}, {"id", "b"}, {"type", "hub.whoami"}, {"payload", Json::object()}})));
	const auto first = late.read();
	const auto second = late.read();
	LAPILLI_CHECK(first && first->at("id") == "a" && first->at("payload").at("authenticated") == true);
	LAPILLI_CHECK(second && second->at("id") == "b" && second->at("type") == "result");
	std::this_thread::sleep_for(400ms);	//名乗った後は時間切れにならない
	LAPILLI_CHECK(!late.call("hub.whoami").contains("code"));

	Client big(hub, token);
	beast::error_code ignored;
	big.ws.write(net::buffer(std::string(kMaxFrameBytes + 1, 'x')), ignored);
	LAPILLI_CHECK(big.closed_with() == websocket::close_code::too_big);

	std::thread stopper([&] { hub.runtime->stop(); });
	LAPILLI_CHECK(late.closed_with() == kCloseGoingAway);
	stopper.join();
}
