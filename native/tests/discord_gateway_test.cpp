// Domain: chat-platforms
// Discord の Gateway の判断 (GatewaySession)、slash コマンドの受け口、残すコマンドの文、
// それに手元に立てた偽の Gateway (Beast の WebSocket) との往復 (計画の決定 30)。
#include "notify/discord_commands.hpp"
#include "notify/discord_gateway.hpp"
#include "notify/discord_gateway_session.hpp"
#include "notify/discord_interactions.hpp"
#include "notify/discord_rest.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <concepts>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

using namespace concordia::notify;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::json::Json;

namespace beast = boost::beast;
namespace bhttp = boost::beast::http;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace std::chrono_literals;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

Json frame_json(const std::string& text) { return lapilli::json::parse(text); }

std::string hello(int interval) { return R"({"op":10,"d":{"heartbeat_interval":)" + std::to_string(interval) + "}}"; }

std::string ready(int seq, const std::string& resume_url = "wss://resume.discord.test") {
	Json f = Json::object();
	f["op"] = 0;
	f["s"] = seq;
	f["t"] = "READY";
	Json d = Json::object();
	d["session_id"] = "sess-1";
	d["resume_gateway_url"] = resume_url;
	d["user"] = Json{{"id", "111111111111111111"}};
	d["application"] = Json{{"id", "222222222222222222"}};
	f["d"] = d;
	return lapilli::json::stringify(f);
}

const std::string kGuild = "333333333333333333";

Json interaction(const std::string& command, const std::optional<std::string>& guild = kGuild) {
	Json d = Json::object();
	d["type"] = 2;
	d["id"] = "444444444444444444";
	d["token"] = "itoken-secret";
	d["application_id"] = "222222222222222222";
	d["channel_id"] = "555555555555555555";
	if (guild) {
		d["guild_id"] = *guild;
		d["member"] = Json{{"user", Json{{"id", "666666666666666666"}}}};
	} else {
		d["user"] = Json{{"id", "666666666666666666"}};
	}
	d["data"] = Json{{"name", command}};
	return d;
}

using Ws = websocket::stream<beast::tcp_stream>;

//1 本ずつ受ける偽の Gateway。接続ごとに behave(ws, 何本目か) を呼ぶ
struct FakeGateway {
	net::io_context ioc;
	tcp::acceptor acceptor{ioc, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0)};
	std::function<void(Ws&, int)> behave;
	std::thread thread;
	std::atomic<int> connections{0};
	std::atomic<bool> stopping{false};

	explicit FakeGateway(std::function<void(Ws&, int)> b) : behave(std::move(b)) {
		thread = std::thread([this] {
			for (;;) {
				tcp::socket socket(ioc);
				beast::error_code ec;
				acceptor.accept(socket, ec);
				if (ec || stopping) return;
				const int index = ++connections;
				try {
					Ws ws(std::move(socket));
					ws.accept();
					behave(ws, index);
				} catch (const std::exception&) {
				}
			}
		});
	}
	~FakeGateway() {
		stopping = true;
		beast::error_code ignored;
		net::io_context wake_ioc;
		tcp::socket wake(wake_ioc);
		wake.connect(acceptor.local_endpoint(), ignored);
		if (thread.joinable()) thread.join();
	}
	[[nodiscard]] std::string url() const { return "ws://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()) + "/"; }
};

std::string read_text(Ws& ws) {
	beast::flat_buffer buffer;
	ws.read(buffer);
	return beast::buffers_to_string(buffer.data());
}
void write_text(Ws& ws, const std::string& text) {
	ws.text(true);
	ws.write(net::buffer(text));
}

//IDENTIFY / RESUME を待つ (その前の鼓動には ACK を返す)
Json await_hand(Ws& ws) {
	for (;;) {
		const auto f = frame_json(read_text(ws));
		if (f["op"] == 1) {
			write_text(ws, R"({"op":11})");
			continue;
		}
		return f;
	}
}
//鼓動に ACK を返し続ける (相手が切るまで)
void ack_loop(Ws& ws) {
	for (;;) {
		const auto f = frame_json(read_text(ws));
		if (f["op"] == 1) write_text(ws, R"({"op":11})");
	}
}

struct Waiter {
	std::mutex mutex;
	std::condition_variable cv;
	template <std::predicate Pred>
	bool wait(Pred pred, std::chrono::milliseconds limit = 5000ms) {
		std::unique_lock lock(mutex);
		return cv.wait_for(lock, limit, pred);
	}
	void notify() { cv.notify_all(); }
};

} // namespace

LAPILLI_TEST("HELLO で IDENTIFY を送り、鼓動の間隔と最初の鼓動の時を決める") {
	GatewaySession session("bot-token", kDiscordDefaultIntents, 0.25);
	session.opened();
	LAPILLI_CHECK(session.on_heartbeat_due().send.empty());	//HELLO の前は打たない
	const auto effects = session.on_text(hello(41250));
	LAPILLI_CHECK(effects.heartbeat_interval == std::optional(41250ms));
	LAPILLI_CHECK(effects.first_heartbeat == std::optional(10312ms));
	LAPILLI_CHECK(effects.send.size() == 1u);
	const auto identify = frame_json(effects.send[0]);
	LAPILLI_CHECK(identify["op"] == 2);
	LAPILLI_CHECK(identify["d"]["token"] == "bot-token");
	LAPILLI_CHECK(identify["d"]["intents"] == 1);
	LAPILLI_CHECK(!effects.reconnect && !effects.fatal);
}

LAPILLI_TEST("鼓動は最後の seq を載せ、ACK が来ないまま次の時が来たら続きから繋ぎ直す") {
	GatewaySession session("t", kDiscordDefaultIntents, 0);
	session.opened();
	session.on_text(hello(1000));
	auto beat = session.on_heartbeat_due();
	LAPILLI_CHECK(frame_json(beat.send.at(0)) == Json({{"op", 1}, {"d", nullptr}}));
	session.on_text(R"({"op":11})");
	const auto r = session.on_text(ready(7));
	LAPILLI_CHECK(r.ready);
	LAPILLI_CHECK(session.application_id() == std::optional<std::string>("222222222222222222"));
	LAPILLI_CHECK(session.bot_user_id() == std::optional<std::string>("111111111111111111"));
	beat = session.on_heartbeat_due();
	LAPILLI_CHECK(frame_json(beat.send.at(0))["d"] == 7);
	const auto dead = session.on_heartbeat_due();
	LAPILLI_CHECK(dead.send.empty());
	LAPILLI_CHECK(dead.reconnect.has_value() && dead.reconnect->resume);
	LAPILLI_CHECK(dead.reason == "heartbeat not acknowledged");
	//相手からの鼓動の求めにはすぐ打つ
	LAPILLI_CHECK(frame_json(session.on_text(R"({"op":1})").send.at(0))["op"] == 1);
}

LAPILLI_TEST("READY の後の HELLO では RESUME を送り、繋ぎ直し先は resume_gateway_url") {
	GatewaySession session("t", kDiscordDefaultIntents, 0);
	session.opened();
	session.on_text(hello(1000));
	session.on_text(ready(3));
	session.on_text(R"({"op":0,"s":5,"t":"GUILD_CREATE","d":{}})");
	LAPILLI_CHECK(session.resume_url() == std::optional<std::string>("wss://resume.discord.test"));
	const auto closed = session.on_closed(1006);
	LAPILLI_CHECK(closed.reconnect.has_value() && closed.reconnect->resume);
	session.opened();
	const auto resume = frame_json(session.on_text(hello(1000)).send.at(0));
	LAPILLI_CHECK(resume["op"] == 6);
	LAPILLI_CHECK(resume["d"]["session_id"] == "sess-1");
	LAPILLI_CHECK(resume["d"]["seq"] == 5);
	LAPILLI_CHECK(session.on_text(R"({"op":0,"s":6,"t":"RESUMED","d":{}})").ready);
}

LAPILLI_TEST("dispatch は種類と本文を渡し、READY と RESUMED は渡さない") {
	GatewaySession session("t", kDiscordDefaultIntents, 0);
	session.opened();
	session.on_text(hello(1000));
	LAPILLI_CHECK(session.on_text(ready(1)).dispatch.empty());
	const auto e = session.on_text(lapilli::json::stringify(Json{{"op", 0}, {"s", 2}, {"t", "INTERACTION_CREATE"}, {"d", interaction("budget")}}));
	LAPILLI_CHECK(e.dispatch.size() == 1u);
	LAPILLI_CHECK(e.dispatch[0].type == "INTERACTION_CREATE");
	LAPILLI_CHECK(e.dispatch[0].data["data"]["name"] == "budget");
	//壊れた frame・op の無い frame は無視する
	LAPILLI_CHECK(session.on_text("{").send.empty());
	LAPILLI_CHECK(session.on_text(R"({"t":"X"})").dispatch.empty());
}

LAPILLI_TEST("RECONNECT は続きから、INVALID_SESSION(false) は最初から 1〜5 秒おいて") {
	GatewaySession session("t", kDiscordDefaultIntents, 0.5);
	session.opened();
	session.on_text(hello(1000));
	session.on_text(ready(1));
	const auto reconnect = session.on_text(R"({"op":7,"d":null})");
	LAPILLI_CHECK(reconnect.reconnect.has_value() && reconnect.reconnect->resume);
	const auto invalid = session.on_text(R"({"op":9,"d":false})");
	LAPILLI_CHECK(invalid.reconnect.has_value() && !invalid.reconnect->resume);
	LAPILLI_CHECK(invalid.reconnect->delay == 3000ms);
	LAPILLI_CHECK(!session.can_resume());
	session.opened();
	LAPILLI_CHECK(frame_json(session.on_text(hello(1000)).send.at(0))["op"] == 2);
}

LAPILLI_TEST("閉じた符号: 認証や intents の誤りは繋ぎ直さず、4007・4009 は最初から") {
	LAPILLI_CHECK(gateway_close_is_fatal(4004));
	LAPILLI_CHECK(gateway_close_is_fatal(4014));
	LAPILLI_CHECK(!gateway_close_is_fatal(4000));
	LAPILLI_CHECK(!gateway_close_is_fatal(1006));
	GatewaySession session("secret-token", kDiscordDefaultIntents, 0);
	session.opened();
	session.on_text(hello(1000));
	session.on_text(ready(1));
	const auto fatal = session.on_closed(4004);
	LAPILLI_CHECK(fatal.fatal && !fatal.reconnect);
	LAPILLI_CHECK(!contains(fatal.reason, "secret-token"));
	const auto fresh = session.on_closed(4009);
	LAPILLI_CHECK(fresh.reconnect.has_value() && !fresh.reconnect->resume);
	LAPILLI_CHECK(!session.can_resume());
}

LAPILLI_TEST("間隔のおかしい HELLO は送らずに繋ぎ直す") {
	GatewaySession session("t", kDiscordDefaultIntents, 0);
	session.opened();
	const auto e = session.on_text(R"({"op":10,"d":{"heartbeat_interval":5}})");
	LAPILLI_CHECK(e.send.empty());
	LAPILLI_CHECK(e.reconnect.has_value());
	LAPILLI_CHECK(session.on_heartbeat_due().send.empty());
}

LAPILLI_TEST("Gateway の URL は wss か、試験用の ws://127.0.0.1 だけ") {
	LAPILLI_CHECK(usable_gateway_url(std::string(kDiscordGatewayUrl)));
	LAPILLI_CHECK(usable_gateway_url("ws://127.0.0.1:9999/"));
	LAPILLI_CHECK(!usable_gateway_url("ws://gateway.discord.gg/"));
	LAPILLI_CHECK(!usable_gateway_url("https://gateway.discord.gg/"));
	LAPILLI_CHECK(!usable_gateway_url("ws://10.0.0.1:9999/"));
	LAPILLI_CHECK(!usable_gateway_url(""));
}

LAPILLI_TEST("interaction の読み取り: slash コマンドだけ、ギルドでは member.user、DM では user") {
	const auto in_guild = parse_command_interaction(interaction("stat"));
	LAPILLI_CHECK(in_guild.has_value());
	LAPILLI_CHECK(in_guild->command == "stat");
	LAPILLI_CHECK(in_guild->guild_id == std::optional<std::string>(kGuild));
	LAPILLI_CHECK(in_guild->user_id == "666666666666666666");
	const auto dm = parse_command_interaction(interaction("stat", std::nullopt));
	LAPILLI_CHECK(dm.has_value() && !dm->guild_id && dm->user_id == "666666666666666666");
	auto button = interaction("stat");
	button["type"] = 3;
	LAPILLI_CHECK(!parse_command_interaction(button));
	auto odd = interaction("stat");
	odd["id"] = "../x";
	LAPILLI_CHECK(!parse_command_interaction(odd));
	auto no_token = interaction("stat");
	no_token.erase("token");
	LAPILLI_CHECK(!parse_command_interaction(no_token));
}

LAPILLI_TEST("受け口: ギルドの外と知らないコマンドは断り、/budget は数値を出さない案内") {
	std::vector<ClientRequest> requests;
	const auto fetch = [&](const ClientRequest& r) {
		requests.push_back(r);
		ClientResponse ok;
		ok.status = 204;
		return ok;
	};
	DiscordRest rest(DiscordRestConfig{.api_base = "https://discord.test/api/v10", .token = "tok"}, fetch, [](auto) {});
	std::vector<std::string> warnings;
	std::vector<SlashCommand> commands{budget_command()};
	SlashCommand broken;
	broken.name = "broken";
	broken.description = "x";
	broken.run = [](const InteractionContext&) -> InteractionReply { throw std::runtime_error("boom"); };
	commands.push_back(broken);
	InteractionRouter router(commands, kGuild, rest, [&](const std::string& w) { warnings.push_back(w); });

	LAPILLI_CHECK(router.decide(*parse_command_interaction(interaction("budget", std::nullopt))).content == kInteractionOutsideGuild);
	LAPILLI_CHECK(router.decide(*parse_command_interaction(interaction("budget", "777777777777777777"))).content == kInteractionOutsideGuild);
	LAPILLI_CHECK(router.decide(*parse_command_interaction(interaction("nope"))).content == kInteractionUnknownCommand);
	LAPILLI_CHECK(router.decide(*parse_command_interaction(interaction("broken"))).content == kInteractionFailed);
	LAPILLI_CHECK(warnings.size() == 1u && contains(warnings[0], "boom"));

	router.handle(interaction("budget"));
	LAPILLI_CHECK(requests.size() == 1u);
	LAPILLI_CHECK(requests[0].method == "POST");
	LAPILLI_CHECK(contains(requests[0].url, "/interactions/444444444444444444/itoken-secret/callback"));
	const auto body = lapilli::json::parse(requests[0].body);
	LAPILLI_CHECK(body["type"] == 4);
	LAPILLI_CHECK(body["data"]["flags"] == 64);
	LAPILLI_CHECK(body["data"]["allowed_mentions"]["parse"] == Json::array());
	LAPILLI_CHECK(body["data"]["content"] == std::string(kSelfBudgetGuidance));
	//slash コマンドでないものには答えない
	auto button = interaction("budget");
	button["type"] = 3;
	router.handle(button);
	LAPILLI_CHECK(requests.size() == 1u);
}

LAPILLI_TEST("受け口: defer のコマンドは先に考え中 (type 5) を返し、答えは元のメッセージの編集で送る") {
	std::vector<ClientRequest> requests;
	const auto fetch = [&](const ClientRequest& r) {
		requests.push_back(r);
		ClientResponse ok;
		ok.status = 200;
		ok.body = "{}";
		return ok;
	};
	DiscordRest rest(DiscordRestConfig{.api_base = "https://discord.test/api/v10", .token = "tok"}, fetch, [](auto) {});
	SlashCommand slow;
	slow.name = "slow";
	slow.description = "x";
	slow.defer = true;
	slow.run = [](const InteractionContext&) { return InteractionReply{"<@123> @everyone の答え", true, Json::array()}; };
	InteractionRouter router({slow}, kGuild, rest, [](const std::string&) {});
	router.handle(interaction("slow"));
	LAPILLI_CHECK(requests.size() == 2u);
	LAPILLI_CHECK(requests[0].method == "POST" && contains(requests[0].url, "/interactions/444444444444444444/itoken-secret/callback"));
	const auto first = lapilli::json::parse(requests[0].body);
	LAPILLI_CHECK(first["type"] == 5);
	LAPILLI_CHECK(first["data"]["flags"] == 64);
	LAPILLI_CHECK(requests[1].method == "PATCH");
	LAPILLI_CHECK(contains(requests[1].url, "/webhooks/222222222222222222/itoken-secret/messages/@original"));
	const auto edit = lapilli::json::parse(requests[1].body);
	LAPILLI_CHECK(edit["content"] == "<@123> @everyone の答え");
	LAPILLI_CHECK(edit["allowed_mentions"]["parse"] == Json::array());
	//ギルドの外は defer せず、その場で断る
	requests.clear();
	router.handle(interaction("slow", std::nullopt));
	LAPILLI_CHECK(requests.size() == 1u);
	LAPILLI_CHECK(lapilli::json::parse(requests[0].body)["type"] == 4);
}

LAPILLI_TEST("登録はギルドのコマンドを PUT で置き換える") {
	std::vector<ClientRequest> requests;
	const auto fetch = [&](const ClientRequest& r) {
		requests.push_back(r);
		ClientResponse ok;
		ok.status = 200;
		ok.body = "[]";
		return ok;
	};
	DiscordRest rest(DiscordRestConfig{.api_base = "https://discord.test/api/v10", .token = "tok"}, fetch, [](auto) {});
	InteractionRouter router({budget_command(), stat_command([] { return StatInputs{}; })}, kGuild, rest, [](const std::string&) {});
	const auto defs = router.definitions();
	LAPILLI_CHECK(defs.size() == 2u);
	LAPILLI_CHECK(defs[0]["name"] == "budget" && defs[0]["type"] == 1);
	LAPILLI_CHECK(!defs[0].contains("options"));
	LAPILLI_CHECK(router.register_commands("222222222222222222"));
	LAPILLI_CHECK(requests.back().method == "PUT");
	LAPILLI_CHECK(contains(requests.back().url, "/applications/222222222222222222/guilds/333333333333333333/commands"));
	LAPILLI_CHECK(!router.register_commands("not-a-snowflake"));
	LAPILLI_CHECK(requests.size() == 1u);
}

LAPILLI_TEST("/stat は Hub の数え上げと共有の管制カードの数、名前の記号は消し、長ければ行で打ち切る") {
	StatInputs inputs;
	inputs.mode = "org";
	inputs.open_cards = 3;
	Json services = Json::array();
	services.push_back(Json{{"code", "nexus"}, {"name", "@everyone `Nexus`"}, {"display", "ok"}, {"attention", Json::array()}});
	services.push_back(Json{{"code", "lictor"}, {"name", "Lictor"}, {"display", "unreachable"}, {"attention", Json::array({1, 2})}});
	services.push_back(Json{{"code", "old"}, {"name", "Old"}, {"display", "stale"}});
	inputs.hub = Json{{"services", services}};
	const auto text = render_stat(inputs);
	LAPILLI_CHECK(contains(text, "動作: org"));
	LAPILLI_CHECK(contains(text, "Hub: 3 サービス (届かない 1・観測が古い 1・要注意 2)"));
	LAPILLI_CHECK(contains(text, "- Lictor: 届かない (要注意 2)"));
	LAPILLI_CHECK(!contains(text, "@everyone"));
	LAPILLI_CHECK(!contains(text, "`"));
	LAPILLI_CHECK(contains(text, "開いている管制カード: 3 件"));
	StatInputs none;
	none.mode = "solo";
	LAPILLI_CHECK(contains(render_stat(none), "(DB なし)"));
	Json many = Json::array();
	for (int i = 0; i < 200; ++i) many.push_back(Json{{"code", "s" + std::to_string(i)}, {"name", "サービス" + std::to_string(i)}, {"display", "ok"}});
	StatInputs big;
	big.mode = "org";
	big.hub = Json{{"services", many}};
	const auto clipped = render_stat(big);
	LAPILLI_CHECK(lapilli::text::js_length(clipped) < 2000);
	LAPILLI_CHECK(contains(clipped, "\n- ほか "));
}

LAPILLI_TEST("偽の Gateway: IDENTIFY・鼓動・READY・dispatch、切れたら resume_gateway_url へ RESUME") {
	std::mutex mutex;
	std::vector<Json> hands;
	std::string resume_target;
	FakeGateway* self = nullptr;
	FakeGateway gateway([&](Ws& ws, int index) {
		write_text(ws, hello(1000));
		const auto hand = await_hand(ws);
		{
			std::lock_guard lock(mutex);
			hands.push_back(hand);
		}
		if (index == 1) {
			write_text(ws, ready(1, self->url()));
			write_text(ws, lapilli::json::stringify(Json{{"op", 0}, {"s", 2}, {"t", "INTERACTION_CREATE"}, {"d", interaction("budget")}}));
			//ふつうに閉じる (繋ぎ直しは続きから)
			ws.close(websocket::close_reason(websocket::close_code::going_away));
			return;
		}
		write_text(ws, R"({"op":0,"s":3,"t":"RESUMED","d":{}})");
		ack_loop(ws);
	});
	self = &gateway;

	Waiter waiter;
	std::vector<GatewayDispatch> dispatches;
	std::vector<std::string> readies;
	std::vector<std::string> warnings;
	DiscordGatewayOptions options;
	options.url = gateway.url();
	options.token = "bot-secret";
	options.connect_timeout = 2000ms;
	options.jitter = [] { return 0.0; };
	options.on_dispatch = [&](const GatewayDispatch& d) {
		std::lock_guard lock(waiter.mutex);
		dispatches.push_back(d);
		waiter.notify();
	};
	options.on_ready = [&](const std::string& app) {
		std::lock_guard lock(waiter.mutex);
		readies.push_back(app);
		waiter.notify();
	};
	options.warn = [&](const std::string& w) {
		std::lock_guard lock(waiter.mutex);
		warnings.push_back(w);
	};
	DiscordGateway client(options);
	client.start();
	LAPILLI_CHECK(waiter.wait([&] { return dispatches.size() == 1u; }));
	//続きからの RESUME が届くのを待つ (繋ぎ直しは 1 秒おく)
	for (int i = 0; i < 250; ++i) {
		{
			std::lock_guard lock(mutex);
			if (hands.size() >= 2) break;
		}
		std::this_thread::sleep_for(20ms);
	}
	client.stop();
	std::lock_guard lock(mutex);
	LAPILLI_CHECK(hands.size() >= 2u);
	LAPILLI_CHECK(hands[0]["op"] == 2);
	LAPILLI_CHECK(hands[0]["d"]["token"] == "bot-secret");
	LAPILLI_CHECK(hands[1]["op"] == 6);
	LAPILLI_CHECK(hands[1]["d"]["session_id"] == "sess-1");
	LAPILLI_CHECK(hands[1]["d"]["seq"] == 2);
	LAPILLI_CHECK(dispatches.at(0).type == "INTERACTION_CREATE");
	LAPILLI_CHECK(readies.size() >= 1u && readies[0] == "222222222222222222");
	LAPILLI_CHECK(client.application_id() == std::optional<std::string>("222222222222222222"));
	for (const auto& w : warnings) LAPILLI_CHECK(!contains(w, "bot-secret"));
}

LAPILLI_TEST("偽の Gateway: 認証の誤り (4004) では繋ぎ直さない") {
	FakeGateway gateway([&](Ws& ws, int) {
		write_text(ws, hello(1000));
		await_hand(ws);
		ws.close(websocket::close_reason(static_cast<std::uint16_t>(4004)));
	});
	Waiter waiter;
	std::vector<std::string> warnings;
	DiscordGatewayOptions options;
	options.url = gateway.url();
	options.token = "bad-token";
	options.connect_timeout = 2000ms;
	options.jitter = [] { return 0.5; };
	options.warn = [&](const std::string& w) {
		std::lock_guard lock(waiter.mutex);
		warnings.push_back(w);
		waiter.notify();
	};
	DiscordGateway client(options);
	client.start();
	LAPILLI_CHECK(waiter.wait([&] {
		for (const auto& w : warnings)
			if (contains(w, "4004")) return true;
		return false;
	}));
	std::this_thread::sleep_for(1500ms);	//繋ぎ直しなら 1 秒で来る
	client.stop();
	LAPILLI_CHECK(gateway.connections.load() == 1);
	LAPILLI_CHECK(!client.ready());
	std::lock_guard lock(waiter.mutex);
	for (const auto& w : warnings) LAPILLI_CHECK(!contains(w, "bad-token"));
}
