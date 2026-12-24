// Domain: chat-platforms
// Slack (計画の決定 35、P6e)。TS 版 src/slack/render.test.ts (sanitizeSlackMentions・truncateForSlack)、slash.test.ts
// (parseSlashCommand・subFromCoCommand・help)、config.test.ts (DB が env より優先・暗号化した値・平文の値) の場合を写し、
// Web API の送り方、Socket Mode の判断、slash の答え、催促の写し、それに手元に立てた偽の Socket Mode (Beast の WebSocket) との往復を試す。
#include "control_cards/reminder.hpp"
#include "control_cards/schema.hpp"
#include "shared/secret_box.hpp"
#include "notify/ws_link.hpp"
#include "slack/config.hpp"
#include "slack/runtime.hpp"
#include "slack/slash.hpp"
#include "slack/socket_mode.hpp"
#include "slack/socket_mode_session.hpp"
#include "slack/text.hpp"
#include "slack/web_api.hpp"
#include "web_push/reminder_fanout.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

using namespace concordia;
using namespace concordia::slack;
using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace net = boost::asio;
using tcp = net::ip::tcp;
using namespace std::chrono_literals;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

const std::string kTeam = "T0TEAM0001";
const std::string kHub = "C0HUB00001";

EnvLookup env_of(const std::map<std::string, std::string>& values) {
	return [values](const char* name) -> std::optional<std::string> {
		const auto it = values.find(name);
		return it == values.end() ? std::nullopt : std::optional<std::string>(it->second);
	};
}

std::map<std::string, std::string> base_env() {
	return {{"CONCORDIA_SLACK_ENABLED", "1"}, {"CONCORDIA_SLACK_BOT_TOKEN", "xoxb-env-secret"}, {"CONCORDIA_SLACK_CHANNEL_ID", kHub}};
}

std::string key32() { return std::string(32, 'k'); }

ClientResponse json_response(int status, const std::string& body) {
	ClientResponse r;
	r.status = status;
	r.body = body;
	return r;
}

std::string header_of(const ClientRequest& request, const std::string& name) {
	for (const auto& [k, v] : request.headers) {
		if (k == name) return v;
	}
	return {};
}

control_cards::ControlCard card(std::string id = "card-1", std::optional<std::string> owner = std::nullopt) {
	control_cards::ControlCard c;
	c.id = std::move(id);
	c.summary = "Actio のタスクを確かめてほしい";
	c.project = "actio";
	c.state = control_cards::CardState::open;
	c.remind_at = 1000;
	c.raised_at = 1;
	c.owner_user_id = std::move(owner);
	return c;
}

notify::StatInputs stat_inputs() {
	notify::StatInputs inputs;
	inputs.mode = "solo";
	Json services = Json::array();
	services.push_back(Json{{"code", "actio"}, {"name", "Actio <!channel>"}, {"display", "ok"}, {"attention", Json::array()}});
	services.push_back(Json{{"code", "memoria"}, {"name", "Memoria"}, {"display", "unreachable"}, {"attention", Json::array({1, 2})}});
	inputs.hub = Json{{"services", services}};
	inputs.open_cards = 3;
	return inputs;
}

SlashDeps slash_deps(std::optional<std::string> team = kTeam) {
	SlashDeps deps;
	deps.channel_id = kHub;
	deps.team_id = [team] { return team; };
	deps.read_stat = [] { return stat_inputs(); };
	return deps;
}

SlashEnvelope envelope(const std::string& text, const std::string& command = "/concordia") {
	SlashEnvelope e;
	e.envelope_id = "env-1";
	e.command = command;
	e.text = text;
	e.team_id = kTeam;
	e.channel_id = kHub;
	e.user_id = "U0USER0001";
	return e;
}

} // namespace

//---- 文の整え方 (TS 版 render.test.ts / slash.test.ts) ----

LAPILLI_TEST("sanitize_mentions: TS 版 sanitizeSlackMentions と同じ置き換え") {
	LAPILLI_CHECK_EQ(sanitize_mentions("注意 <!here> 全員へ"), std::string("注意 @here 全員へ"));
	LAPILLI_CHECK_EQ(sanitize_mentions("<!channel> お知らせです"), std::string("@channel お知らせです"));
	LAPILLI_CHECK_EQ(sanitize_mentions("<!everyone> 緊急です"), std::string("@everyone 緊急です"));
	LAPILLI_CHECK_EQ(sanitize_mentions("<!subteam^S01234567|@ops> に確認"), std::string("@group に確認"));
	LAPILLI_CHECK_EQ(sanitize_mentions("こんにちは <@U12345ABC>"), std::string("こんにちは @U12345ABC"));
	const std::string normal = "普通の文章です。@here とか @channel は変換しない（既に @ だから）。";
	LAPILLI_CHECK_EQ(sanitize_mentions(normal), normal);
	LAPILLI_CHECK_EQ(sanitize_mentions("<!here> と <@UABCDEF> と <!channel> にも通知"), std::string("@here と @UABCDEF と @channel にも通知"));
}

LAPILLI_TEST("neutralize: 呼び出しを消した後に & < > を escape し、Slack の書き方が残らない") {
	LAPILLI_CHECK_EQ(neutralize("<!channel> a&b <https://x|y> <!date^1|z>"), std::string("@channel a&amp;b &lt;https://x|y&gt; &lt;!date^1|z&gt;"));
	LAPILLI_CHECK_EQ(neutralize("ふつうの文"), std::string("ふつうの文"));
}

LAPILLI_TEST("truncate_for_slack: 上限を超えたら末尾を … にする (コードポイントで数える)") {
	LAPILLI_CHECK_EQ(truncate_for_slack("abcdef", 4), std::string("abc…"));
	LAPILLI_CHECK_EQ(truncate_for_slack("abcd", 4), std::string("abcd"));
	LAPILLI_CHECK_EQ(truncate_for_slack("あいうえお", 3), std::string("あい…"));
	LAPILLI_CHECK_EQ(truncate_for_slack("一\n二", 10), std::string("一\n二"));
}

LAPILLI_TEST("parse_slash_text と sub_from_co_command: TS 版 parseSlashCommand・subFromCoCommand") {
	LAPILLI_CHECK(parse_slash_text("").sub == "help" && parse_slash_text("").args.empty());
	LAPILLI_CHECK(parse_slash_text("   ").sub == "help");
	LAPILLI_CHECK(parse_slash_text("stat").sub == "stat");
	LAPILLI_CHECK(parse_slash_text("PRS").sub == "prs");
	const auto spawn = parse_slash_text("spawn claude E:/x");
	LAPILLI_CHECK(spawn.sub == "spawn" && spawn.args == "claude E:/x");
	LAPILLI_CHECK_EQ(sub_from_co_command("/co-stat"), std::string("stat"));
	LAPILLI_CHECK_EQ(sub_from_co_command("/co-prs"), std::string("prs"));
	LAPILLI_CHECK_EQ(sub_from_co_command("/co-STAT"), std::string("stat"));
	LAPILLI_CHECK(sub_from_co_command("/concordia").empty());
	LAPILLI_CHECK(sub_from_co_command("/cospawn").empty());
	LAPILLI_CHECK(sub_from_co_command("").empty());
	LAPILLI_CHECK(sub_from_co_command("/co-").empty());
}

//---- 設定 (TS 版 config.test.ts / types.ts) ----

LAPILLI_TEST("設定: CONCORDIA_SLACK_ENABLED=1 のときだけ。env だけでも決まる") {
	LAPILLI_CHECK(!resolve_slack_config(env_of({}), {}, nullptr));
	auto env = base_env();
	env["CONCORDIA_SLACK_ENABLED"] = "0";
	LAPILLI_CHECK(!resolve_slack_config(env_of(env), {}, nullptr));
	const auto config = resolve_slack_config(env_of(base_env()), {}, nullptr);
	LAPILLI_CHECK(config.has_value());
	LAPILLI_CHECK_EQ(config->bot_token, std::string("xoxb-env-secret"));
	LAPILLI_CHECK_EQ(config->channel_id, kHub);
	LAPILLI_CHECK_EQ(config->api_base, std::string("https://slack.com/api"));
	LAPILLI_CHECK(!config->socket_mode && !config->loopback);
}

LAPILLI_TEST("設定: DB (slack_config) の値が env より優先、無いキーは env。暗号化した値も平文の値も読む") {
	const shared::SecretBox box(key32());
	std::map<std::string, std::string> stored;
	stored[kKeyChannel] = box.encrypt("C0DBCHAN01");
	stored[kKeyBotToken] = box.encrypt("xoxb-db");
	auto env = base_env();
	env["CONCORDIA_SLACK_APP_TOKEN"] = "xapp-env";
	env["CONCORDIA_SLACK_SOCKET_MODE"] = "1";
	auto config = resolve_slack_config(env_of(env), stored, &box);
	LAPILLI_CHECK(config.has_value());
	LAPILLI_CHECK_EQ(config->channel_id, std::string("C0DBCHAN01"));
	LAPILLI_CHECK_EQ(config->bot_token, std::string("xoxb-db"));
	LAPILLI_CHECK_EQ(config->app_token, std::string("xapp-env"));
	LAPILLI_CHECK(config->socket_mode);
	//TS 版の古い平文の値もそのまま読む
	stored[kKeyChannel] = "C0LEGACY01";
	LAPILLI_CHECK_EQ(resolve_slack_config(env_of(env), stored, &box)->channel_id, std::string("C0LEGACY01"));
	//DB の enabled が 0 なら TS 版と同じく点けない。1 でも env が無ければ点けない (C++ 版の opt-in)
	stored[kKeyEnabled] = box.encrypt("0");
	LAPILLI_CHECK(!resolve_slack_config(env_of(env), stored, &box));
	stored[kKeyEnabled] = box.encrypt("1");
	LAPILLI_CHECK(resolve_slack_config(env_of(env), stored, &box).has_value());
	env.erase("CONCORDIA_SLACK_ENABLED");
	LAPILLI_CHECK(!resolve_slack_config(env_of(env), stored, &box));
}

LAPILLI_TEST("設定: 復号できない値・鍵の無い暗号文は起動を断り、文言にトークンを出さない") {
	const shared::SecretBox box(key32());
	const shared::SecretBox other(std::string(32, 'z'));
	std::map<std::string, std::string> stored;
	stored[kKeyBotToken] = other.encrypt("xoxb-other-secret");
	try {
		resolve_slack_config(env_of(base_env()), stored, &box);
		LAPILLI_CHECK(false);
	} catch (const SlackConfigError& error) {
		LAPILLI_CHECK(contains(error.what(), "bot_token_enc"));
		LAPILLI_CHECK(!contains(error.what(), "xoxb"));
	}
	LAPILLI_CHECK_THROWS_AS(resolve_slack_config(env_of(base_env()), stored, nullptr), SlackConfigError);
}

LAPILLI_TEST("設定: 足りない・形の違う値は起動を断る") {
	auto env = base_env();
	env.erase("CONCORDIA_SLACK_BOT_TOKEN");
	LAPILLI_CHECK_THROWS_AS(resolve_slack_config(env_of(env), {}, nullptr), SlackConfigError);
	env = base_env();
	env["CONCORDIA_SLACK_CHANNEL_ID"] = "general";
	LAPILLI_CHECK_THROWS_AS(resolve_slack_config(env_of(env), {}, nullptr), SlackConfigError);
	env = base_env();
	env["CONCORDIA_SLACK_BOT_TOKEN"] = "xoxb-a\r\nx-evil: 1";
	LAPILLI_CHECK_THROWS_AS(resolve_slack_config(env_of(env), {}, nullptr), SlackConfigError);
	env = base_env();
	env["CONCORDIA_SLACK_SOCKET_MODE"] = "1";
	LAPILLI_CHECK_THROWS_AS(resolve_slack_config(env_of(env), {}, nullptr), SlackConfigError);
	env["CONCORDIA_SLACK_APP_TOKEN"] = "xoxb-not-app";
	LAPILLI_CHECK_THROWS_AS(resolve_slack_config(env_of(env), {}, nullptr), SlackConfigError);
	env["CONCORDIA_SLACK_APP_TOKEN"] = "xapp-1";
	LAPILLI_CHECK(resolve_slack_config(env_of(env), {}, nullptr)->socket_mode);
	env["CONCORDIA_SLACK_API_BASE"] = "https://slack.example/api";
	LAPILLI_CHECK_THROWS_AS(resolve_slack_config(env_of(env), {}, nullptr), SlackConfigError);
	env["CONCORDIA_SLACK_API_BASE"] = "http://127.0.0.1:12980/api/";
	const auto config = resolve_slack_config(env_of(env), {}, nullptr);
	LAPILLI_CHECK(config->loopback && config->api_base == "http://127.0.0.1:12980/api");
}

LAPILLI_TEST("設定: slack_config の表を読む (無ければ空)。DB が無ければ起動を断る") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	LAPILLI_CHECK(read_slack_config_table(db).empty());
	db.exec("CREATE TABLE slack_config (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
	db.exec("INSERT INTO slack_config (key, value) VALUES ('channel_id', 'C0TABLE001')");
	const auto rows = read_slack_config_table(db);
	LAPILLI_CHECK(rows.size() == 1u && rows.at("channel_id") == "C0TABLE001");
	LAPILLI_CHECK_THROWS_AS(load_slack_config(env_of(base_env()), std::nullopt, options, "/nonexistent/key"), SlackConfigError);
	LAPILLI_CHECK(!load_slack_config(env_of({}), std::nullopt, options, "/nonexistent/key"));
}

//---- Web API ----

LAPILLI_TEST("Web API: chat.postMessage は Bearer の Bot トークン、書き方と展開を切り、リダイレクトは追わない") {
	std::vector<ClientRequest> seen;
	SlackApiConfig config;
	config.api_base = "http://127.0.0.1:12980/api";
	config.bot_token = "xoxb-secret";
	const SlackWebApi api(config, [&seen](const ClientRequest& r) {
		seen.push_back(r);
		return json_response(200, R"({"ok":true,"ts":"1.2"})");
	});
	const auto sent = api.post_message(kHub, "本文");
	LAPILLI_CHECK(sent.ok);
	LAPILLI_CHECK_EQ(seen.at(0).url, std::string("http://127.0.0.1:12980/api/chat.postMessage"));
	LAPILLI_CHECK_EQ(header_of(seen[0], "authorization"), std::string("Bearer xoxb-secret"));
	LAPILLI_CHECK(seen[0].redirect == lapilli::http::RedirectMode::error);
	const auto body = lapilli::json::parse(seen[0].body);
	LAPILLI_CHECK(body["channel"] == kHub && body["text"] == "本文");
	LAPILLI_CHECK(body["mrkdwn"] == false && body["parse"] == "none" && body["link_names"] == false);
	LAPILLI_CHECK(body["unfurl_links"] == false && body["unfurl_media"] == false);
}

LAPILLI_TEST("Web API: ok:false は error の符号だけ、429 は短ければ 1 回だけ待って送り直す") {
	int calls = 0;
	std::vector<std::chrono::milliseconds> slept;
	SlackApiConfig config;
	config.api_base = "http://127.0.0.1:12980/api";
	config.bot_token = "xoxb-secret";
	const SlackWebApi failing(config, [](const ClientRequest&) { return json_response(200, R"({"ok":false,"error":"channel_not_found"})"); });
	const auto failed = failing.post_message(kHub, "x");
	LAPILLI_CHECK(!failed.ok && failed.error == "slack error channel_not_found");
	const SlackWebApi odd(config, [](const ClientRequest&) { return json_response(200, R"({"ok":false,"error":"xoxb-secret leaked?"})"); });
	LAPILLI_CHECK_EQ(odd.post_message(kHub, "x").error, std::string("slack error unknown"));
	const SlackWebApi limited(
		config,
		[&calls](const ClientRequest&) {
			++calls;
			if (calls == 1) {
				auto r = json_response(429, "");
				r.headers.emplace_back("retry-after", "2");
				return r;
			}
			return json_response(200, R"({"ok":true})");
		},
		[&slept](std::chrono::milliseconds d) { slept.push_back(d); });
	LAPILLI_CHECK(limited.post_message(kHub, "x").ok);
	LAPILLI_CHECK(calls == 2 && slept.size() == 1u && slept[0] == 2000ms);
	const SlackWebApi long_limit(config, [](const ClientRequest&) {
		auto r = json_response(429, "");
		r.headers.emplace_back("retry-after", "30");
		return r;
	});
	LAPILLI_CHECK_EQ(long_limit.post_message(kHub, "x").error, std::string("slack responded 429"));
}

LAPILLI_TEST("Web API: apps.connections.open は app-level token で呼び、使える URL だけを返す") {
	std::string url = "wss://wss-primary.slack.com/link/?ticket=t-secret";
	std::vector<ClientRequest> seen;
	SlackApiConfig config;
	config.api_base = "http://127.0.0.1:12980/api";
	config.bot_token = "xoxb-secret";
	config.app_token = "xapp-secret";
	SlackWebApi api(config, [&](const ClientRequest& r) {
		seen.push_back(r);
		return json_response(200, lapilli::json::stringify(Json{{"ok", true}, {"url", url}}));
	});
	LAPILLI_CHECK(api.open_connection() == std::optional<std::string>(url));
	LAPILLI_CHECK_EQ(header_of(seen.at(0), "authorization"), std::string("Bearer xapp-secret"));
	LAPILLI_CHECK_EQ(seen[0].url, std::string("http://127.0.0.1:12980/api/apps.connections.open"));
	std::string why;
	url = "wss://evil.example/link";
	LAPILLI_CHECK(!api.open_connection(&why));
	LAPILLI_CHECK(!contains(why, "evil") && !contains(why, "secret"));
	url = "ws://127.0.0.1:12981/";
	LAPILLI_CHECK(!api.open_connection());	//試験用の口のときだけ
	LAPILLI_CHECK(usable_socket_url("ws://127.0.0.1:12981/", true));
	LAPILLI_CHECK(!usable_socket_url("ws://localhost:12981/", true));
	LAPILLI_CHECK(!usable_socket_url("wss://slack.com.evil.example/", false));
	LAPILLI_CHECK(!usable_socket_url("wss://user:pw@wss.slack.com/", false));
	LAPILLI_CHECK(usable_socket_url("wss://slack.com/link", false));
}

//---- Socket Mode の判断 ----

LAPILLI_TEST("Socket Mode: hello、slash_commands は受け手へ、ほかの envelope はすぐ ack") {
	SocketModeSession session;
	LAPILLI_CHECK(session.on_text(R"({"type":"hello","num_connections":1})").hello);
	LAPILLI_CHECK(session.got_hello());
	const auto slash = session.on_text(R"({"envelope_id":"e1","type":"slash_commands","accepts_response_payload":true,
		"payload":{"command":"/concordia","text":"stat","team_id":"T1","channel_id":"C1","user_id":"U1","response_url":"https://hooks.slack.com/x"}})");
	LAPILLI_CHECK(slash.send.empty());
	LAPILLI_CHECK(slash.slash.size() == 1u);
	LAPILLI_CHECK(slash.slash[0].envelope_id == "e1" && slash.slash[0].command == "/concordia" && slash.slash[0].text == "stat");
	LAPILLI_CHECK(slash.slash[0].team_id == "T1" && slash.slash[0].channel_id == "C1" && slash.slash[0].user_id == "U1");
	const auto event = session.on_text(R"({"envelope_id":"e2","type":"events_api","payload":{}})");
	LAPILLI_CHECK(event.send.size() == 1u && lapilli::json::parse(event.send[0]) == (Json{{"envelope_id", "e2"}}));
	LAPILLI_CHECK(session.on_text("{").send.empty());
	LAPILLI_CHECK(session.on_text(R"({"type":"something"})").send.empty());
	LAPILLI_CHECK_EQ(lapilli::json::parse(ack_frame("e3", Json{{"text", "x"}})), (Json{{"envelope_id", "e3"}, {"payload", Json{{"text", "x"}}}}));
}

LAPILLI_TEST("Socket Mode: disconnect はすぐ繋ぎ直し、link_disabled は止まる、閉じられたら待って繋ぎ直す") {
	SocketModeSession session;
	const auto refresh = session.on_text(R"({"type":"disconnect","reason":"refresh_requested"})");
	LAPILLI_CHECK(refresh.reconnect && refresh.immediate && !refresh.fatal);
	LAPILLI_CHECK(contains(refresh.reason, "refresh_requested"));
	const auto disabled = session.on_text(R"({"type":"disconnect","reason":"link_disabled"})");
	LAPILLI_CHECK(disabled.fatal && !disabled.reconnect);
	const auto odd = session.on_text(R"({"type":"disconnect","reason":"<odd reason>"})");
	LAPILLI_CHECK(odd.reconnect && contains(odd.reason, "unknown"));
	const auto closed = session.on_closed(1006);
	LAPILLI_CHECK(closed.reconnect && !closed.immediate);
	LAPILLI_CHECK(!session.got_hello());
}

//---- slash の答え ----

LAPILLI_TEST("slash: stat は Hub のサービスと共有の開いたカード、名前の呼び出しは無効にする") {
	const auto text = decide_slash(slash_deps(), envelope("stat"));
	LAPILLI_CHECK(contains(text, "*Concordia の状態*"));
	LAPILLI_CHECK(contains(text, "動作: solo"));
	LAPILLI_CHECK(contains(text, "Hub: 2 サービス (届かない 1・観測が古い 0・要注意 2)"));
	LAPILLI_CHECK(contains(text, "• Memoria: 届かない (要注意 2)"));
	LAPILLI_CHECK(contains(text, "開いている管制カード: 3 件"));
	LAPILLI_CHECK(!contains(text, "<!channel>") && !contains(text, "<"));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("", "/co-stat")), text);
	auto no_db = slash_deps();
	no_db.read_stat = [] {
		auto inputs = stat_inputs();
		inputs.open_cards.reset();
		return inputs;
	};
	LAPILLI_CHECK(contains(decide_slash(no_db, envelope("STAT")), "開いている管制カード: (DB なし)"));
}

LAPILLI_TEST("slash: help・prs (read_prs の有無)・セッションのコマンド (C++ 版に無い)・知らないサブコマンド") {
	const auto help = decide_slash(slash_deps(), envelope(""));
	LAPILLI_CHECK(contains(help, "/concordia stat") && contains(help, "/concordia prs") && contains(help, "/concordia help"));
	LAPILLI_CHECK(!contains(help, "spawn"));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("help")), help);
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("prs")), std::string(kSlashPrsUnavailable));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("pr")), std::string(kSlashPrsUnavailable));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("", "/co-prs")), std::string(kSlashPrsUnavailable));
	//read_prs があればその答え (neutralize を通る)。中身の文は pr_test が TS 版と突き合わせる
	auto with_prs = slash_deps();
	with_prs.read_prs = [] { return std::string("## PR Queue\n- active 0 件"); };
	LAPILLI_CHECK_EQ(decide_slash(with_prs, envelope("prs")), std::string("## PR Queue\n- active 0 件"));
	LAPILLI_CHECK_EQ(decide_slash(with_prs, envelope("pr extra")), std::string("## PR Queue\n- active 0 件"));
	LAPILLI_CHECK_EQ(decide_slash(with_prs, envelope("", "/co-prs")), std::string("## PR Queue\n- active 0 件"));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("spawn claude")), std::string(kSlashUnknownCommand));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("end ab12cd34")), std::string(kSlashUnknownCommand));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("claude", "/co-spawn")), std::string(kSlashUnknownCommand));
	const auto unknown = decide_slash(slash_deps(), envelope("zap <!here> `x`"));
	LAPILLI_CHECK(contains(unknown, "未知のサブコマンド: `zap"));
	LAPILLI_CHECK(!contains(unknown, "<!here>") && !contains(unknown, "`x`"));
	LAPILLI_CHECK(contains(unknown, "/concordia stat"));
}

LAPILLI_TEST("slash: Bot のワークスペースの外・分からないとき・Hub のチャンネルの外は断り、読む前に止める") {
	int reads = 0;
	auto deps = slash_deps();
	deps.read_stat = [&reads] {
		++reads;
		return stat_inputs();
	};
	auto other_team = envelope("stat");
	other_team.team_id = "T0OTHER001";
	LAPILLI_CHECK_EQ(decide_slash(deps, other_team), std::string(kSlashOutsideTeam));
	auto unknown_team = slash_deps(std::nullopt);
	unknown_team.read_stat = deps.read_stat;
	LAPILLI_CHECK_EQ(decide_slash(unknown_team, envelope("stat")), std::string(kSlashOutsideTeam));
	auto other_channel = envelope("stat");
	other_channel.channel_id = "C0ELSE0001";
	LAPILLI_CHECK(contains(decide_slash(deps, other_channel), "このチャンネルではこの操作は利用できません"));
	LAPILLI_CHECK_EQ(reads, 0);
	auto failing = slash_deps();
	failing.read_stat = []() -> notify::StatInputs { throw std::runtime_error("db"); };
	LAPILLI_CHECK_EQ(decide_slash(failing, envelope("stat")), std::string(kSlashFailed));
	const auto payload = slash_payload("x");
	LAPILLI_CHECK(payload["response_type"] == "ephemeral" && payload["text"] == "x");
}

//---- 催促の写し ----

LAPILLI_TEST("催促の写し: Runtime は持ち主の付いたカードを出さず、本文の呼び出しを無効にして Hub へ送る") {
	std::vector<ClientRequest> seen;
	RuntimeOptions options;
	options.config.api_base = "http://127.0.0.1:12980/api";
	options.config.bot_token = "xoxb-secret";
	options.config.channel_id = kHub;
	options.config.loopback = true;
	std::vector<std::string> logs;
	options.log = [&logs](const std::string& m) { logs.push_back(m); };
	bool ok = true;
	options.fetch = [&](const ClientRequest& r) {
		seen.push_back(r);
		return json_response(200, ok ? R"({"ok":true})" : R"({"ok":false,"error":"not_in_channel"})");
	};
	Runtime runtime(std::move(options));
	const std::string text = "⏰ 管制カードの催促\n<!channel> を見て";
	LAPILLI_CHECK(!runtime.post_reminder(control_cards::ReminderInput{card("own", std::string("owner-1")), text, std::nullopt}));
	LAPILLI_CHECK(seen.empty());
	LAPILLI_CHECK(runtime.post_reminder(control_cards::ReminderInput{card(), text, std::nullopt}));
	const auto body = lapilli::json::parse(seen.at(0).body);
	LAPILLI_CHECK(body["channel"] == kHub);
	LAPILLI_CHECK_EQ(body["text"].get<std::string>(), std::string("⏰ 管制カードの催促\n@channel を見て"));
	ok = false;
	LAPILLI_CHECK(!runtime.post_reminder(control_cards::ReminderInput{card(), text, std::nullopt}));
	LAPILLI_CHECK(logs.size() == 1u && contains(logs[0], "not_in_channel") && !contains(logs[0], "xoxb") && !contains(logs[0], "見て"));
}

LAPILLI_TEST("催促の写し: Discord を点けているときは記録は Discord のまま、Slack は同じ予定に 1 回だけ") {
	int discord_calls = 0;
	std::vector<std::string> slacked;
	std::vector<std::string> pushed;
	web_push::ReminderFanout fanout;
	fanout.discord = [&](const control_cards::ReminderInput&) -> std::optional<std::string> {
		++discord_calls;
		return std::nullopt;
	};
	fanout.slack = [&](const control_cards::ReminderInput& input) {
		slacked.push_back(input.card.id);
		return true;
	};
	fanout.push = [&](const web_push::Notification& n) {
		pushed.push_back(n.card_id);
		return web_push::DeliveryReport{1, 1, 0, 0};
	};
	const auto deliver = web_push::make_reminder_delivery(std::move(fanout));
	auto c = card();
	const std::string text = "⏰ 催促\n本文";
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	LAPILLI_CHECK_EQ(discord_calls, 2);
	LAPILLI_CHECK_EQ(slacked.size(), std::size_t(1));
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t(1));
	c.remind_at = 2000;
	deliver(control_cards::ReminderInput{c, text, std::nullopt});
	LAPILLI_CHECK_EQ(slacked.size(), std::size_t(2));
}

LAPILLI_TEST("催促の写し: Discord が無ければ Slack が記録を決め (送れなければ送り直す)、Web Push は 1 回だけ") {
	bool slack_ok = false;
	int slack_calls = 0;
	std::vector<std::string> pushed;
	web_push::ReminderFanout fanout;
	fanout.slack = [&](const control_cards::ReminderInput& input) {
		++slack_calls;
		return slack_ok && !input.card.owner_user_id;
	};
	fanout.push = [&](const web_push::Notification& n) {
		pushed.push_back(n.card_id);
		return web_push::DeliveryReport{1, 1, 0, 0};
	};
	const auto deliver = web_push::make_reminder_delivery(std::move(fanout));
	const auto c = card();
	const std::string text = "⏰ 催促\n本文";
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	slack_ok = true;
	LAPILLI_CHECK(deliver(control_cards::ReminderInput{c, text, std::nullopt}) == std::optional<std::string>("slack"));
	LAPILLI_CHECK_EQ(slack_calls, 2);
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t(1));
	const auto owned = card("own", std::string("owner-1"));
	//持ち主のカードは Slack に渡さず、本人の購読 (Web Push) だけに出してその結果で記録する (計画の決定 55)
	LAPILLI_CHECK(deliver(control_cards::ReminderInput{owned, text, std::nullopt}) == std::optional<std::string>("web-push"));
	LAPILLI_CHECK_EQ(slack_calls, 2);
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t(2));
}

LAPILLI_TEST("催促の写し: run_reminders で Slack だけのときは送れた回だけ slack で記録する") {
	lapilli::sqlite::OpenOptions db_options;
	db_options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", db_options);
	control_cards::ensure_schema(db);
	control_cards::ControlCardRepository cards(std::move(db));
	control_cards::CardSourceItem item;
	item.source_kind = "test:slack";
	item.source_key = "k";
	item.summary = "見てほしい";
	item.raised_at = 0;
	const auto opened = cards.open("card-s", item, 0);
	bool ok = false;
	web_push::ReminderFanout fanout;
	fanout.slack = [&ok](const control_cards::ReminderInput&) { return ok; };
	const auto deliver = web_push::make_reminder_delivery(std::move(fanout));
	std::int64_t now = opened.remind_at.value_or(0) + 1;
	control_cards::ReminderPorts ports{cards, deliver, [&now] { return now; }, [](std::int64_t) { return false; }, [](const std::string&) {}};
	LAPILLI_CHECK(control_cards::run_reminders(ports).empty());
	LAPILLI_CHECK_EQ(cards.reminder_count("card-s"), std::size_t(0));
	ok = true;
	now += 60'000;
	LAPILLI_CHECK_EQ(control_cards::run_reminders(ports).size(), std::size_t(1));
	LAPILLI_CHECK_EQ(cards.reminder_count("card-s"), std::size_t(1));
}

//---- 偽の Socket Mode ----

namespace {

using Ws = websocket::stream<beast::tcp_stream>;

//1 本ずつ受ける偽の Socket Mode。接続ごとに behave(ws, 何本目か) を呼ぶ
struct FakeSocketMode {
	net::io_context ioc;
	tcp::acceptor acceptor{ioc, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0)};
	std::function<void(Ws&, int)> behave;
	std::thread thread;
	std::atomic<int> connections{0};
	std::atomic<bool> stopping{false};

	explicit FakeSocketMode(std::function<void(Ws&, int)> b) : behave(std::move(b)) {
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
	~FakeSocketMode() {
		stopping = true;
		beast::error_code ignored;
		net::io_context wake_ioc;
		tcp::socket wake(wake_ioc);
		wake.connect(acceptor.local_endpoint(), ignored);
		if (thread.joinable()) thread.join();
	}
	[[nodiscard]] std::string url() const { return "ws://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()) + "/link/?ticket=t-secret"; }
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

std::string slash_frame(const std::string& id, const std::string& text) {
	Json payload{{"command", "/concordia"}, {"text", text}, {"team_id", kTeam}, {"channel_id", kHub}, {"user_id", "U0USER0001"},
		{"response_url", "https://hooks.slack.com/commands/secret"}};
	return lapilli::json::stringify(Json{{"envelope_id", id}, {"type", "slash_commands"}, {"accepts_response_payload", true}, {"payload", payload}});
}

} // namespace

LAPILLI_TEST("偽の Socket Mode: hello → slash の envelope に ack で答え、disconnect で新しい URL をもらって繋ぎ直す") {
	std::mutex mutex;
	std::condition_variable cv;
	std::vector<Json> acks;
	FakeSocketMode fake([&](Ws& ws, int index) {
		write_text(ws, R"({"type":"hello","num_connections":1})");
		if (index == 1) {
			write_text(ws, R"({"envelope_id":"ev-1","type":"events_api","payload":{}})");
			write_text(ws, slash_frame("sl-1", "stat"));
			for (int i = 0; i < 2; ++i) {
				const auto ack = lapilli::json::parse(read_text(ws));
				std::lock_guard lock(mutex);
				acks.push_back(ack);
				cv.notify_all();
			}
			write_text(ws, R"({"type":"disconnect","reason":"refresh_requested"})");
			//相手が閉じるまで読む
			for (;;) read_text(ws);
		}
		write_text(ws, slash_frame("sl-2", "help"));
		const auto ack = lapilli::json::parse(read_text(ws));
		{
			std::lock_guard lock(mutex);
			acks.push_back(ack);
			cv.notify_all();
		}
		for (;;) read_text(ws);
	});

	std::vector<std::string> opened_with;
	std::vector<std::string> logs;
	RuntimeOptions options;
	options.config.api_base = "http://127.0.0.1:12980/api";
	options.config.bot_token = "xoxb-secret";
	options.config.app_token = "xapp-secret";
	options.config.channel_id = kHub;
	options.config.socket_mode = true;
	options.config.loopback = true;
	options.read_stat = [] { return stat_inputs(); };
	options.log = [&](const std::string& m) {
		std::lock_guard lock(mutex);
		logs.push_back(m);
	};
	options.socket.min_backoff = 50ms;
	options.socket.connect_timeout = 2000ms;
	options.fetch = [&](const ClientRequest& r) {
		std::lock_guard lock(mutex);
		opened_with.push_back(r.url);
		if (contains(r.url, "auth.test")) return json_response(200, lapilli::json::stringify(Json{{"ok", true}, {"team_id", kTeam}, {"user_id", "U0BOT00001"}}));
		return json_response(200, lapilli::json::stringify(Json{{"ok", true}, {"url", fake.url()}}));
	};
	Runtime runtime(std::move(options));
	runtime.start();
	{
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(cv.wait_for(lock, 5000ms, [&] { return acks.size() >= 3u; }));
	}
	runtime.stop();
	LAPILLI_CHECK(!runtime.connected());
	//止めた後にもう一度始められる (管理の口の restart、計画の決定 53)
	runtime.start();
	{
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(cv.wait_for(lock, 5000ms, [&] { return acks.size() >= 4u; }));
	}
	runtime.stop();
	std::lock_guard lock(mutex);
	LAPILLI_CHECK(acks.size() >= 3u);
	LAPILLI_CHECK_EQ(acks.at(0), (Json{{"envelope_id", "ev-1"}}));
	LAPILLI_CHECK(acks.at(1)["envelope_id"] == "sl-1");
	LAPILLI_CHECK(acks[1]["payload"]["response_type"] == "ephemeral");
	LAPILLI_CHECK(contains(acks[1]["payload"]["text"].get<std::string>(), "開いている管制カード: 3 件"));
	LAPILLI_CHECK(acks.at(2)["envelope_id"] == "sl-2");
	LAPILLI_CHECK(contains(acks[2]["payload"]["text"].get<std::string>(), "/concordia help"));
	LAPILLI_CHECK(fake.connections.load() >= 2);
	std::size_t opens = 0;
	for (const auto& url : opened_with) opens += contains(url, "apps.connections.open") ? 1 : 0;
	LAPILLI_CHECK(opens >= 2u);
	for (const auto& m : logs) {
		LAPILLI_CHECK(!contains(m, "secret"));
		LAPILLI_CHECK(!contains(m, "ticket"));
	}
}

LAPILLI_TEST("接続の 1 本: 送っている最中に閉じても、送り中の文を壊さず、残りは送らない") {
	std::mutex mutex;
	std::vector<std::string> received;
	{
		FakeSocketMode fake([&](Ws& ws, int) {
			for (;;) {
				auto text = read_text(ws);
				std::lock_guard lock(mutex);
				received.push_back(std::move(text));
			}
		});
		const auto port = std::to_string(fake.acceptor.local_endpoint().port());
		for (int round = 0; round < 20; ++round) {
			net::io_context ioc;
			boost::asio::ssl::context tls{boost::asio::ssl::context::tls_client};
			std::shared_ptr<notify::ws::Link> link;
			notify::ws::LinkEvents events;
			events.opened = [&link](bool ok, const std::string&) {
				if (!ok) return;
				link->send(std::string(500, 'a'));
				link->send("never");
				link->close();
			};
			events.text = [](std::string) {};
			events.closed = [](int) {};
			link = notify::ws::open_link(ioc, tls, {"127.0.0.1", port, "127.0.0.1:" + port, "/", false}, std::move(events), {}, 2000ms);
			ioc.run_for(5s);
		}
	}
	for (const auto& text : received) LAPILLI_CHECK_EQ(text, std::string(500, 'a'));
}

LAPILLI_TEST("偽の Socket Mode: link_disabled では繋ぎ直さない") {
	FakeSocketMode fake([&](Ws& ws, int) {
		write_text(ws, R"({"type":"hello"})");
		write_text(ws, R"({"type":"disconnect","reason":"link_disabled"})");
		for (;;) read_text(ws);
	});
	std::mutex mutex;
	std::condition_variable cv;
	std::vector<std::string> warnings;
	SlackSocketOptions options;
	options.open_url = [&fake](std::string*) { return std::optional<std::string>(fake.url()); };
	options.min_backoff = 50ms;
	options.warn = [&](const std::string& w) {
		std::lock_guard lock(mutex);
		warnings.push_back(w);
		cv.notify_all();
	};
	SlackSocket socket(options);
	socket.start();
	{
		std::unique_lock lock(mutex);
		LAPILLI_CHECK(cv.wait_for(lock, 5000ms, [&] {
			for (const auto& w : warnings)
				if (contains(w, "link_disabled")) return true;
			return false;
		}));
	}
	std::this_thread::sleep_for(300ms);
	socket.stop();
	LAPILLI_CHECK_EQ(fake.connections.load(), 1);
	LAPILLI_CHECK(!socket.connected());
}

LAPILLI_TEST("偽の Socket Mode: hello が来なければ繋ぎ直す") {
	FakeSocketMode fake([&](Ws& ws, int) {
		for (;;) read_text(ws);
	});
	SlackSocketOptions options;
	options.open_url = [&fake](std::string*) { return std::optional<std::string>(fake.url()); };
	options.min_backoff = 50ms;
	options.hello_timeout = 200ms;
	SlackSocket socket(options);
	socket.start();
	for (int i = 0; i < 100 && fake.connections.load() < 2; ++i) std::this_thread::sleep_for(20ms);
	socket.stop();
	LAPILLI_CHECK(fake.connections.load() >= 2);
}
