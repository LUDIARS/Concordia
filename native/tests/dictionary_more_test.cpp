// Domain: org-dictionary
// 組織の辞書の続き (計画の決定 71): 差し込みの文・手引き・ユースケースの口に同じ手順を流して、応答と表の形が
// TS 版 (native/parity/tools/dictionary-more.mjs) と同じかを見る。C++ 版だけの所 (守り・旗・鍵の形・種まきをしないこと) も見る。
#include "app/sharing_runtime.hpp"
#include "dictionary/builtin.hpp"
#include "dictionary/inject_editor.hpp"
#include "dictionary/rules.hpp"
#include "dictionary/secret_scan.hpp"
#include "http/not_ported_routes.hpp"
#include "http/sharing_routes.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <cstdio>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Fixture {
	std::int64_t now = 1'800'000'000'000;
	int issued = 0;
	TempDb files;
	std::unique_ptr<org::Store> store;
	http::SharingRouteDeps deps;
	web_sso::AdminActor actor = web_sso::AdminActor::Allowed;
	std::string remote = "127.0.0.1";

	Fixture() {
		auto registry = files.open();
		org::ensure_schema(registry);
		dictionary::ensure_rules_schema(registry);
		store = app::open_sharing_store(files.open());
		deps.org_mode = true;
		deps.write_enabled = true;
		deps.store = store.get();
		deps.base_url = "http://127.0.0.1:11111";
		deps.clock = {[this] { return now; }, [this] {
			char text[37];
			std::snprintf(text, sizeof text, "00000000-0000-4000-8000-%012d", ++issued);
			return std::string(text);
		}};
	}

	std::optional<lapilli::http::ServerResponse> call(const std::string& method, const std::string& target, const std::string& body = {}) {
		lapilli::http::ServerRequest request;
		const auto mark = target.find('?');
		request.method = method;
		request.target = target;
		request.path = target.substr(0, mark);
		if (mark != std::string::npos) request.query = target.substr(mark + 1);
		request.body = body;
		request.remote_address = remote;
		http::RequestContext context;
		context.admin_actor = actor;
		if (auto answer = http::handle_sharing(deps, request, context)) return answer;
		return http::handle_not_ported(request);
	}
	Json json(const std::string& method, const std::string& target, const Json& body = nullptr) {
		return lapilli::json::parse(call(method, target, body.is_null() ? std::string() : lapilli::json::stringify(body)).value().body);
	}
	std::pair<int, std::string> error(const std::string& method, const std::string& target, const std::string& body = {}) {
		const auto response = call(method, target, body).value();
		return {response.status, lapilli::json::parse(response.body).value("error", std::string())};
	}
};

//長い本文は、期待値と同じく長さとハッシュだけにする
Json shortened(const Json& value) {
	if (value.is_string()) {
		const auto& text = value.get_ref<const std::string&>();
		const auto length = lapilli::text::js_length(text);
		if (length > 400) return Json{{"sha256", lapilli::crypto::sha256_hex(text)}, {"length", length}};
	}
	if (value.is_array()) {
		Json out = Json::array();
		for (const auto& item : value) out.push_back(shortened(item));
		return out;
	}
	if (!value.is_object()) return value;
	Json out = Json::object();
	for (const auto& [key, item] : value.items()) out[key] = shortened(item);
	return out;
}

//C++ 版はファイルを書かないので、参照ファイルの版に操作の番号が付かない
void drop_file_operation(Json& value) {
	if (!value.is_structured()) return;
	for (auto& item : value) drop_file_operation(item);
	if (!value.is_object() || !value.contains("change_kind")) return;
	if (value.at("target_id").get<std::string>().starts_with("rules.")) value["operation_id"] = nullptr;
}

std::string body_of(const Json& step) {
	if (!step.contains("body")) return {};
	auto body = step.at("body");
	if (body.is_object() && body.contains("content") && body.at("content").is_object()) {
		std::string content;
		for (int i = 0; i < body.at("content").at("times").get<int>(); ++i) content += body.at("content").at("repeat").get<std::string>();
		body["content"] = content;
	}
	return lapilli::json::stringify(body);
}

} // namespace

LAPILLI_TEST("差し込みの文・手引き・ユースケースの口の応答は TS 版と同じ") {
	const auto data = load_fixture("dictionary-more.json");
	Fixture f;
	auto db = f.files.open();
	for (const auto& sql : data.at("seed")) db.exec(sql.get<std::string>());
	for (const auto& row : data.at("manual_seed")) {
		auto insert = db.prepare("INSERT INTO inject_manuals(kind, content, updated_at) VALUES (?, ?, ?)");
		insert.bind_all(row.at("kind").get<std::string>(), row.at("content").get<std::string>(), row.at("updated_at").get<std::int64_t>());
		insert.run();
	}
	for (const auto& step : data.at("steps")) {
		if (step.contains("sql")) {
			db.exec(step.at("sql").get<std::string>());
			continue;
		}
		f.now = step.at("at").get<std::int64_t>();
		const auto method = step.at("method").get<std::string>();
		const auto target = step.at("target").get<std::string>();
		const auto response = f.call(method, target, body_of(step)).value();
		auto expected = step.at("response");
		drop_file_operation(expected);
		LAPILLI_CHECK_EQ(response.status, step.at("status").get<int>());
		LAPILLI_CHECK(same(shortened(lapilli::json::parse(response.body)), expected, method + " " + target));
	}
}

LAPILLI_TEST("初めから持つ文は TS 版と同じで、印の検査も同じ") {
	const auto data = load_fixture("dictionary-more.json");
	for (const auto& group : {"definitions", "files", "manuals"}) {
		for (const auto& entry : data.at("builtin").at(group)) {
			const auto id = entry.contains("id") ? entry.at("id").get<std::string>() : "delegation.manual." + entry.at("key").get<std::string>();
			const auto* definition = dictionary::find_inject_definition(id);
			LAPILLI_CHECK(definition != nullptr);
			LAPILLI_CHECK(same(shortened(Json(definition->content)), entry.contains("content") ? entry.at("content") : entry.at("default_content"), id));
		}
	}
	LAPILLI_CHECK(same(shortened(dictionary::use_case_formats()), data.at("builtin").at("formats"), "formats"));
	for (const auto& entry : data.at("checks")) {
		const auto errors = dictionary::check_builder_placeholders(*dictionary::find_inject_definition(entry.at("id").get<std::string>()), entry.at("content").get<std::string>());
		LAPILLI_CHECK(same(Json{{"unknown", errors.unknown}, {"missing", errors.missing}}, Json{{"unknown", entry.at("unknown")}, {"missing", entry.at("missing")}},
			entry.at("content").get<std::string>()));
	}
}

LAPILLI_TEST("差し込みとユースケースの表の形は TS 版の移行の後と同じ") {
	const auto data = load_fixture("dictionary-more.json");
	Fixture f;
	auto db = f.files.open();
	for (const auto& [table, columns] : data.at("tables").items()) {
		auto statement = db.prepare("SELECT name, type, \"notnull\", dflt_value, pk FROM pragma_table_info('" + table + "')");
		Json actual = Json::object();
		statement.for_each([&](const lapilli::sqlite::Statement& row) {
			actual[row.column_text(0)] = Json{{"name", row.column_text(0)}, {"type", row.column_text(1)}, {"notnull", row.column_int64(2)},
				{"dflt_value", row.column_is_null(3) ? Json(nullptr) : Json(row.column_text(3))}, {"pk", row.column_int64(4)}};
		});
		Json expected = Json::object();
		for (const auto& column : columns) expected[column.at("name").get<std::string>()] = column;
		LAPILLI_CHECK(same(actual, expected, table));
	}
}

LAPILLI_TEST("表に行が無くても手引きは既定の文で見え、編集は前の文も版に残す") {
	Fixture f;
	const auto manuals = f.json("GET", "/v1/admin/inject-manuals").at("manuals");
	LAPILLI_CHECK_EQ(manuals.size(), 5u);
	LAPILLI_CHECK(manuals.at(1).at("kind") == Json("実装"));
	LAPILLI_CHECK(manuals.at(1).at("updated_at") == Json(0));
	const auto put = [&](const char* content) { f.json("PUT", "/v1/admin/inject-manuals/%E5%AE%9F%E8%A3%85", Json{{"content", content}}); };
	put("一度目");
	put("二度目");
	put("二度目");
	const auto versions = f.json("GET", "/v1/admin/inject-sources/delegation.manual.implementation/history").at("versions");
	LAPILLI_CHECK_EQ(versions.size(), 3u);	//既定の文・一度目・二度目
	LAPILLI_CHECK(versions.at(2).at("change_kind") == Json("baseline"));
}

LAPILLI_TEST("書く旗が切でも読め、読んでも版は増えない") {
	Fixture f;
	f.deps.write_enabled = false;
	const std::string source = "/v1/admin/inject-sources/session.work_policy";
	LAPILLI_CHECK_EQ(f.json("GET", source + "/history").at("versions").size(), 0u);
	LAPILLI_CHECK_EQ(f.call("GET", source).value().status, 200);
	LAPILLI_CHECK_EQ(f.error("PUT", source, "{}"), std::pair(503, std::string("org_write_disabled")));
	LAPILLI_CHECK_EQ(f.error("POST", "/v1/use-cases", "{}"), std::pair(503, std::string("org_write_disabled")));
	f.deps.write_enabled = true;
	f.actor = web_sso::AdminActor::Missing;
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/use-cases").value().status, 200);
	for (const char* target : {"/v1/admin/inject-sources/session.work_policy", "/v1/admin/inject-manuals/x"}) LAPILLI_CHECK(f.call("PUT", target, "{}").value().status >= 401);
	LAPILLI_CHECK(f.call("POST", "/v1/use-cases", "{}").value().status >= 401);
	f.remote = "203.0.113.5";
	LAPILLI_CHECK_EQ(f.call("GET", source).value().status, 403);
	f.deps.org_mode = false;
	LAPILLI_CHECK_EQ(f.call("GET", source).value().status, 404);
	f.deps.org_mode = true;
	f.remote = "127.0.0.1";
	f.deps.store = nullptr;
	LAPILLI_CHECK_EQ(f.error("GET", source), std::pair(503, std::string("dictionary_unavailable")));
}

LAPILLI_TEST("明らかな鍵の形だけを見つける") {
	//本物に見える値はその場で組み立てる (リポジトリに鍵の形を残さない)
	const std::string value = "a1B2c3D4e5F6g7H8i9J0k1L2m3";
	const auto found = [](const std::string& text) { return dictionary::find_secret(std::string_view(text)).has_value(); };
	for (const auto& text : {"sk-" + value, "x\nghp_" + value, "github_pat_" + value, "xoxb-" + value, "AKIA" + std::string("ABCD1234EFGH5678"), "AIza" + value + "abcdEF12",
			 "-----BEGIN RSA " + std::string("PRIVATE KEY-----"), "eyJhbGciOiJIUzI1" + std::string(".eyJzdWIiOiIx.") + value, "https://hooks.slack.com/services/" + value,
			 "https://discord.com/api/webhooks/1234567890/" + value, "API_KEY=" + value, "\"client_secret\": \"" + value + "\"", "Authorization: Bearer " + value}) {
		LAPILLI_CHECK(found(text));
	}
	for (const std::string text : {"token: 入れ直す", "API_KEY=${API_KEY}", "password=<your password here 123456>", "Authorization: Bearer <token>", "sk-xxxxxxxxxxxxxxxxxxxxxxxx",
			 "task-a1B2c3D4e5F6g7H8i9J0k1", "secret: https://example.com/a1b2c3d4e5f6g7h8", "token=process.env.CONCORDIA_TOKEN_NAME", "ghp_ で始まる鍵は書かない", "AKIA で始まる"}) {
		LAPILLI_CHECK(!found(text));
	}
	for (const auto& definition : dictionary::inject_definitions()) LAPILLI_CHECK(!found(definition.content));
	const auto line = dictionary::find_secret(std::string_view("一\n二\nsk-" + value));
	LAPILLI_CHECK(line && line->line == 3);
	//JSON は鍵の名前と値の組でも見る
	LAPILLI_CHECK(dictionary::find_secret(Json{{"env", Json{{"ACCESS_TOKEN", value}}}}).has_value());
	LAPILLI_CHECK(!dictionary::find_secret(Json{{"env", Json{{"ACCESS_TOKEN", "${ACCESS_TOKEN}"}}}}).has_value());
}

LAPILLI_TEST("鍵の形のある文は保存しない") {
	Fixture f;
	const std::string value = "a1B2c3D4e5F6g7H8i9J0k1L2m3";
	const auto source = f.json("GET", "/v1/admin/inject-sources/session.workflow.normal").at("source");
	const auto body = lapilli::json::stringify(Json{{"content", "手順\nsk-" + value}, {"expected_revision", source.at("revision")}});
	const auto refused = f.call("PUT", "/v1/admin/inject-sources/session.workflow.normal", body).value();
	LAPILLI_CHECK_EQ(refused.status, 400);
	LAPILLI_CHECK(refused.body.find("secret_in_content") != std::string::npos);
	LAPILLI_CHECK(refused.body.find(value) == std::string::npos);
	LAPILLI_CHECK(f.json("GET", "/v1/admin/inject-sources/session.workflow.normal").at("source").at("revision") == source.at("revision"));
	const auto use_case = lapilli::json::stringify(Json{{"name", "x"}, {"slug", "x"}, {"format", "qa"}, {"pre_data", "API_KEY=" + value}});
	LAPILLI_CHECK_EQ(f.error("POST", "/v1/use-cases", use_case), std::pair(400, std::string("secret_in_content")));
}
