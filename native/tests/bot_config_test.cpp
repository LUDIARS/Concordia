// Domain: configuration
// P8 の接続の設定 (計画の決定 53): Discord・Slack・GitHub の状態と書く行を TS 版の答え (native/parity/tools/bot_config.mjs) と突き合わせ、
// 接続の開始・停止と口 (守り・旗・秘密を返さないこと) を C++ 版のテストで見る。
#include "app/bot_switch.hpp"
#include "http/bot_admin_routes.hpp"
#include "http/integration_admin_routes.hpp"
#include "notify/discord_rest.hpp"
#include "settings/bot_config.hpp"
#include "settings/github_config.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

const Json& fixture() {
	static const Json loaded = load_fixture("bot_config.json");
	return loaded;
}

MapOps ops_of(const Json& rows) {
	MapOps ops;
	for (const auto& [key, value] : rows.items()) ops.rows[key] = value.get<std::string>();
	return ops;
}

struct Call {
	http::BotAdminDeps bots;
	http::IntegrationAdminDeps integrations;
	bool admin = true;

	std::optional<lapilli::http::ServerResponse> operator()(const std::string& method, const std::string& target, const std::string& body = {}) const {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.target = target;
		const auto split = target.find('?');
		request.path = target.substr(0, split);
		if (split != std::string::npos) request.query = target.substr(split + 1);
		request.body = body;
		request.remote_address = "127.0.0.1";
		http::RequestContext context;
		context.admin_actor = admin ? web_sso::AdminActor::Allowed : web_sso::AdminActor::Missing;
		if (auto response = http::handle_bot_admin(bots, request, context)) return response;
		return http::handle_integration_admin(integrations, request, context);
	}
	Json json(const std::string& method, const std::string& target, const std::string& body = {}) const {
		return lapilli::json::parse((*this)(method, target, body)->body);
	}
};

} // namespace

LAPILLI_TEST("Discord と Slack の状態は TS 版と同じ (DB が先、無ければ env)") {
	for (const char* platform : {"discord", "slack"}) {
		const bool slack = std::string(platform) == "slack";
		for (const auto& entry : fixture().at(std::string(platform) + "_status")) {
			const auto ops = ops_of(entry.at("rows"));
			const auto env = env_of(entry.at("env"));
			LAPILLI_CHECK(same(slack ? settings::slack_status(ops, env) : settings::discord_status(ops, env), entry.at("status"), platform + entry.dump()));
		}
		for (const auto& entry : fixture().at(std::string(platform) + "_patch")) {
			auto ops = ops_of(entry.at("rows"));
			if (slack) settings::apply_slack_patch(entry.at("body"), ops);
			else settings::apply_discord_patch(entry.at("body"), ops);
			LAPILLI_CHECK(same(Json(ops.rows), entry.at("written"), platform + entry.at("body").dump()));
		}
	}
}

LAPILLI_TEST("Slack の対応表と常時招待は TS 版と同じ値を書き、同じ理由で断る") {
	for (const auto& entry : fixture().at("member_map")) {
		auto ops = ops_of(Json{{"member_map_enc", "old"}});
		std::string error;
		try {
			settings::set_slack_member_map(entry.at("entries"), ops);
			LAPILLI_CHECK(same(settings::slack_member_map(ops), entry.at("value"), "member map"));
		} catch (const settings::InvalidMember& invalid) {
			error = invalid.what();
		}
		LAPILLI_CHECK_EQ(error, entry.value("error", std::string()));
		LAPILLI_CHECK(same(Json(ops.rows), entry.at("written"), "member map rows " + entry.dump()));
	}
	for (const auto& entry : fixture().at("always_invite")) {
		auto ops = ops_of(Json{{"always_invite_enc", "old"}});
		std::string error;
		try {
			settings::set_slack_always_invite(entry.at("user_ids").get<std::vector<std::string>>(), ops);
			LAPILLI_CHECK(same(Json(settings::slack_always_invite(ops)), entry.at("value"), "always invite"));
		} catch (const settings::InvalidMember& invalid) {
			error = invalid.what();
		}
		LAPILLI_CHECK_EQ(error, entry.value("error", std::string()));
		LAPILLI_CHECK(same(Json(ops.rows), entry.at("written"), "always invite rows " + entry.dump()));
	}
	for (const auto& entry : fixture().at("stored")) {
		const auto ops = ops_of(entry.at("rows"));
		LAPILLI_CHECK(same(settings::slack_member_map(ops), entry.at("member_map"), "stored map " + entry.dump()));
		LAPILLI_CHECK(same(Json(settings::slack_always_invite(ops)), entry.at("always_invite"), "stored invite " + entry.dump()));
	}
}

LAPILLI_TEST("GitHub の設定は TS 版と同じ (既定・env・壊れた一覧・リポジトリ別の secret)") {
	for (const auto& entry : fixture().at("github")) {
		const auto ops = ops_of(entry.at("meta"));
		const auto env = env_of(entry.at("env"));
		const settings::GithubConfig config(ops, env);
		const Json view{{"label", config.label()}, {"trusted_actors", config.trusted_actors()}, {"base_branch", config.base_branch()}, {"fix_call_name", config.fix_call_name()},
			{"poll_interval_min", static_cast<std::int64_t>(config.poll_interval_min() + 0.5)}};
		for (const auto& [key, value] : view.items()) LAPILLI_CHECK(same(value, entry.at(key), key + " " + entry.dump()));
	}
	MapOps ops;
	settings::set_github_webhook_secret(ops, std::nullopt, " shared-secret ");
	settings::set_github_webhook_secret(ops, "https://github.com/LUDIARS/Concordia.git", "repo-secret");
	settings::set_github_webhook_secret(ops, "LUDIARS/Actio", "other-secret");
	settings::clear_github_webhook_secret(ops, "ludiars/actio");
	const auto& expected = fixture().at("github_secrets");
	LAPILLI_CHECK(same(Json(ops.rows), expected.at("written"), "github secrets"));
	const config::MapEnv env;
	const settings::GithubConfig config(ops, env);
	for (const auto& entry : expected.at("has")) LAPILLI_CHECK_EQ(config.has_repo_webhook_secret(entry[0].get<std::string>()), entry[1].get<bool>());
}

LAPILLI_TEST("起動の Discord の値は画面で保存した物を先に見て、画面で切れば繋がない") {
	const auto env = config::MapEnv({{"CONCORDIA_DISCORD_ENABLED", "1"}, {"CONCORDIA_DISCORD_TOKEN", "env-token"}, {"CONCORDIA_DISCORD_CONTROL_CHANNEL_ID", "123456789012345678"}});
	const auto read = [&env](const Json& rows) {
		const auto ops = ops_of(rows);
		return notify::read_discord_notify_env([&](const char* name) { return settings::discord_env_with_db(ops, env, name); });
	};
	LAPILLI_CHECK_EQ(read(Json::object())->rest.token, std::string("env-token"));
	LAPILLI_CHECK_EQ(read(Json{{"conn_token_enc", "db-token"}, {"conn_enabled", "1"}})->rest.token, std::string("db-token"));
	LAPILLI_CHECK(!read(Json{{"conn_enabled", "0"}}).has_value());
	//DB で有効でも、env の旗が無ければ点けない
	const auto ops = ops_of(Json{{"conn_enabled", "1"}, {"conn_token_enc", "t"}});
	const config::MapEnv none;
	LAPILLI_CHECK(!notify::read_discord_notify_env([&](const char* name) { return settings::discord_env_with_db(ops, none, name); }).has_value());
}

LAPILLI_TEST("接続の開始と停止は重ねず、止めると接続を閉じる") {
	int opened = 0;
	int closed = 0;
	bool fail = false;
	app::BotSwitch bot([&]() -> app::BotSwitch::Connection {
		if (fail) throw std::runtime_error("no route");
		++opened;
		return {&opened, [&closed](void*) { ++closed; }};
	});
	LAPILLI_CHECK_EQ(bot.status().at("last_status").get<std::string>(), std::string("not_started"));
	LAPILLI_CHECK_EQ(bot.stop().status, std::string("already_stopped"));
	LAPILLI_CHECK_EQ(bot.start().status, std::string("started"));
	LAPILLI_CHECK_EQ(bot.start().status, std::string("already_running"));
	LAPILLI_CHECK_EQ(bot.restart().ok, true);
	LAPILLI_CHECK_EQ(opened, 2);
	LAPILLI_CHECK_EQ(closed, 1);
	LAPILLI_CHECK(bot.status().at("running").get<bool>());
	LAPILLI_CHECK_EQ(bot.stop().status, std::string("stopped"));
	LAPILLI_CHECK_EQ(closed, 2);
	fail = true;
	const auto failed = bot.start();
	LAPILLI_CHECK(!failed.ok);
	LAPILLI_CHECK_EQ(bot.status().at("last_error").get<std::string>(), std::string("no route"));
	app::BotSwitch off;
	LAPILLI_CHECK_EQ(off.start().status, std::string("disabled"));
	LAPILLI_CHECK(!off.status().at("embedded_enabled").get<bool>());
}

LAPILLI_TEST("接続の設定の口: 守り・旗・秘密を返さないこと") {
	const TempDb temp;
	settings::ConfigTables tables(temp.open(), box());
	const config::MapEnv env;
	app::BotSwitch discord;
	app::BotSwitch slack;
	Call call;
	call.bots.tables = call.integrations.tables = &tables;
	call.bots.env = call.integrations.env = &env;
	call.bots.discord = &discord;
	call.bots.slack = &slack;
	call.integrations.open_db = [&temp]() -> std::optional<lapilli::sqlite::Database> { return temp.open(); };
	LAPILLI_CHECK(!call("GET", "/v1/admin/settings").has_value());
	LAPILLI_CHECK_EQ(call("GET", "/v1/admin/discord/unknown")->status, 404);
	LAPILLI_CHECK_EQ(call("DELETE", "/v1/admin/discord/config")->status, 404);
	call.admin = false;
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/slack/config", "{}")->status, 401);
	LAPILLI_CHECK_EQ(call("POST", "/v1/admin/discord/stop")->status, 401);
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/github/webhook-secret", "{}")->status, 401);
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/revisor/config", "{}")->status, 401);
	call.admin = true;
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/slack/config", "{}").at("error").get<std::string>(), std::string("admin_settings_disabled"));
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/github/webhook-secret").at("error").get<std::string>(), std::string("admin_settings_disabled"));
	call.bots.writable = call.integrations.writable = true;

	const auto saved = call("PUT", "/v1/admin/slack/config", R"({"bot_token":"xoxb-super-secret","channel_id":"C9"})");
	LAPILLI_CHECK_EQ(saved->status, 200);
	LAPILLI_CHECK(saved->body.find("super-secret") == std::string::npos);
	const auto status = lapilli::json::parse(saved->body);
	LAPILLI_CHECK(status.at("status").at("bot_token_set").get<bool>());
	LAPILLI_CHECK_EQ(status.at("restart").at("status").get<std::string>(), std::string("process_restart_required"));
	LAPILLI_CHECK(shared::is_encrypted(*temp.raw("slack_config", "bot_token_enc")));
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/discord/config", R"({"token":1})")->status, 400);
	LAPILLI_CHECK_EQ(call.json("POST", "/v1/admin/discord/start").at("status").get<std::string>(), std::string("disabled"));

	const auto bad = call("PUT", "/v1/admin/slack/member-map", R"({"entries":[{"discord_user_id":"1","slack_user_id":"U123"}]})");
	LAPILLI_CHECK_EQ(bad->status, 400);
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/slack/always-invite", R"({"user_ids":["U123"]})").dump(), std::string(R"({"user_ids":["U123"]})"));

	//webhook secret: 作ったときだけ 1 度返す
	const auto made = call.json("PUT", "/v1/admin/github/webhook-secret");
	LAPILLI_CHECK_EQ(made.at("secret").get<std::string>().size(), std::size_t{32});
	LAPILLI_CHECK(call.json("PUT", "/v1/admin/github/webhook-secret", R"({"secret":"given-secret-value","repo":"LUDIARS/Concordia"})").at("secret").is_null());
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/github/webhook-secret", R"({"repo":"not a repo"})").at("error").get<std::string>(), std::string("invalid_repo"));
	//壊れた本文では鍵を作り直さない
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/github/webhook-secret", R"({"secret":"given-)")->status, 400);
	const auto github = call("GET", "/v1/admin/github");
	LAPILLI_CHECK(lapilli::json::parse(github->body).at("webhook_secret_set").get<bool>());
	LAPILLI_CHECK(github->body.find(made.at("secret").get<std::string>()) == std::string::npos);
	LAPILLI_CHECK_EQ(call("DELETE", "/v1/admin/github/webhook-secret")->status, 200);
	LAPILLI_CHECK(!call.json("GET", "/v1/admin/github").at("webhook_secret_set").get<bool>());
	LAPILLI_CHECK(temp.raw("github_config", "webhook_secret_enc:ludiars/concordia").has_value());
	LAPILLI_CHECK_EQ(call("DELETE", "/v1/admin/github/webhook-secret?repo=LUDIARS%2FConcordia")->status, 200);
	LAPILLI_CHECK(!temp.raw("github_config", "webhook_secret_enc:ludiars/concordia").has_value());

	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/revisor/config", R"({"workflow_token":"a\u0001b"})")->status, 400);
	const auto revisor = call("PUT", "/v1/admin/revisor/config", R"({"workflow_token":" secret-token-1 "})");
	LAPILLI_CHECK_EQ(revisor->status, 200);
	LAPILLI_CHECK(revisor->body.find("secret-token-1") == std::string::npos);
	LAPILLI_CHECK_EQ(*tables.snapshot().get(SettingStore::Revisor, "workflow_token_enc"), std::string("secret-token-1"));
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/revisor/config", R"({"workflow_token":null})")->status, 200);
	LAPILLI_CHECK(!tables.snapshot().get(SettingStore::Revisor, "workflow_token_enc").has_value());
}
