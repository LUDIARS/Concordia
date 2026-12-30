// Domain: service-deployed-notify
// P9 の 2 段め (計画の決定 60): 子会社への知らせの送り分けとサービスの稼働の口が TS 版 (native/parity/tools/org_notices.mjs) と同じか。
// 守り・無い子会社・子会社ごとの稼働の表は C++ 版のテストで見る。
#include "deploy/subsidiary_targets.hpp"
#include "deploy/runtime.hpp"
#include "http/service_status_routes.hpp"
#include "notify/status_channel.hpp"
#include "service_status/mesh.hpp"
#include "service_status/selection.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>

#include <algorithm>

using namespace concordia;
using namespace concordia::test;

namespace {

lapilli::http::ClientResponse reply(int status, const std::string& body = "{}") {
	lapilli::http::ClientResponse response;
	response.status = status;
	response.body = body;
	return response;
}

struct Fixture {
	Json data = load_fixture("org_notices.json");
	TempDb files;
	shared::SecretBox secret = box();
	std::unique_ptr<org::Store> store;
	std::unique_ptr<projects::ProjectCodesRepository> codes;
	std::unique_ptr<notify::DiscordConfigRepository> config;

	Fixture() {
		auto db = files.open();
		org::ensure_schema(db);
		projects::ensure_project_codes_schema(db);
		for (const auto& sql : data.at("seed")) db.exec(sql.get<std::string>());
		//期待値の "enc:<平文>" を本物の暗号文に読み替える
		std::vector<std::pair<std::string, std::string>> tokens;
		{
			auto stmt = db.prepare("SELECT id, bot_token_enc FROM subsidiaries WHERE bot_token_enc LIKE 'enc:%'");
			while (stmt.step()) tokens.emplace_back(stmt.column_text(0), stmt.column_text(1).substr(4));
		}
		for (const auto& [id, plain] : tokens) {
			auto stmt = db.prepare("UPDATE subsidiaries SET bot_token_enc = ? WHERE id = ?");
			stmt.bind_all(secret.encrypt(plain), id);
			stmt.run();
		}
		store = std::make_unique<org::Store>(std::move(db));
		codes = std::make_unique<projects::ProjectCodesRepository>(files.open());
		auto config_db = files.open();
		notify::ensure_discord_config_schema(config_db);
		config = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
	}
	std::string plain_token(const std::optional<std::string>& stored) const {
		return stored && shared::is_encrypted(*stored) ? "enc:" + secret.decrypt(*stored).value() : stored.value_or("");
	}
};

} // namespace

LAPILLI_TEST("プロジェクトごとの宛先・子会社の Bot と本社の Bot の使い分け・失敗の残し方は TS 版と同じ") {
	Fixture f;
	auto ledger_db = f.files.open();
	deploy::ensure_deploy_ledger_schema(ledger_db);
	deploy::DeployLedgers ledgers(std::move(ledger_db), [] { return std::int64_t{1}; });
	Json sent = Json::array();
	const auto rest_for = [&sent](const std::string& token) {
		return notify::DiscordRest({std::string(notify::kDiscordApiBase), token}, [&sent, token](const lapilli::http::ClientRequest& request) {
			sent.push_back(Json{{"url", request.url}, {"auth", "Bot " + token}, {"content", lapilli::json::parse(request.body).at("content")}});
			LAPILLI_CHECK(lapilli::json::parse(request.body).at("allowed_mentions").at("parse").empty());
			return reply(request.url.find("/500000000000000000/") == std::string::npos ? 200 : 403);
		});
	};
	const auto hq_rest = rest_for("hq");
	const std::vector<deploy::NotifyTarget> hq = {{"cc-channel", ""}, {"discord", "discord"}};
	const deploy::SubsidiaryCandidates candidates = [&f](bool include_intake) { return deploy::subsidiary_candidates(*f.store, include_intake); };
	for (const auto& expected : f.data.at("notices")) {
		deploy::DeployRuntimeOptions options;
		options.discord_config = f.config.get();
		options.ledgers = &ledgers;
		options.box = &f.secret;
		options.rest = expected.at("hq_token").is_null() ? nullptr : &hq_rest;
		options.rest_for_token = rest_for;
		const deploy::DeployNoticeRuntime runtime(std::move(options));
		auto ports = runtime.deploy_ports();
		//本社のチャンネルと名前付き webhook は deploy_notices のテストで見るので、ここでは送り先だけ記録する
		ports.cc_channel = [&sent](const std::string& content) { sent.push_back(Json{{"cc", content}}); };
		ports.discord = [&sent](const std::string& name, const std::string&) { sent.push_back(Json{{"webhook", name}}); };
		ports.slack = ports.discord;

		const auto row = f.codes->find_by_code(expected.at("code").get<std::string>()).value();
		const auto targets = expected.at("kind") == "deploy"
			? deploy::deploy_targets(row.project, row.deploy_notify, row.deploy_notification, row.revisor_workflow, hq, candidates)
			: deploy::release_targets(deploy::ReleaseProject{row.project, row.release_notification, row.revisor_workflow}, {hq.front()}, candidates);
		Json actual = Json::array();
		for (const auto& target : targets) {
			auto item = deploy::target_json(target);
			if (target.kind == "subsidiary-channel") item["botTokenEnc"] = target.bot_token_enc ? Json(f.plain_token(target.bot_token_enc)) : Json(nullptr);
			actual.push_back(std::move(item));
		}
		const auto what = expected.at("kind").get<std::string>() + " " + row.code + " hq=" + expected.at("hq_token").dump();
		LAPILLI_CHECK(same(actual, expected.at("targets"), what));
		sent = Json::array();
		const auto outcome = deploy::deliver_notice(targets, "本文 <!channel>", ports);
		LAPILLI_CHECK(same(deploy::delivery_results_json(outcome.delivered), expected.at("delivered"), what + " delivered"));
		LAPILLI_CHECK(same(deploy::delivery_results_json(outcome.failed), expected.at("failed"), what + " failed"));
		Json expected_sent = Json::array();
		for (const auto& s : expected.at("sent")) {
			if (s.contains("cc")) expected_sent.push_back(s);
			else if (s.at("auth").is_null()) expected_sent.push_back(Json{{"webhook", s.at("url").get<std::string>().substr(std::string("https://hooks.example/").size())}});
			else expected_sent.push_back(Json{{"url", s.at("url")}, {"auth", s.at("auth")}, {"content", s.at("body").at("content")}});
		}
		LAPILLI_CHECK(same(sent, expected_sent, what + " sent"));
	}
}

namespace {

struct StatusStage : Fixture {
	bool down = false;
	http::ServiceStatusRouteDeps deps;
	web_sso::AdminActor actor = web_sso::AdminActor::Allowed;
	std::string remote = "127.0.0.1";
	StatusStage() {
		deps.org_mode = deps.write_enabled = true;
		deps.store = store.get();
		deps.config = notify::discord_status_store(*config);
		deps.now = [] { return 1798070400000.0; };
		deps.read = [this] {
			if (down) throw std::runtime_error("down");
			return service_status::parse_mesh(data.at("mesh"));
		};
	}
	std::optional<lapilli::http::ServerResponse> call(const std::string& method, const std::string& target, const std::string& body = {}) {
		lapilli::http::ServerRequest request;
		const auto full = "/v1/service-status" + target;
		const auto mark = full.find('?');
		request.method = method;
		request.target = full;
		request.path = full.substr(0, mark);
		if (mark != std::string::npos) request.query = full.substr(mark + 1);
		request.body = body;
		request.remote_address = remote;
		http::RequestContext context;
		context.admin_actor = actor;
		return http::handle_service_status(deps, request, context);
	}
};

} // namespace

LAPILLI_TEST("サービスの稼働の口は TS 版と同じ (全体・選び・候補・見せる分・観測が読めないとき)") {
	StatusStage f;
	for (const auto& step : f.data.at("steps")) {
		f.down = step.at("down").get<bool>();
		const auto what = step.at("method").get<std::string>() + " " + step.at("target").get<std::string>() + (step.contains("body") ? " " + step.at("body").dump() : "");
		const auto response = f.call(step.at("method").get<std::string>(), step.at("target").get<std::string>(), step.contains("body") ? step.at("body").dump() : "");
		LAPILLI_CHECK(response.has_value());
		if (!response) continue;
		LAPILLI_CHECK(same(Json{{"status", response->status}, {"response", lapilli::json::parse(response->body)}},
			Json{{"status", step.at("status")}, {"response", step.at("response")}}, what));
	}
	for (const auto& row : f.data.at("stored")) {
		LAPILLI_CHECK(f.config->get(row.at("key").get<std::string>()) == row.at("value").get<std::string>());
	}
}

LAPILLI_TEST("稼働の口の守り: ソロは 404、無い子会社は 404、書くのは旗と管理者だけ") {
	StatusStage f;
	const std::string selection = R"({"sites":[],"services":[]})";
	LAPILLI_CHECK(f.call("GET", "/subsidiaries/nope/settings")->status == 404);
	LAPILLI_CHECK(f.call("PUT", "/subsidiaries/nope/settings", selection)->status == 404);
	LAPILLI_CHECK(!f.call("GET", "/subsidiaries/s-bot/other"));
	f.deps.write_enabled = false;
	LAPILLI_CHECK(f.call("PUT", "/subsidiaries/s-bot/settings", selection)->status == 503);
	LAPILLI_CHECK(f.call("GET", "/subsidiaries/s-bot/settings")->status == 200);
	f.deps.write_enabled = true;
	f.actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK(f.call("PUT", "/subsidiaries/s-bot/settings", selection)->status == 401);
	f.remote = "203.0.113.9";
	LAPILLI_CHECK(f.call("GET", "")->status == 403);
	f.deps.org_mode = false;
	LAPILLI_CHECK(f.call("GET", "")->status == 404);
}

LAPILLI_TEST("壊れた選びは何も見せない") {
	Fixture f;
	const auto store = service_status::subsidiary_store(notify::discord_status_store(*f.config), "s-bot");
	for (const char* raw : {"", "{", "null", R"({"sites":["self"]})", R"({"sites":["self"],"services":[1]})"}) {
		f.config->set("sub:s-bot::service_status_selection", raw);
		const auto selection = service_status::read_selection(store);
		LAPILLI_CHECK(selection.sites.empty() && selection.services.empty());
	}
}

LAPILLI_TEST("子会社の稼働の表: 選んだ分だけを、その子会社のトークンとチャンネルと台帳で出し、1 つの失敗で残りを止めない") {
	StatusStage f;
	std::vector<std::pair<std::string, std::string>> posts;	//(token + チャンネル, 本文)
	std::vector<std::string> warnings;
	notify::SubsidiaryStatusChannels channels({
		[] { return std::vector<notify::SubsidiaryStatusTarget>{{"s-bad", "bad"}, {"s-bare", "bare"}, {"s-bot", "bot"}}; },
		[&posts](const std::string& token) {
			return notify::DiscordRest({std::string(notify::kDiscordApiBase), token}, [&posts, token](const lapilli::http::ClientRequest& request) {
				if (token == "bad") return reply(403);
				const auto channel = request.url.substr(request.url.find("/channels/") + 10, 18);
				posts.emplace_back(token + " " + channel, lapilli::json::parse(request.body).at("content").get<std::string>());
				return reply(200, R"({"id":"777777777777777777"})");
			});
		},
		notify::discord_status_store(*f.config), f.deps.read, [] { return std::string(24, 'a'); }, f.deps.now,
		[&warnings](const std::string& message) { warnings.push_back(message); }});
	f.config->set("sub:s-bad::service_status_channel_id", "555555555555555555");
	f.config->set("sub:s-bot::service_status_channel_id", "111111111111111111");
	service_status::write_selection(service_status::subsidiary_store(f.deps.config, "s-bot"), {{"self"}, {"self/cc"}});
	channels.refresh();
	LAPILLI_CHECK_EQ(posts.size(), std::size_t{1});	//s-bare はチャンネルが無いので出さない
	LAPILLI_CHECK(posts.at(0).first == "bot 111111111111111111");
	LAPILLI_CHECK(posts.at(0).second.find("Concordia") != std::string::npos && posts.at(0).second.find("Branch") == std::string::npos);
	LAPILLI_CHECK_EQ(warnings.size(), std::size_t{1});
	const auto scope = lapilli::json::parse(f.config->get("sub:s-bot::service_status_effective_scope").value());
	LAPILLI_CHECK(scope.at("selection") == Json({{"sites", {"self"}}, {"services", {"self/cc"}}}));
	LAPILLI_CHECK(!f.config->get("service_status_ledger"));	//本社の台帳には触らない
	f.down = true;
	channels.refresh();
	const auto ledger = lapilli::json::parse(f.config->get("sub:s-bot::service_status_ledger").value());
	LAPILLI_CHECK(lapilli::json::parse(ledger.at("scope").get<std::string>()).at("unavailable") == true);
	LAPILLI_CHECK(lapilli::json::parse(f.config->get("sub:s-bot::service_status_effective_scope").value()) == scope);
}
