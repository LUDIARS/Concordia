// Domain: chat-platforms
// Slack (計画の決定 35、P6e)。TS 版 src/slack/render.test.ts (sanitizeSlackMentions・truncateForSlack)、slash.test.ts
// (parseSlashCommand・subFromCoCommand・help)、config.test.ts (DB が env より優先・暗号化した値・平文の値) の場合を写し、
// Web API の送り方、Socket Mode の判断、slash の答え、催促の写し、それに手元に立てた偽の Socket Mode (Beast の WebSocket) との往復を試す。
#include "slack_kit.hpp"

using namespace concordia::test::slack_kit;
using namespace concordia;
using namespace concordia::slack;
using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using namespace std::chrono_literals;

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
