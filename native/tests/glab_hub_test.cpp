// GLab-UnityHub のうち Concordia 本体が受け持つ分 (計画の決定 67): GitHub の受け口・掃除・個人データ・コマンドの登録。
#include "app/glab_hub.hpp"
#include "settings/github_config.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/test/check.hpp>

#include <fstream>

using namespace concordia;
using lapilli::json::Json;
using test::TempDb;

namespace {

const std::string kGuild = "100000000000000001";
const std::string kAlice = "200000000000000001";
const std::string kRepo = "LUDIARS/CookieClicker";

struct Bench {
	TempDb directory;
	config::MapEnv env;
	std::vector<std::string> warnings;
	settings::ConfigTables tables{directory.open(), test::box()};
	std::function<void(const std::string&)> warn = [this](const std::string& line) { warnings.push_back(line); };

	explicit Bench(const Json& section = Json{{"guildId", kGuild}, {"specRepos", Json::array({Json{{"repo", kRepo}, {"project", "CookieClicker"}, {"praeformaProjectId", "p1"}}})}}) {
		std::ofstream(directory.dir + "/concordia.config.json") << lapilli::json::stringify(Json{{"glabUnityHub", section}});
	}
	app::GlabHub hub(bool enabled = true) { return app::GlabHub(env, directory.dir, enabled, warn); }
	std::string file() const { return directory.dir + "/glab-unity-hub.sqlite"; }
	std::int64_t count(const std::string& table) const {
		auto db = lapilli::sqlite::Database::open(file());
		auto statement = db.prepare("SELECT COUNT(*) FROM " + table);
		return *statement.first([](const lapilli::sqlite::Statement& row) { return row.column_int64(0); });
	}
};

lapilli::http::ServerRequest hook(const std::string& secret, const std::string& event, const std::string& body) {
	lapilli::http::ServerRequest request;
	request.method = "POST";
	request.path = "/v1/github/webhook";
	request.body = body;
	request.headers = {{"x-github-event", event}, {"x-github-delivery", "d1"}, {"x-hub-signature-256", "sha256=" + lapilli::crypto::hmac_sha256_hex(secret, body)}};
	return request;
}

std::string pull_request(const std::string& repo) {
	return lapilli::json::stringify(Json{{"action", "opened"}, {"repository", Json{{"full_name", repo}}},
		{"pull_request", Json{{"number", 3}, {"title", "t"}, {"html_url", "https://github.com/" + repo + "/pull/3"}, {"draft", false}, {"head", Json{{"sha", std::string(40, 'a')}}}}}});
}

} // namespace

LAPILLI_TEST("GitHub の受け口: リポジトリの secret で通った pull_request だけを仕事にする") {
	Bench bench;
	const auto hub = bench.hub();
	const auto deps = hub.webhook(&bench.tables, &bench.env);
	const auto answer = [&](const lapilli::http::ServerRequest& request) {
		const auto response = http::handle_github_webhook(deps, request);
		return std::pair(response->status, lapilli::json::parse(response->body));
	};
	const auto body = pull_request(kRepo);
	LAPILLI_CHECK(answer(hook("x", "pull_request", body)) == std::pair(503, Json{{"error", "webhook_secret_unset"}}));

	const auto set_secret = [&](const std::optional<std::string>& repo, const std::string& secret) {
		bench.tables.transaction([&](settings::ConfigOps& ops) { settings::set_github_webhook_secret(ops, repo, secret); });
	};
	set_secret(std::nullopt, "common");
	LAPILLI_CHECK(answer(hook("wrong", "pull_request", body)).first == 401);
	//共通の secret で通っても仕事は積まない
	LAPILLI_CHECK(answer(hook("common", "pull_request", body)).first == 200);
	LAPILLI_CHECK(bench.count("glab_unity_spec_jobs") == 0);

	set_secret(kRepo, "own");
	LAPILLI_CHECK(answer(hook("common", "pull_request", body)).first == 401);	//専用があれば共通では通らない
	LAPILLI_CHECK(answer(hook("own", "pull_request", body)) == std::pair(200, Json{{"ok", true}, {"ignored", "not_issue_event"}}));
	LAPILLI_CHECK(answer(hook("own", "pull_request", body)).first == 200);	//再送
	LAPILLI_CHECK(bench.count("glab_unity_spec_jobs") == 1);
	set_secret("LUDIARS/Other", "other");
	LAPILLI_CHECK(answer(hook("other", "pull_request", pull_request("LUDIARS/Other"))).first == 200);
	LAPILLI_CHECK(bench.count("glab_unity_spec_jobs") == 1);	//対象でないリポジトリ

	LAPILLI_CHECK(answer(hook("common", "ping", "{}")) == std::pair(200, Json{{"ok", true}, {"pong", true}}));
	LAPILLI_CHECK(answer(hook("common", "issues", "{}")).second.at("ignored") == "issue_workflow_unavailable");
	LAPILLI_CHECK(answer(hook("common", "pull_request", "{")) == std::pair(400, Json{{"error", "invalid_json"}}));
	auto anonymous = hook("common", "pull_request", "{}");
	anonymous.headers.erase(anonymous.headers.begin() + 1);
	LAPILLI_CHECK(answer(anonymous) == std::pair(400, Json{{"error", "missing_delivery_id"}}));
	auto unsigned_request = hook("common", "ping", "{}");
	unsigned_request.headers.pop_back();
	LAPILLI_CHECK(answer(unsigned_request).first == 401);
	auto get = hook("common", "ping", "");
	get.method = "GET";
	LAPILLI_CHECK(answer(get).first == 405);
	LAPILLI_CHECK(!http::handle_github_webhook(bench.hub(false).webhook(&bench.tables, &bench.env), hook("own", "ping", "{}")));	//切なら受け口が無い
}

LAPILLI_TEST("掃除と個人データ: 保管庫が無ければ作らず、あれば期限切れとその人の行を消す") {
	Bench bench;
	const auto off = bench.hub(false);
	LAPILLI_CHECK(!off.sweep_store().open());
	LAPILLI_CHECK(off.person_store().export_rows(kAlice).is_null() && off.person_store().erase(kAlice).is_null());
	LAPILLI_CHECK(!std::filesystem::exists(bench.file()));

	const auto hub = bench.hub();
	notify::InteractionContext context;
	context.user_id = kAlice;
	context.guild_id = kGuild;
	context.options = Json::array({Json{{"name", "issue"}, {"type", 1}, {"options", Json::array()}}});
	hub.command().run(context);
	LAPILLI_CHECK(bench.count("glab_unity_tokens") == 1);
	LAPILLI_CHECK(off.person_store().export_rows(kAlice).at("glab_unity_tokens").size() == 1);

	//200 日後の掃除: 期限の切れたトークンと、180 日を過ぎた監査が消える
	auto main_db = bench.directory.open();
	retention::ensure_schema_meta(main_db);
	retention::ensure_privacy_erasure_log_schema(main_db);
	retention::RetentionRunDeps deps{&main_db, retention::resolve_retention_policy([](std::string_view) { return std::nullopt; }), [] { return shared::now_ms() + 250LL * 86400 * 1000; },
		{}, bench.warn, {off.sweep_store(), {"broken", []() -> std::optional<retention::SideStoreSweep> { throw std::runtime_error("cannot open"); }}}};
	const auto result = retention::run_retention_once(deps);
	LAPILLI_CHECK(result.errors.size() == 1 && result.errors.front().first == "broken-open");
	LAPILLI_CHECK(result.rows.at("glab-tokens").changed == 1);
	LAPILLI_CHECK(bench.count("glab_unity_tokens") == 0 && bench.count("glab_unity_audit") == 0);
	LAPILLI_CHECK(!retention::read_last_retention_success(main_db));	//開けない保管庫があれば成功にしない

	hub.command().run(context);
	LAPILLI_CHECK(off.person_store().erase(kAlice).at("glab_unity_tokens") == 1);
	LAPILLI_CHECK(bench.count("glab_unity_tokens") == 0);
}

LAPILLI_TEST("設定が足りなければ、点けたときは止まり、切のときは知らせて失敗として扱う") {
	Bench no_guild(Json::object());
	LAPILLI_CHECK_THROWS(no_guild.hub());
	Bench broken(Json{{"guildId", 5}});
	LAPILLI_CHECK_THROWS(broken.hub());
	const auto off = broken.hub(false);
	LAPILLI_CHECK(broken.warnings.size() == 1);
	LAPILLI_CHECK_THROWS(off.sweep_store().open());
}

LAPILLI_TEST("別のサーバーのコマンドは 1 件ずつ足し、ほかのコマンドを消さない") {
	Bench bench;
	std::vector<std::string> calls;
	const notify::DiscordRest rest(notify::DiscordRestConfig{"https://discord.test", "bot"},
		[&](const lapilli::http::ClientRequest& request) {
			calls.push_back(request.method + " " + request.url);
			lapilli::http::ClientResponse response;
			response.status = 201;
			response.body = "{}";
			return response;
		},
		[](std::chrono::milliseconds) {});
	const notify::InteractionRouter router({bench.hub().command()}, kGuild, rest, bench.warn);
	LAPILLI_CHECK(router.add_commands("900000000000000001"));
	LAPILLI_CHECK(calls == std::vector<std::string>{"POST https://discord.test/applications/900000000000000001/guilds/" + kGuild + "/commands"});
	LAPILLI_CHECK(!router.add_commands("../x"));
}
