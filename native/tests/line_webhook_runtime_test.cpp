// Domain: line-webhook-relay
// LINE の webhook の hub: 紐付けの表・設定・起動・中継 (line_webhook_hub の続き)
#include "line_webhook_hub_kit.hpp"

using namespace concordia::test::line_hub_kit;
using namespace concordia;
using namespace concordia::line_webhook;
using lapilli::Json;
using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;

LAPILLI_TEST("talk links: 初めてつながったサービスがふだんの相手になり、変更・解除・消去を反映する (SQLite とメモリ)") {
	SqliteTalkLinkStore sqlite(memory_db());
	MemoryTalkLinkStore memory;
	for (TalkLinkStore* store : std::vector<TalkLinkStore*>{&sqlite, &memory}) {
		const std::string other = "C0000000000000000000000000000000b";
		store->link("ludiars", kGroup, "mf", 1);
		store->link("ludiars", kGroup, "mm", 2);
		store->link("ludiars", kGroup, "mf", 3);
		store->link("ludiars", other, "mf", 4);
		LAPILLI_CHECK(store->for_talk("ludiars", kGroup) == (std::vector<TalkLink>{{"mf", true}, {"mm", false}}));
		LAPILLI_CHECK(store->for_talk("other", kGroup).empty());
		const auto rows = store->list();
		const auto mm = std::find_if(rows.begin(), rows.end(), [](const TalkLinkRow& row) { return row.talk_id == kGroup && row.service == "mm"; });
		LAPILLI_CHECK(mm != rows.end() && mm->linked_at == 2);
		LAPILLI_CHECK(store->set_default(mm->id));
		LAPILLI_CHECK(store->for_talk("ludiars", kGroup) == (std::vector<TalkLink>{{"mf", false}, {"mm", true}}));
		LAPILLI_CHECK(store->for_talk("ludiars", other) == (std::vector<TalkLink>{{"mf", true}}));
		LAPILLI_CHECK(!store->set_default(9999));
		store->unlink("ludiars", kGroup, "mm");
		LAPILLI_CHECK(store->for_talk("ludiars", kGroup) == (std::vector<TalkLink>{{"mf", false}}));
		const auto other_row = store->list().back();
		LAPILLI_CHECK(store->remove(other_row.id));
		LAPILLI_CHECK(!store->remove(other_row.id));
		store->clear_talk("ludiars", kGroup);
		LAPILLI_CHECK(store->list().empty());
	}
}

LAPILLI_TEST("talk links: TS 版が作った表をそのまま使い、列が違えば断る") {
	auto db = memory_db();
	db.exec(R"(CREATE TABLE line_talk_links (
		id INTEGER PRIMARY KEY AUTOINCREMENT, channel TEXT NOT NULL, talk_id TEXT NOT NULL, service TEXT NOT NULL,
		is_default INTEGER NOT NULL DEFAULT 0 CHECK (is_default IN (0, 1)), linked_at INTEGER NOT NULL, UNIQUE(channel, talk_id, service));
		INSERT INTO line_talk_links (channel, talk_id, service, is_default, linked_at) VALUES ('ludiars', 'C1', 'mf', 1, 5);)");
	SqliteTalkLinkStore store(std::move(db));
	LAPILLI_CHECK(store.for_talk("ludiars", "C1") == (std::vector<TalkLink>{{"mf", true}}));
	auto broken = memory_db();
	broken.exec("CREATE TABLE line_talk_links (id INTEGER PRIMARY KEY, channel TEXT)");
	bool threw = false;
	try {
		SqliteTalkLinkStore bad(std::move(broken));
	} catch (const TalkLinksSchemaError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}

LAPILLI_TEST("settings: schema_meta に secret-box で暗号化して書き、TS 版が暗号化した値と平文の値を読む") {
	auto db = memory_db();
	db.exec("CREATE TABLE schema_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
	//node の aes-256-gcm で作った値 (tests/secret_box_test.cpp と同じ)
	db.exec("INSERT INTO schema_meta (key, value) VALUES ('line_webhook.service.mf.relay_token', "
		"'enc:v1:AQEBAQEBAQEBAQEB:i6wcwnvt6igwcobZQv/7PA==:zR/qSPRAUJW+yHL817w='), ('services.line_webhook_targets', '[]'), "
		"('line_webhook.service.mm.relay_token', 'enc:v1:AAAA:AAAA:AAAA')");
	SchemaMetaSettings settings(std::move(db), shared::SecretBox(std::string(32, '\x09')));
	LAPILLI_CHECK(read_relay_token(settings, "mf") == std::optional<std::string>("tok-秘密-123"));
	LAPILLI_CHECK(settings.get("services.line_webhook_targets") == std::optional<std::string>("[]"));
	//復号できない値は未設定
	LAPILLI_CHECK(!read_relay_token(settings, "mm").has_value());
	settings.set("line_webhook.channel.ludiars.channel_secret", "s-example");
	LAPILLI_CHECK(read_channel_secrets(settings, "ludiars").channel_secret == std::optional<std::string>("s-example"));
	settings.remove("line_webhook.channel.ludiars.channel_secret");
	LAPILLI_CHECK(!read_channel_secrets(settings, "ludiars").channel_secret.has_value());
}

LAPILLI_TEST("settings: 書いた値は暗号化されている (平文は表に残らない)") {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	const auto path = std::filesystem::temp_directory_path() / ("cc-line-" + lapilli::crypto::random_hex(6) + ".db");
	{
		SchemaMetaSettings settings(lapilli::sqlite::Database::open(path.string(), options), shared::SecretBox(std::string(32, '\x09')));
		settings.set("line_webhook.service.mf.relay_token", "t-example");
	}
	{
		auto db = lapilli::sqlite::Database::open(path.string(), options);
		auto stmt = db.prepare("SELECT value FROM schema_meta WHERE key = 'line_webhook.service.mf.relay_token'");
		const auto stored = stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); }).value_or("");
		LAPILLI_CHECK(stored.rfind("enc:v1:", 0) == 0);
		LAPILLI_CHECK(stored.find("t-example") == std::string::npos);
	}
	std::filesystem::remove(path);
}

// ---- 起動の形

LAPILLI_TEST("runtime: CONCORDIA_LINE_WEBHOOK=1 のときだけ立て、API の場所は https か 127.0.0.1 だけ") {
	std::map<std::string, std::string> env;
	const EnvLookup lookup = [&env](const char* name) -> std::optional<std::string> {
		const auto it = env.find(name);
		return it == env.end() ? std::nullopt : std::optional<std::string>(it->second);
	};
	LAPILLI_CHECK(!read_line_webhook_env(lookup).has_value());
	env["CONCORDIA_LINE_WEBHOOK"] = "0";
	LAPILLI_CHECK(!read_line_webhook_env(lookup).has_value());
	env["CONCORDIA_LINE_WEBHOOK"] = "1";
	LAPILLI_CHECK_EQ(read_line_webhook_env(lookup)->api_base, std::string("https://api.line.me"));
	env["CONCORDIA_LINE_API_BASE"] = "http://127.0.0.1:12985/";
	LAPILLI_CHECK_EQ(read_line_webhook_env(lookup)->api_base, std::string("http://127.0.0.1:12985"));
	env["CONCORDIA_LINE_API_BASE"] = "http://api.line.me";
	bool threw = false;
	try {
		read_line_webhook_env(lookup);
	} catch (const LineConfigError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	//DB と鍵が無ければ立てない
	env.erase("CONCORDIA_LINE_API_BASE");
	threw = false;
	try {
		create_runtime(lookup, [](const std::string&) {}, "/nonexistent/concordia.secret.key");
	} catch (const LineConfigError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	env["CONCORDIA_DB_PATH"] = ":memory:";
	threw = false;
	try {
		create_runtime(lookup, [](const std::string&) {}, "/nonexistent/concordia.secret.key");
	} catch (const LineConfigError&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
}

LAPILLI_TEST("runtime: /hooks/line/... は作業の列で受け口が答え、それ以外は次の口へ渡す") {
	auto settings = std::make_unique<MemorySettings>();
	settings->rows[std::string(kTargetsSettingKey)] = lapilli::json::stringify(Json::array({kAdminEntries[0]}));
	Runtime runtime(std::move(settings), std::make_unique<MemoryTalkLinkStore>(), LineWebhookEnv{}, [](const std::string&) {});
	LAPILLI_CHECK_EQ(runtime.targets().size(), std::size_t{1});
	lapilli::http::ServerOptions options;
	options.threads = 1;
	lapilli::http::Server server(options, runtime.wrap([](ServerRequest&&, lapilli::http::Responder responder) {
		responder.send(ServerResponse::text(418, "next"));
	}));
	const auto port = server.listen();
	server.start();
	const auto call = [port](const std::string& path) {
		lapilli::http::ClientRequest request;
		request.method = "POST";
		request.url = "http://127.0.0.1:" + std::to_string(port) + path;
		request.body = "{}";
		request.timeout = std::chrono::milliseconds(5000);
		return lapilli::http::try_fetch(request);
	};
	const auto unsigned_hook = call("/hooks/line/ludiars");
	//チャネルシークレット未設定 (受け口が答えた)
	LAPILLI_CHECK(unsigned_hook && unsigned_hook->status == 503);
	LAPILLI_CHECK(unsigned_hook && unsigned_hook->header("cache-control") == std::optional<std::string>("no-store"));
	const auto unknown = call("/hooks/line/unknown");
	LAPILLI_CHECK(unknown && unknown->status == 404);
	const auto other = call("/hooks/other");
	LAPILLI_CHECK(other && other->status == 418);
	server.stop();
	server.wait();
	runtime.stop();
}

// ---- 転送の HTTP

LAPILLI_TEST("relay: 指定した Host を送り、応答本文を読む。期限を過ぎたら timeout") {
	std::promise<void> release;
	std::shared_future<void> released = release.get_future().share();
	lapilli::http::ServerOptions options;
	options.threads = 2;
	lapilli::http::Server upstream(options, [released](ServerRequest&& request, lapilli::http::Responder responder) {
		if (request.path == "/slow") {
			std::thread([released, responder] {
				released.wait_for(std::chrono::seconds(3));
				responder.send(ServerResponse::text(200, "late"));
			}).detach();
			return;
		}
		responder.send(ServerResponse::text(200, request.header("host").value_or("")));
	});
	const auto port = upstream.listen();
	upstream.start();
	const std::string base = "http://127.0.0.1:" + std::to_string(port);
	RelayInput input;
	input.url = base + "/hook";
	input.headers = {{"host", "mf-hook.example.test"}};
	input.body = "{}";
	const auto outcome = relay_http(input);
	LAPILLI_CHECK(outcome.responded);
	LAPILLI_CHECK_EQ(outcome.status, 200);
	LAPILLI_CHECK_EQ(outcome.body, std::string("mf-hook.example.test"));
	RelayInput slow;
	slow.url = base + "/slow";
	slow.body = "{}";
	slow.timeout = std::chrono::milliseconds(200);
	const auto timed_out = relay_http(slow);
	LAPILLI_CHECK(!timed_out.responded);
	LAPILLI_CHECK_EQ(timed_out.reason, std::string("timeout"));
	RelayInput refused;
	refused.url = "http://127.0.0.1:1/hook";
	refused.body = "{}";
	const auto unreachable = relay_http(refused);
	LAPILLI_CHECK(!unreachable.responded);
	release.set_value();
	upstream.stop();
	upstream.wait();
}
