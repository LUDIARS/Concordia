// P8 の設定 (計画の決定 52): 登録簿の全項目・値の解決・更新の検査・運転の設定を TS 版の答え (native/parity/tools/settings.mjs) と突き合わせ、
// 表への書き込み (暗号化・トランザクション) と口 (守り・旗・まとめて断ること) を C++ 版のテストで見る。
#include "admin/admin_settings.hpp"
#include "http/admin_settings_routes.hpp"
#include "settings/apply.hpp"
#include "settings/registry.hpp"
#include "settings/resolve.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

#include <stdlib.h>

using namespace concordia;
using lapilli::json::Json;
using settings::SettingStore;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/settings.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

//鍵の順を問わずに比べる
bool same(const Json& actual, const Json& expected, const std::string& what) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

struct MapReader final : settings::ConfigReader {
	std::map<std::pair<SettingStore, std::string>, std::string> rows;
	[[nodiscard]] std::optional<std::string> get(SettingStore store, const std::string& key) const override {
		const auto it = rows.find({store, key});
		if (it == rows.end()) return std::nullopt;
		return it->second;
	}
};

struct MapOps final : settings::ConfigOps {
	std::map<std::string, std::string> rows;
	[[nodiscard]] std::optional<std::string> get(SettingStore, const std::string& key) const override {
		const auto it = rows.find(key);
		if (it == rows.end()) return std::nullopt;
		return it->second;
	}
	void set(SettingStore, const std::string& key, const std::string& value) override { rows[key] = value; }
	void remove(SettingStore, const std::string& key) override { rows.erase(key); }
};

SettingStore store_from(const std::string& name) {
	for (const auto store : settings::kSettingStores) {
		if (settings::store_name(store) == name) return store;
	}
	throw std::runtime_error("unknown store " + name);
}

config::MapEnv env_of(const Json& values) {
	config::MapEnv env;
	for (const auto& [name, value] : values.items()) env.set(name, value.get<std::string>());
	return env;
}

struct TempDb {
	std::string dir;
	TempDb() {
		char pattern[] = "/tmp/concordia-p8-settings-XXXXXX";
		dir = mkdtemp(pattern);
	}
	~TempDb() { std::filesystem::remove_all(dir); }
	[[nodiscard]] lapilli::sqlite::Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return lapilli::sqlite::Database::open(dir + "/cc.db", options);
	}
	[[nodiscard]] std::optional<std::string> raw(const std::string& table, const std::string& key) const {
		auto db = open();
		auto stmt = db.prepare("SELECT value FROM " + table + " WHERE key = ?");
		stmt.bind_all(key);
		return stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_text(0); });
	}
};

shared::SecretBox box() { return shared::SecretBox(lapilli::crypto::sha256_raw("test-key")); }

struct Call {
	http::AdminSettingsDeps deps;
	bool admin = true;
	bool public_side = false;
	std::string remote = "127.0.0.1";

	std::optional<lapilli::http::ServerResponse> operator()(const std::string& method, const std::string& path, const std::string& body = {}) const {
		lapilli::http::ServerRequest request;
		request.method = method;
		request.path = path;
		request.target = path;
		request.body = body;
		request.remote_address = remote;
		http::RequestContext context;
		context.public_side = public_side;
		context.admin_actor = admin ? web_sso::AdminActor::Allowed : web_sso::AdminActor::Missing;
		return http::handle_admin_settings(deps, request, context);
	}
	Json json(const std::string& method, const std::string& path, const std::string& body = {}) const {
		return lapilli::json::parse((*this)(method, path, body)->body);
	}
};

} // namespace

LAPILLI_TEST("登録簿の全項目と、env・DB・壊れた値からの解決が TS 版と同じ") {
	for (const auto& scenario : fixture().at("resolve")) {
		const auto name = scenario.at("name").get<std::string>();
		const auto env = env_of(scenario.at("env"));
		MapReader reader;
		for (const auto& row : scenario.at("rows")) reader.rows[{store_from(row[0].get<std::string>()), row[1].get<std::string>()}] = row[2].get<std::string>();
		if (scenario.contains("sections")) {
			LAPILLI_CHECK(same(settings::settings_by_section(reader, env), scenario.at("sections"), name));
			continue;
		}
		LAPILLI_CHECK_EQ(scenario.at("values").size(), settings::setting_definitions().size());
		for (const auto& [key, expected] : scenario.at("values").items()) {
			const auto resolved = settings::resolve_setting(*settings::find_setting(key), reader, env);
			Json view = Json::object();
			for (const char* field : {"value", "storedValue", "set", "source"}) {
				if (resolved.contains(field)) view[field] = resolved.at(field);
			}
			LAPILLI_CHECK(same(view, expected, name + " " + key));
		}
	}
}

LAPILLI_TEST("更新の検査は TS 版と同じ値を通し、同じ理由で断る") {
	const auto& prepare = fixture().at("prepare");
	for (const auto& entry : prepare.at("cases")) {
		const auto key = entry.at("key").get<std::string>();
		std::vector<Json> values(prepare.at("values").begin(), prepare.at("values").end());
		values.insert(values.end(), entry.at("extra").begin(), entry.at("extra").end());
		for (std::size_t i = 0; i < values.size(); ++i) {
			const auto result = settings::prepare_update(key, values[i]);
			Json view;
			if (const auto* update = std::get_if<settings::PreparedUpdate>(&result)) {
				view = Json::array({std::string(settings::store_name(update->store)), update->db_key, update->stored ? Json(*update->stored) : Json(nullptr), update->secret});
			} else {
				view = std::get<settings::UpdateRejection>(result).json();
			}
			LAPILLI_CHECK(same(view, entry.at("results")[i], key + " <- " + values[i].dump()));
		}
	}
}

LAPILLI_TEST("矛盾した定義は弾く") {
	using namespace std::string_view_literals;
	settings::SettingDefinition ok{.key = "k"sv, .kind = settings::SettingKind::String, .env_name = "E"sv};
	settings::validate_definitions({ok});
	auto twice = ok;
	LAPILLI_CHECK_THROWS(settings::validate_definitions({ok, twice}));
	auto unsettable = ok;
	unsettable.env_name.reset();
	LAPILLI_CHECK_THROWS(settings::validate_definitions({unsettable}));
	auto editable = ok;
	editable.editable = true;
	LAPILLI_CHECK_THROWS(settings::validate_definitions({editable}));
	auto no_choices = ok;
	no_choices.kind = settings::SettingKind::Enum;
	LAPILLI_CHECK_THROWS(settings::validate_definitions({no_choices}));
	auto json = ok;
	json.kind = settings::SettingKind::Json;
	LAPILLI_CHECK_THROWS(settings::validate_definitions({json}));
}

LAPILLI_TEST("運転の設定のまとめは TS 版と同じ") {
	for (const auto& scenario : fixture().at("state")) {
		const auto env = env_of(scenario.at("env"));
		MapReader reader;
		for (const auto& [key, value] : scenario.at("rows").items()) reader.rows[{SettingStore::Meta, key}] = value.get<std::string>();
		LAPILLI_CHECK(same(admin::AdminSettings(reader, env).snapshot(), scenario.at("snapshot"), scenario.at("name").get<std::string>()));
	}
}

LAPILLI_TEST("運転の設定は TS 版と同じ行を書く") {
	MapOps ops;
	admin::set_chat_muted(ops, false);
	admin::set_rules_enabled(ops, true);
	admin::set_cc_workflow_enabled(ops, true);
	admin::set_revisor_auto_submit_enabled(ops, false);
	admin::set_workspace_roots(ops, {" /a ", "/A/", "/b"});
	admin::set_github_org(ops, " org ");
	admin::set_strong_impl_models(ops, {" m1 ", "", "m2"});
	admin::set_mention_user_id(ops, " 55 ");
	admin::set_workflow_enabled(ops, "inbox", false);
	admin::set_watchdog_enabled(ops, false);
	admin::set_watchdog_number(ops, "idle_sec", 12.7);
	admin::set_watchdog_number(ops, "max_nudges", 2);
	admin::set_watchdog_number(ops, "unstarted_sec", 1000000);
	LAPILLI_CHECK(same(Json(ops.rows), fixture().at("written"), "written rows"));
	for (const auto& entry : fixture().at("write_errors")) {
		std::string message;
		try {
			admin::set_watchdog_number(ops, "idle_sec", entry.at("value").get<double>());
		} catch (const admin::InvalidSetting& error) {
			message = error.what();
		}
		LAPILLI_CHECK_EQ(message, entry.at("message").get<std::string>());
	}
}

LAPILLI_TEST("表には暗号化して書き、途中で失敗したら何も残さない") {
	const TempDb temp;
	settings::ConfigTables tables(temp.open(), box());
	tables.transaction([](settings::ConfigOps& ops) {
		ops.set(SettingStore::Meta, "admin.github_org", "LUDIARS");
		ops.set(SettingStore::Discord, "conn_token_enc", "token-1");
		LAPILLI_CHECK_EQ(*ops.get(SettingStore::Discord, "conn_token_enc"), std::string("token-1"));
	});
	LAPILLI_CHECK(shared::is_encrypted(*temp.raw("schema_meta", "admin.github_org")));
	LAPILLI_CHECK(shared::is_encrypted(*temp.raw("discord_config", "conn_token_enc")));
	LAPILLI_CHECK_THROWS(tables.transaction([](settings::ConfigOps& ops) {
		ops.set(SettingStore::Meta, "admin.github_org", "other");
		throw std::runtime_error("stop");
	}));
	LAPILLI_CHECK_EQ(*tables.snapshot().get(SettingStore::Meta, "admin.github_org"), std::string("LUDIARS"));
	//平文で残った値は読めるが、読んでも書き換えない
	temp.open().exec("INSERT INTO slack_config (key, value) VALUES ('channel_id', 'C1')");
	LAPILLI_CHECK_EQ(*tables.snapshot().get(SettingStore::Slack, "channel_id"), std::string("C1"));
	LAPILLI_CHECK_EQ(*temp.raw("slack_config", "channel_id"), std::string("C1"));
	//鍵が違えば読めない (黙って未設定にしない)。鍵が無ければ書けない
	settings::ConfigTables other(temp.open(), shared::SecretBox(lapilli::crypto::sha256_raw("other-key")));
	const auto wrong = other.snapshot();
	LAPILLI_CHECK_THROWS((void)wrong.get(SettingStore::Meta, "admin.github_org"));
	settings::ConfigTables locked(temp.open(), std::nullopt);
	LAPILLI_CHECK_THROWS(locked.transaction([](settings::ConfigOps& ops) { ops.set(SettingStore::Meta, "k", "v"); }));
}

LAPILLI_TEST("設定の口: 守り・旗・まとめて断ること・書いた値がすぐ読めること") {
	const TempDb temp;
	settings::ConfigTables tables(temp.open(), box());
	const auto env = config::MapEnv({{"CONCORDIA_WORKSPACE_ROOT", "/w"}});
	Call call;
	//DB が無い
	LAPILLI_CHECK_EQ(call("GET", "/v1/admin/settings")->status, 503);
	call.deps.tables = &tables;
	call.deps.env = &env;
	//読むのは管理者か公開側でない loopback、書くのは管理トークン
	LAPILLI_CHECK_EQ(call("GET", "/v1/admin/settings")->status, 200);
	call.public_side = true;
	LAPILLI_CHECK_EQ(call("GET", "/v1/admin/settings")->status, 403);
	call.public_side = false;
	call.admin = false;
	const std::string body = R"({"updates":{"workspace.github_org":"Org"}})";
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/settings", body)->status, 401);
	call.admin = true;
	//旗が切なら書かない
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/settings", body).at("error").get<std::string>(), std::string("admin_settings_disabled"));
	call.deps.writable = true;
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/settings", "{}").at("detail").at("fieldErrors").at("updates")[0].get<std::string>(), std::string("Required"));
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/settings", R"({"updates":{}})").at("detail").at("fieldErrors").at("updates")[0].get<std::string>(),
		std::string("updates must not be empty"));
	//1 件でも駄目なら全部書かない
	const auto rejected = call.json("PUT", "/v1/admin/settings", R"({"updates":{"runtime.chat_muted":false,"no.such":1}})");
	LAPILLI_CHECK_EQ(rejected.at("rejected").size(), std::size_t{1});
	LAPILLI_CHECK(call.json("GET", "/v1/admin/chat-mute").at("muted").get<bool>());
	const auto saved = call.json("PUT", "/v1/admin/settings", R"({"updates":{"runtime.chat_muted":false}})");
	LAPILLI_CHECK(saved.at("ok").get<bool>());
	LAPILLI_CHECK(!call.json("GET", "/v1/admin/chat-mute").at("muted").get<bool>());
	//秘密の値はどこにも返さない
	const auto secret = call("PUT", "/v1/admin/settings", R"({"updates":{"discord.token":"super-secret-value"}})");
	LAPILLI_CHECK_EQ(secret->status, 200);
	LAPILLI_CHECK(secret->body.find("super-secret-value") == std::string::npos);
	LAPILLI_CHECK_EQ(*tables.snapshot().get(SettingStore::Discord, "conn_token_enc"), std::string("super-secret-value"));
	//個別の口
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/workspace-roots", R"({"workspace_roots":["/a",1]})")->status, 400);
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/workspace-roots", R"({"workspace_roots":["/a","/b"]})").dump(), std::string(R"({"workspace_roots":["/a","/b"]})"));
	LAPILLI_CHECK_EQ(call.json("GET", "/v1/admin/workspace-root").dump(), std::string(R"({"workspace_root":"/a"})"));
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/workspace-roots", R"({"workspace_roots":[]})").dump(), std::string(R"({"workspace_roots":["/w"]})"));
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/mention-user-id", R"({"user_id":" 9 "})").dump(), std::string(R"({"user_id":"9"})"));
	LAPILLI_CHECK_EQ(call.json("PUT", "/v1/admin/workflows/github", R"({"enabled":true})").dump(), std::string(R"({"workflow":"github","enabled":true,"source":"db"})"));
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/workflows/nope", R"({"enabled":true})")->status, 404);
	//見張りの設定は途中で断ったら前の分も戻す (TS 版は前の分を残した)
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/delegation-watchdog", R"({"enabled":false,"idle_sec":0})")->status, 400);
	LAPILLI_CHECK(call.json("GET", "/v1/admin/delegation-watchdog").at("enabled").get<bool>());
	//定時ジョブは C++ 版に無い
	LAPILLI_CHECK_EQ(call.json("GET", "/v1/admin/cron-jobs").dump(), std::string(R"({"jobs":[]})"));
	LAPILLI_CHECK_EQ(call("PUT", "/v1/admin/cron-jobs/morning", R"({"call_name":null})")->status, 404);
	//ほかの管理の口は受けない
	LAPILLI_CHECK(!call("GET", "/v1/admin/discord/config").has_value());
	LAPILLI_CHECK(!call("GET", "/v1/adminx").has_value());
}
