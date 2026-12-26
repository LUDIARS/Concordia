// Domain: discord-chat-relay
// P6c: Discord チャット中継の Discord 面・起動の形・管理の口 (TS 版 src/discord/chat-relay-surface.test.ts・
// src/discord-chat-relay/admin-route.test.ts の場合を写す。Gateway の MESSAGE_CREATE の読み方は discord.js の読み方に合わせて確かめる)
#include "chat_relay/runtime.hpp"
#include "chat_relay/secrets.hpp"
#include "chat_relay/surface.hpp"
#include "http/discord_chat_relay_routes.hpp"
#include "line_webhook/secrets.hpp"
#include "line_webhook/talk_links.hpp"
#include "notify/discord_rest.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <mutex>

#ifdef _WIN32
#include "support/msvc/posix_shim.hpp"
#else
#include <unistd.h>
#endif

using namespace concordia;
using namespace concordia::chat_relay;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

namespace {

Json obj(const char* text) { return lapilli::json::parse(text); }
std::string line(const Json& value) { return lapilli::json::stringify(value); }

const std::string kFamily = "123456789012345678";
const std::string kThread = "323456789012345678";
const std::string kNotice = "223456789012345678";
const std::string kBot = "723456789012345678";
const std::string kBus = "923456789012345678";
const std::string kGuild = "523456789012345678";
//テスト値 (実物ではない)
const std::string kToken = "example-relay-token";

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

Target family_target(std::vector<std::string> notice = {}) {
	Target t;
	t.name = "mf";
	t.url = "http://192.0.2.10/integrations/discord";
	t.channel_ids = {kFamily};
	t.notice_channel_ids = std::move(notice);
	t.enabled = true;
	return t;
}

line_webhook::RelayOutcome responded(const std::string& body, int status = 200) {
	line_webhook::RelayOutcome outcome;
	outcome.responded = true;
	outcome.status = status;
	outcome.body = body;
	return outcome;
}

SurfaceMessage human(bool thread = false) {
	SurfaceMessage m;
	m.id = "423456789012345678";
	m.guild_id = kGuild;
	m.channel_id = thread ? kThread : kFamily;
	m.content = "  今日の連絡帳なに書こう  ";
	m.author_id = "623456789012345678";
	m.author_display_name = "neco";
	m.mention_ids = {kBot};
	m.created_ms = 1792306800000;
	return m;
}

SurfaceMessage bus_post() {
	SurfaceMessage m;
	m.id = "433456789012345678";
	m.guild_id = kGuild;
	m.channel_id = kNotice;
	m.content = "バスが 5 分遅れています";
	m.webhook_id = kBus;
	m.author_id = kBus;
	m.author_bot = true;
	m.author_display_name = "おおぞらバス";
	m.embeds = {NoticeEmbed{"運行情報", "朝便", {NoticeEmbedField{"園", "さくら"}}}};
	m.created_ms = 1792393200000;
	return m;
}

struct Posted {
	std::string channel;
	std::string message;
	std::string content;
};

//中継サービス (送信器は代役) と Discord 面
struct Fixture {
	std::vector<Target> targets{family_target()};
	line_webhook::RelayOutcome outcome = responded(R"({"replies":[]})");
	std::vector<line_webhook::RelayInput> sent;
	std::vector<std::string> session_channels;
	std::map<std::string, std::string> parents;
	std::vector<Posted> posted;
	int fail_post_after = -1;
	std::vector<std::string> infos;
	std::vector<std::string> warns;
	std::vector<line_webhook::NoticePushRequest> pushes;
	line_webhook::NoticePushReport push_report{"", 1, 1, {}};
	std::unique_ptr<RelayService> service;
	std::unique_ptr<Surface> surface;

	explicit Fixture(std::vector<Target> t = {family_target()}) : targets(std::move(t)) {
		ServiceDeps deps;
		deps.targets = [this] { return targets; };
		deps.relay_token = [](const std::string&) { return std::optional<std::string>(kToken); };
		deps.send = [this](const line_webhook::RelayInput& input) {
			sent.push_back(input);
			return outcome;
		};
		deps.line_push = [this](const line_webhook::NoticePushRequest& request) {
			pushes.push_back(request);
			return push_report;
		};
		service = std::make_unique<RelayService>(std::move(deps));
		SurfaceDeps s;
		s.service = service.get();
		s.is_session_channel = [this](const std::string& id) {
			return std::find(session_channels.begin(), session_channels.end(), id) != session_channels.end();
		};
		s.bot_user_id = [] { return std::optional<std::string>(kBot); };
		s.parent_of = [this](const std::string& id) {
			const auto it = parents.find(id);
			return it == parents.end() ? std::optional<std::string>() : std::optional<std::string>(it->second);
		};
		s.post_reply = [this](const std::string& channel, const std::string& message, const std::string& content) {
			if (fail_post_after >= 0 && static_cast<int>(posted.size()) >= fail_post_after) return false;
			posted.push_back(Posted{channel, message, content});
			return true;
		};
		s.info = [this](const std::string& text) { infos.push_back(text); };
		s.warn = [this](const std::string& text) { warns.push_back(text); };
		parents[kThread] = kFamily;
		surface = std::make_unique<Surface>(std::move(s));
	}
	Json body(std::size_t index = 0) const { return lapilli::json::parse(sent.at(index).body); }
	std::string logged() const {
		std::string all;
		for (const auto& text : infos) all += text + "\n";
		for (const auto& text : warns) all += text + "\n";
		return all;
	}
};

} // namespace

//--- MESSAGE_CREATE の読み方

LAPILLI_TEST("gateway: MESSAGE_CREATE を discord.js と同じ読み方で取り出す") {
	const auto data = obj(R"({"id":"423456789012345678","channel_id":"123456789012345678","guild_id":"523456789012345678",
		"content":"hi","type":19,"author":{"id":"623456789012345678","username":"neco-user","global_name":"neco-global"},
		"member":{"nick":"neco"},"mentions":[{"id":"723456789012345678"}],
		"embeds":[{"title":"t","url":"https://example.test/x","fields":[{"name":"a","value":"b","inline":true}]}]})");
	const auto m = parse_message_create(data);
	LAPILLI_CHECK(m.has_value());
	LAPILLI_CHECK(m->id == "423456789012345678" && m->channel_id == kFamily && m->guild_id == std::optional<std::string>(kGuild));
	LAPILLI_CHECK(!m->system && !m->author_bot && !m->webhook_id);
	LAPILLI_CHECK_EQ(m->author_display_name, std::string("neco"));
	LAPILLI_CHECK(m->mention_ids == std::vector<std::string>{kBot});
	LAPILLI_CHECK(m->embeds == (std::vector<NoticeEmbed>{NoticeEmbed{"t", std::nullopt, {NoticeEmbedField{"a", "b"}}}}));
	//discord.js の createdAt は snowflake の時刻
	LAPILLI_CHECK_EQ(m->created_ms, std::int64_t{1521030365947});
	LAPILLI_CHECK_EQ(snowflake_ms("x"), std::int64_t{0});

	auto no_nick = data;
	no_nick["member"] = obj(R"({"nick":null})");
	LAPILLI_CHECK_EQ(parse_message_create(no_nick)->author_display_name, std::string("neco-global"));
	no_nick.erase("member");
	no_nick["author"]["global_name"] = nullptr;
	LAPILLI_CHECK_EQ(parse_message_create(no_nick)->author_display_name, std::string("neco-user"));
	auto system = data;
	for (int type : {0, 19, 20, 23}) {
		system["type"] = type;
		LAPILLI_CHECK(!parse_message_create(system)->system);
	}
	for (int type : {7, 18, 21}) {
		system["type"] = type;
		LAPILLI_CHECK(parse_message_create(system)->system);
	}
	auto webhook = data;
	webhook["webhook_id"] = kBus;
	webhook["author"]["bot"] = true;
	const auto hooked = parse_message_create(webhook);
	LAPILLI_CHECK(hooked->webhook_id == std::optional<std::string>(kBus) && hooked->author_bot);
	LAPILLI_CHECK(!parse_message_create(obj(R"({"id":"1","channel_id":"2"})")).has_value());
	LAPILLI_CHECK(!parse_message_create(obj("[]")).has_value());
}

LAPILLI_TEST("gateway: スレッドの親を GUILD_CREATE・THREAD_*・CHANNEL_* から覚え、他のギルドは見ない") {
	ChannelPlaces places(kGuild);
	places.observe("GUILD_CREATE", obj(R"({"id":"523456789012345678",
		"channels":[{"id":"123456789012345678","type":0,"parent_id":"999999999999999990"}],
		"threads":[{"id":"323456789012345678","type":11,"parent_id":"123456789012345678"}]})"));
	LAPILLI_CHECK(places.find(kFamily) == std::optional<std::optional<std::string>>(std::optional<std::string>()));
	LAPILLI_CHECK(places.find(kThread) == std::optional<std::optional<std::string>>(std::optional<std::string>(kFamily)));
	LAPILLI_CHECK(!places.find("888888888888888888").has_value());
	places.observe("GUILD_CREATE", obj(R"({"id":"111111111111111111","threads":[{"id":"888888888888888888","type":11,"parent_id":"1"}]})"));
	places.observe("THREAD_CREATE", obj(R"({"id":"777777777777777777","guild_id":"111111111111111111","type":11,"parent_id":"1"})"));
	LAPILLI_CHECK(!places.find("888888888888888888").has_value() && !places.find("777777777777777777").has_value());
	places.observe("THREAD_CREATE", obj(R"({"id":"666666666666666666","guild_id":"523456789012345678","type":12,"parent_id":"123456789012345678"})"));
	LAPILLI_CHECK(places.find("666666666666666666") == std::optional<std::optional<std::string>>(std::optional<std::string>(kFamily)));
	places.observe("THREAD_DELETE", obj(R"({"id":"666666666666666666","guild_id":"523456789012345678","type":12})"));
	LAPILLI_CHECK(!places.find("666666666666666666").has_value());
	places.observe("THREAD_LIST_SYNC", obj(R"({"guild_id":"523456789012345678","threads":[{"id":"555555555555555555","type":10,"parent_id":"123456789012345678"}]})"));
	LAPILLI_CHECK(places.find("555555555555555555").has_value());
	places.observe("CHANNEL_CREATE", obj(R"({"id":"444444444444444444","guild_id":"523456789012345678","type":0})"));
	LAPILLI_CHECK(places.find("444444444444444444") == std::optional<std::optional<std::string>>(std::optional<std::string>()));
}

LAPILLI_TEST("gateway: reply の本文はメンションを展開せず、返信先の人もメンションしない") {
	LAPILLI_CHECK_EQ(line(reply_body("423456789012345678", "どうぞ @everyone")), line(obj(R"({"content":"どうぞ @everyone",
		"allowed_mentions":{"parse":[],"replied_user":false},"message_reference":{"message_id":"423456789012345678","fail_if_not_exists":true}})")));
}

//--- Discord 面 (人の発言)

LAPILLI_TEST("surface: 登録チャンネルの人間の発言を転送し、返事を元の発言への返信として順に投稿する") {
	Fixture f;
	f.outcome = responded(R"({"replies":[{"text":"どうぞ"},{"text":"例: 公園"}]})");
	f.surface->handle(human());
	LAPILLI_CHECK_EQ(f.sent.size(), std::size_t{1});
	const auto body = f.body();
	LAPILLI_CHECK(body["channelId"] == kFamily && body["threadId"].is_null() && body["text"] == "今日の連絡帳なに書こう");
	LAPILLI_CHECK(body["mentionsBot"] == true && body["author"]["displayName"] == "neco" && body["sentAt"] == "2026-10-18T07:00:00.000Z");
	LAPILLI_CHECK_EQ(f.posted.size(), std::size_t{2});
	LAPILLI_CHECK(f.posted[0].channel == kFamily && f.posted[0].message == "423456789012345678" && f.posted[0].content == "どうぞ");
	LAPILLI_CHECK_EQ(f.posted[1].content, std::string("例: 公園"));
}

LAPILLI_TEST("surface: スレッド内の発言はスレッド ID を付けて転送し、返事はスレッドへ投稿する") {
	Fixture f;
	f.outcome = responded(R"({"replies":[{"text":"どうぞ"}]})");
	f.surface->handle(human(true));
	const auto body = f.body();
	LAPILLI_CHECK(body["channelId"] == kFamily && body["threadId"] == kThread);
	LAPILLI_CHECK(f.posted.size() == 1 && f.posted[0].channel == kThread);
}

LAPILLI_TEST("surface: bot・webhook・システム・guild 外・未登録チャンネル・メンションなしの扱い") {
	auto bot = human();
	bot.author_id = kBot;
	bot.author_bot = true;
	auto hook = human();
	hook.webhook_id = "823456789012345678";
	auto system = human();
	system.system = true;
	auto outside = human();
	outside.guild_id.reset();
	auto unknown = human();
	unknown.channel_id = "999999999999999999";
	for (const auto& message : {bot, hook, system, outside, unknown}) {
		Fixture f;
		f.surface->handle(message);
		LAPILLI_CHECK(f.sent.empty());
	}
	Fixture f;
	auto plain = human();
	plain.mention_ids.clear();
	f.surface->handle(plain);
	LAPILLI_CHECK(f.body()["mentionsBot"] == false);
}

LAPILLI_TEST("surface: セッション中継と重なるチャンネル (チャンネル・スレッドの親) は転送せず、target 名と種別だけをログに残す") {
	for (const bool thread : {false, true}) {
		Fixture f;
		f.session_channels = {kFamily};
		f.surface->handle(human(thread));
		LAPILLI_CHECK(f.sent.empty() && f.posted.empty());
		LAPILLI_CHECK(f.warns == std::vector<std::string>{"discord chat relay target=mf failure=session_channel_conflict"});
	}
}

LAPILLI_TEST("surface: 本文が空の発言は転送しない") {
	Fixture f;
	auto empty = human();
	empty.content = "   ";
	f.surface->handle(empty);
	LAPILLI_CHECK(f.sent.empty() && f.posted.empty());
}

LAPILLI_TEST("surface: 失敗は投稿せず、ログに本文・名前・トークンを出さない") {
	Fixture f;
	f.outcome = responded(R"({"error":"x"})", 502);
	f.surface->handle(human());
	LAPILLI_CHECK(f.posted.empty());
	LAPILLI_CHECK(f.warns == std::vector<std::string>{"discord chat relay target=mf failure=upstream_status status=502"});
	for (const std::string& secret : std::vector<std::string>{"連絡帳", "neco", kToken}) LAPILLI_CHECK(!contains(f.logged(), secret));
}

LAPILLI_TEST("surface: 再接続で同じ発言が届いても 1 回だけ転送する") {
	Fixture f;
	f.outcome = responded(R"({"replies":[{"text":"どうぞ"}]})");
	f.surface->handle(human());
	f.surface->handle(human());
	LAPILLI_CHECK_EQ(f.sent.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(f.posted.size(), std::size_t{1});
	LAPILLI_CHECK(f.infos == std::vector<std::string>{"discord chat relay target=mf skipped=duplicate_message"});
}

LAPILLI_TEST("surface: 投稿に失敗したら残りの返事は出さずにログに残す") {
	Fixture f;
	f.outcome = responded(R"({"replies":[{"text":"1"},{"text":"2"}]})");
	f.fail_post_after = 0;
	f.surface->handle(human());
	LAPILLI_CHECK(f.posted.empty());
	LAPILLI_CHECK(f.warns == std::vector<std::string>{"discord chat relay target=mf failure=post_failed"});
}

//--- Discord 面 (お知らせのチャンネル)

LAPILLI_TEST("surface: webhook のお知らせを kind: notice で転送し、LINE への push の件数だけをログに残す") {
	Fixture f({family_target({kNotice})});
	f.outcome = responded(R"({"replies":[],"linePush":[{"text":"バスが遅れています"}]})");
	f.surface->handle(bus_post());
	const auto body = f.body();
	LAPILLI_CHECK(body["kind"] == "notice" && body["channelId"] == kNotice && body["threadId"].is_null());
	LAPILLI_CHECK(body["text"] == "バスが 5 分遅れています");
	LAPILLI_CHECK(body["author"] == obj(R"({"id":"923456789012345678","displayName":"おおぞらバス","bot":true,"webhookId":"923456789012345678"})"));
	LAPILLI_CHECK(body["embeds"] == obj(R"([{"title":"運行情報","description":"朝便","fields":[{"name":"園","value":"さくら"}]}])"));
	LAPILLI_CHECK(!contains(f.sent[0].body, "example.test"));
	LAPILLI_CHECK(f.pushes.size() == 1 && f.pushes[0].service == "mf" && f.pushes[0].message_id == "433456789012345678");
	LAPILLI_CHECK(f.posted.empty());
	LAPILLI_CHECK(f.infos == std::vector<std::string>{"discord chat relay target=mf line_push talks=1 sent=1"});
	for (const std::string& secret : std::vector<std::string>{"遅れて", kToken}) LAPILLI_CHECK(!contains(f.logged(), secret));
}

LAPILLI_TEST("surface: push の失敗は status だけを残し、429 は月間上限、送れなかったものは unreachable と書く") {
	Fixture f({family_target({kNotice})});
	f.outcome = responded(R"({"replies":[],"linePush":[{"text":"x"}]})");
	f.push_report = line_webhook::NoticePushReport{"", 2, 0, {429, std::nullopt}};
	f.surface->handle(bus_post());
	LAPILLI_CHECK(f.warns == std::vector<std::string>{
		"discord chat relay target=mf line_push talks=2 sent=0 failed=2 statuses=429(monthly_limit),unreachable"});
	Fixture g({family_target({kNotice})});
	g.outcome = f.outcome;
	g.push_report = line_webhook::NoticePushReport{"push_disabled", 0, 0, {}};
	g.surface->handle(bus_post());
	LAPILLI_CHECK(g.infos == std::vector<std::string>{"discord chat relay target=mf line_push=skipped reason=push_disabled"});
}

LAPILLI_TEST("surface: お知らせのチャンネルでも人の発言・Cc 自身の bot・システムは拾わず、発言のチャンネルの bot も拾わない") {
	auto person = bus_post();
	person.author_bot = false;
	person.webhook_id.reset();
	person.author_id = "623456789012345678";
	auto self = bus_post();
	self.author_id = kBot;
	self.webhook_id.reset();
	auto system = bus_post();
	system.system = true;
	auto in_family = bus_post();
	in_family.channel_id = kFamily;
	for (const auto& message : {person, self, system, in_family}) {
		Fixture f({family_target({kNotice})});
		f.surface->handle(message);
		LAPILLI_CHECK(f.sent.empty());
	}
}

LAPILLI_TEST("surface: 本文も埋め込みの文字も無いお知らせは転送せず、返事は元の投稿への返信にする") {
	Fixture f({family_target({kNotice})});
	auto empty = bus_post();
	empty.content = " ";
	empty.embeds.clear();
	f.surface->handle(empty);
	LAPILLI_CHECK(f.sent.empty());
	Fixture g({family_target({kNotice})});
	g.outcome = responded(R"({"replies":[{"text":"受け取りました"}]})");
	g.surface->handle(bus_post());
	LAPILLI_CHECK(g.posted.size() == 1 && g.posted[0].channel == kNotice && g.posted[0].message == "433456789012345678");
	LAPILLI_CHECK(g.pushes.empty());
	Fixture h({family_target({kNotice})});
	h.outcome = responded(R"({"replies":[{"text":"1"}]})");
	h.fail_post_after = 0;
	h.surface->handle(bus_post());
	LAPILLI_CHECK(h.warns == std::vector<std::string>{"discord chat relay target=mf kind=notice failure=post_failed"});
}

//--- 起動の形 (Gateway の知らせ → 作業の列 → 転送 → REST で返信)

namespace {

class FakeSessions final : public SessionChannels {
public:
	bool contains(const std::string& id) override { return id == blocked; }
	std::string blocked;
};

struct RestLog {
	std::mutex mutex;
	std::vector<lapilli::http::ClientRequest> requests;
	notify::Fetch fetch() {
		return [this](const lapilli::http::ClientRequest& request) {
			std::lock_guard lock(mutex);
			requests.push_back(request);
			lapilli::http::ClientResponse response;
			response.status = 200;
			if (request.method == "GET") response.body = R"({"id":"313456789012345678","type":11,"parent_id":"123456789012345678"})";
			else response.body = R"({"id":"1"})";
			return response;
		};
	}
};

Json message_create(const std::string& channel, const std::string& guild = kGuild, bool bot = false) {
	Json data = obj(R"({"id":"423456789012345678","type":0,"content":"今日の連絡帳なに書こう","author":{"id":"623456789012345678","username":"neco-user"},"mentions":[]})");
	data["channel_id"] = channel;
	data["guild_id"] = guild;
	data["author"]["bot"] = bot;
	return data;
}

} // namespace

LAPILLI_TEST("runtime: 決めたギルドの MESSAGE_CREATE を転送し、REST で返信する。知らないチャンネルは REST で親を読む") {
	RestLog rest_log;
	const notify::DiscordRest rest(notify::DiscordRestConfig{.api_base = "http://127.0.0.1:1/api/v10", .token = "fake-token"}, rest_log.fetch(),
		[](std::chrono::milliseconds) {});
	std::vector<line_webhook::RelayInput> relayed;
	std::mutex relayed_mutex;
	std::vector<std::string> logs;
	std::mutex log_mutex;
	RuntimeParts parts;
	auto settings = std::make_unique<line_webhook::MemorySettings>();
	settings->set(std::string(kTargetsSettingKey), line(Json(std::vector<std::string>{
		line(obj(R"({"name":"mf","url":"http://192.0.2.10/integrations/discord","channelIds":["123456789012345678"],"enabled":true})"))})));
	settings->set(secret_key("mf", "relay_token"), kToken);
	parts.settings = std::move(settings);
	parts.talk_links = std::make_unique<line_webhook::MemoryTalkLinkStore>();
	auto sessions = std::make_unique<FakeSessions>();
	sessions->blocked = "213456789012345678";
	parts.session_channels = std::move(sessions);
	parts.guild_id = kGuild;
	parts.send = [&relayed, &relayed_mutex](const line_webhook::RelayInput& input) {
		std::lock_guard lock(relayed_mutex);
		relayed.push_back(input);
		line_webhook::RelayOutcome outcome;
		outcome.responded = true;
		outcome.status = 200;
		outcome.body = R"({"replies":[{"text":"どうぞ"}]})";
		return outcome;
	};
	Runtime runtime(std::move(parts), rest, [&logs, &log_mutex](const std::string& text) {
		std::lock_guard lock(log_mutex);
		logs.push_back(text);
	});
	runtime.set_bot_user_id([] { return std::optional<std::string>(kBot); });
	runtime.on_dispatch(notify::GatewayDispatch{"GUILD_CREATE", obj(R"({"id":"523456789012345678",
		"channels":[{"id":"123456789012345678","type":0},{"id":"213456789012345678","type":0}]})")});
	//別のギルド・bot は落とし、知らないスレッド (313…) は REST で親を読んで転送する
	runtime.on_dispatch(notify::GatewayDispatch{"MESSAGE_CREATE", message_create(kFamily, "111111111111111111")});
	runtime.on_dispatch(notify::GatewayDispatch{"MESSAGE_CREATE", message_create(kFamily, kGuild, true)});
	auto in_thread = message_create("313456789012345678");
	in_thread["id"] = "433456789012345678";
	runtime.on_dispatch(notify::GatewayDispatch{"MESSAGE_CREATE", in_thread});
	runtime.on_dispatch(notify::GatewayDispatch{"MESSAGE_CREATE", message_create(kFamily)});
	runtime.stop();
	LAPILLI_CHECK_EQ(relayed.size(), std::size_t{2});
	std::vector<std::string> threads;
	for (const auto& input : relayed) {
		const auto body = lapilli::json::parse(input.body);
		LAPILLI_CHECK(body["channelId"] == kFamily);
		threads.push_back(body["threadId"].is_null() ? "" : body["threadId"].get<std::string>());
	}
	std::sort(threads.begin(), threads.end());
	LAPILLI_CHECK(threads == (std::vector<std::string>{"", "313456789012345678"}));
	std::vector<std::string> gets;
	std::vector<std::string> posts;
	for (const auto& request : rest_log.requests) {
		if (request.method == "GET") gets.push_back(request.url);
		else {
			posts.push_back(request.url);
			const auto body = lapilli::json::parse(request.body);
			LAPILLI_CHECK(body["allowed_mentions"] == obj(R"({"parse":[],"replied_user":false})"));
			LAPILLI_CHECK(body["content"] == "どうぞ" && body["message_reference"]["fail_if_not_exists"] == true);
		}
	}
	LAPILLI_CHECK(gets == std::vector<std::string>{"http://127.0.0.1:1/api/v10/channels/313456789012345678"});
	std::sort(posts.begin(), posts.end());
	LAPILLI_CHECK(posts == (std::vector<std::string>{"http://127.0.0.1:1/api/v10/channels/123456789012345678/messages",
		"http://127.0.0.1:1/api/v10/channels/313456789012345678/messages"}));
	LAPILLI_CHECK(logs.empty());
}

LAPILLI_TEST("runtime: 点けるのは CONCORDIA_DISCORD_CHAT_RELAY=1 のときだけで、Gateway・DB・鍵が欠ければ起動しない") {
	const notify::DiscordRest rest(notify::DiscordRestConfig{.api_base = "http://127.0.0.1:1/api/v10", .token = "fake-token"});
	std::map<std::string, std::string> values;
	const EnvLookup env = [&values](const char* name) -> std::optional<std::string> {
		const auto it = values.find(name);
		return it == values.end() ? std::nullopt : std::optional<std::string>(it->second);
	};
	const auto log = [](const std::string&) {};
	const std::string missing_key = (std::filesystem::temp_directory_path() / "cc-chat-relay-no-such.key").string();
	LAPILLI_CHECK(create_runtime(env, log, missing_key, false, std::nullopt, nullptr) == nullptr);
	values["CONCORDIA_DISCORD_CHAT_RELAY"] = "1";
	LAPILLI_CHECK_THROWS_AS(create_runtime(env, log, missing_key, false, std::nullopt, &rest), ChatRelayConfigError);
	LAPILLI_CHECK_THROWS_AS(create_runtime(env, log, missing_key, true, kGuild, &rest), ChatRelayConfigError);
	values["CONCORDIA_DB_PATH"] = "/nonexistent/db";
	LAPILLI_CHECK_THROWS_AS(create_runtime(env, log, missing_key, true, kGuild, &rest), ChatRelayConfigError);
	values["CONCORDIA_SECRET_KEY"] = std::string(64, 'a');
	values["CONCORDIA_LINE_API_BASE"] = "http://example.test";
	LAPILLI_CHECK_THROWS_AS(create_runtime(env, log, missing_key, true, kGuild, &rest), ChatRelayConfigError);
	LAPILLI_CHECK_EQ(kChatRelayIntents, 1 | (1 << 9) | (1 << 15));
}

LAPILLI_TEST("runtime: セッション中継の表は無ければ割り当て無し、あれば channel_id の行で判定する (読むだけ)") {
	const auto path = std::filesystem::temp_directory_path() / ("cc-chat-relay-sessions-" + std::to_string(::getpid()) + ".db");
	std::filesystem::remove(path);
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	{
		SqliteSessionChannels sessions(lapilli::sqlite::Database::open(path.string(), options));
		LAPILLI_CHECK(!sessions.contains(kFamily));
		auto db = lapilli::sqlite::Database::open(path.string(), options);
		db.exec("CREATE TABLE discord_session_channels (session_id TEXT PRIMARY KEY, channel_id TEXT NOT NULL, status TEXT NOT NULL, ts INTEGER NOT NULL)");
		db.exec("INSERT INTO discord_session_channels VALUES ('s1', '123456789012345678', 'ended', 1)");
		LAPILLI_CHECK(sessions.contains(kFamily));
		LAPILLI_CHECK(!sessions.contains(kThread));
	}
	std::filesystem::remove(path);
	std::filesystem::remove(path.string() + "-wal");
	std::filesystem::remove(path.string() + "-shm");
}

//--- 管理の口 (DCR-INV-11)

namespace {

struct Admin {
	line_webhook::MemorySettings store;
	std::vector<Target> targets{family_target()};
	http::DiscordChatRelayAdminDeps deps() {
		http::DiscordChatRelayAdminDeps d;
		d.settings = &store;
		d.targets = [this] { return targets; };
		return d;
	}
	ServerResponse call(const std::string& method, const std::string& path, std::string body = {},
		web_sso::AdminActor actor = web_sso::AdminActor::Allowed, std::string remote = "127.0.0.1") {
		ServerRequest r;
		r.method = method;
		r.path = "/v1/admin/discord-chat-relay" + path;
		r.target = r.path;
		r.body = std::move(body);
		r.remote_address = std::move(remote);
		http::RequestContext context;
		context.admin_actor = actor;
		const auto response = http::handle_discord_chat_relay_admin(deps(), r, context);
		return response ? *response : ServerResponse::text(599, "not handled");
	}
};

Json body_of(const ServerResponse& response) { return lapilli::json::parse(response.body); }

} // namespace

LAPILLI_TEST("admin: 一覧は target ごとのチャンネルと設定済みかどうかだけを返す") {
	Admin a;
	LAPILLI_CHECK(body_of(a.call("GET", "/targets")) ==
		obj(R"({"targets":[{"name":"mf","enabled":true,"channel_ids":["123456789012345678"],"relay_token_set":false}]})"));
}

LAPILLI_TEST("admin: 中継トークンを保存・消去し、応答に値を含めない") {
	Admin a;
	const auto put = a.call("PUT", "/targets/mf/secrets/relay_token", " {\"value\":\" " + kToken + " \"}");
	LAPILLI_CHECK_EQ(put.status, 200);
	LAPILLI_CHECK(!contains(put.body, kToken));
	LAPILLI_CHECK(body_of(put) == obj(R"({"ok":true,"relay_token_set":true})"));
	LAPILLI_CHECK_EQ(a.store.rows.at("discord_chat_relay.mf.relay_token"), kToken);
	LAPILLI_CHECK(!contains(a.call("GET", "/targets").body, kToken));
	const auto del = a.call("DELETE", "/targets/mf/secrets/relay_token");
	LAPILLI_CHECK(body_of(del) == obj(R"({"ok":true,"relay_token_set":false})"));
	LAPILLI_CHECK(a.store.rows.empty());
}

LAPILLI_TEST("admin: 未登録の target・未知の field は 404、空や長すぎる値は 400 で保存しない") {
	Admin a;
	const std::string value = "{\"value\":\"" + kToken + "\"}";
	LAPILLI_CHECK_EQ(a.call("PUT", "/targets/nope/secrets/relay_token", value).status, 404);
	LAPILLI_CHECK_EQ(a.call("PUT", "/targets/mf/secrets/channel_secret", value).status, 404);
	LAPILLI_CHECK_EQ(a.call("PUT", "/targets/mf/secrets/relay_token", R"({"value":"  "})").status, 400);
	LAPILLI_CHECK_EQ(a.call("PUT", "/targets/mf/secrets/relay_token", "{\"value\":\"" + std::string(4097, 'x') + "\"}").status, 400);
	LAPILLI_CHECK_EQ(a.call("PUT", "/targets/mf/secrets/relay_token", "nope").status, 400);
	LAPILLI_CHECK(body_of(a.call("PUT", "/targets/mf/secrets/relay_token", R"({"value":""})")) ==
		obj(R"({"error":"invalid_value","detail":"1〜4096 文字で入力します"})"));
	LAPILLI_CHECK(a.store.rows.empty());
	//無効な target も登録済みなら受け付ける
	a.targets[0].enabled = false;
	LAPILLI_CHECK_EQ(a.call("PUT", "/targets/mf/secrets/relay_token", value).status, 200);
}

LAPILLI_TEST("admin: 読むのは管理者か公開側でない loopback、書くのは管理トークンが一致したときだけ。立てていなければ 503") {
	Admin a;
	LAPILLI_CHECK_EQ(a.call("GET", "/targets", {}, web_sso::AdminActor::Missing, "192.0.2.1").status, 403);
	LAPILLI_CHECK_EQ(a.call("PUT", "/targets/mf/secrets/relay_token", R"({"value":"x"})", web_sso::AdminActor::Missing).status, 401);
	LAPILLI_CHECK_EQ(a.call("DELETE", "/targets/mf/secrets/relay_token", {}, web_sso::AdminActor::NotConfigured).status, 403);
	LAPILLI_CHECK(a.store.rows.empty());
	LAPILLI_CHECK_EQ(a.call("POST", "/targets").status, 404);
	LAPILLI_CHECK_EQ(a.call("GET", "/other").status, 404);
	ServerRequest r;
	r.method = "GET";
	r.path = "/v1/admin/discord-chat-relay/targets";
	r.remote_address = "127.0.0.1";
	const auto unavailable = http::handle_discord_chat_relay_admin(http::DiscordChatRelayAdminDeps{}, r, http::RequestContext{});
	LAPILLI_CHECK(unavailable && unavailable->status == 503 && contains(unavailable->body, "discord_chat_relay_unavailable"));
	r.path = "/v1/admin/line-webhook";
	LAPILLI_CHECK(!http::handle_discord_chat_relay_admin(http::DiscordChatRelayAdminDeps{}, r, http::RequestContext{}).has_value());
}
