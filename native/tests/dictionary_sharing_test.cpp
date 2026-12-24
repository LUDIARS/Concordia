// Domain: org-dictionary
// 各自の Nexus へ配る辞書 (計画の決定 71、spec/feature/nexus-cc-dictionary.md): 版の積み方、写しを配る物 (差し込み・ルール・テンプレート)、
// 一覧と差分の印、中身の受け取り、返事、管理者の見え方、セットアップと道具の一覧。C++ 版だけの口なので、突き合わせは一覧の形 (鍵) だけ。
#include "app/sharing_runtime.hpp"
#include "dictionary/rules.hpp"
#include "dictionary/sharing.hpp"
#include "http/dictionary_routes.hpp"
#include "http/not_ported_routes.hpp"
#include "http/sharing_routes.hpp"
#include "settings_support.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;

namespace {

struct Fixture {
	std::int64_t now = 1'800'000'000'000;
	TempDb files;
	std::unique_ptr<org::Store> rules;
	std::unique_ptr<org::Store> store;
	std::unique_ptr<federation::SitesRepo> sites;
	std::string token;
	http::SharingRouteDeps deps;
	http::DictionaryRouteDeps rule_deps;
	web_sso::AdminActor actor = web_sso::AdminActor::Allowed;
	bool public_side = false;
	std::string remote = "127.0.0.1";

	Fixture() {
		auto db = files.open();
		org::ensure_schema(db);
		dictionary::ensure_rules_schema(db);
		rules = std::make_unique<org::Store>(std::move(db), dictionary::integer_columns());
		store = app::open_sharing_store(files.open());
		sites = std::make_unique<federation::SitesRepo>(files.open(), box(), [this] { return now / 1000; });
		token = sites->create("pc-1", "一号機").value();
		deps.org_mode = true;
		deps.write_enabled = true;
		deps.store = store.get();
		deps.clock = {[this] { return now; }, shared::random_uuid};
		deps.sites = sites.get();
		deps.projects = [] { return std::vector<std::pair<std::string, std::string>>{{"Cc", "Concordia"}}; };
		deps.base_url = "http://127.0.0.1:11111";
		rule_deps.org_mode = true;
		rule_deps.write_enabled = true;
		rule_deps.store = rules.get();
		rule_deps.clock = deps.clock;
	}

	lapilli::http::ServerResponse call(const std::string& method, const std::string& target, const Json& body = nullptr, const std::string& bearer = {}) {
		now += 1000;
		lapilli::http::ServerRequest request;
		const auto mark = target.find('?');
		request.method = method;
		request.target = target;
		request.path = target.substr(0, mark);
		if (mark != std::string::npos) request.query = target.substr(mark + 1);
		if (!body.is_null()) request.body = body.is_string() ? body.get<std::string>() : lapilli::json::stringify(body);
		request.remote_address = remote;
		if (!bearer.empty()) {
			request.headers.emplace_back("x-concordia-site-id", "pc-1");
			request.headers.emplace_back("authorization", "Bearer " + bearer);
		}
		http::RequestContext context;
		context.admin_actor = actor;
		context.public_side = public_side;
		if (auto answer = http::handle_nexus_dictionary(deps, request, context)) return *answer;
		if (auto answer = http::handle_dictionary(rule_deps, request, context)) return *answer;
		if (auto answer = http::handle_sharing(deps, request, context)) return *answer;
		return http::handle_not_ported(request).value();
	}
	Json json(const std::string& method, const std::string& target, const Json& body = nullptr) { return lapilli::json::parse(call(method, target, body).body); }
	std::pair<int, std::string> error(const std::string& method, const std::string& target, const Json& body = nullptr) {
		const auto response = call(method, target, body);
		return {response.status, lapilli::json::parse(response.body).value("error", std::string())};
	}
	//拠点として
	Json pull(const std::string& target) { return lapilli::json::parse(call("GET", "/v1/nexus/dictionary" + target, nullptr, token).body); }
	Json reply(const Json& installs) { return lapilli::json::parse(call("POST", "/v1/nexus/dictionary/installs", Json{{"schemaVersion", 1}, {"installs", installs}}, token).body); }
	Json decision(const Json& item, const char* what) const {
		return Json{{"kind", item.at("kind")}, {"name", item.at("name")}, {"version", item.at("version")}, {"sha256", item.at("sha256")}, {"decision", what}, {"decidedAt", shared::format_iso_ms(now)}};
	}
	Json put_hook(const char* command, int expected) {
		return json("PUT", "/v1/dictionary/hook/notify", Json{{"title", "知らせ"}, {"summary", "終わりを知らせる"}, {"content", Json{{"event", "SessionEnd"}, {"command", command}}},
			{"expected_version", expected}, {"note", "理由"}});
	}
};

const Json* find_item(const Json& items, const std::string& kind, const std::string& name) {
	for (const auto& item : items) {
		if (item.at("kind") == Json(kind) && item.at("name") == Json(name)) return &item;
	}
	return nullptr;
}

} // namespace

LAPILLI_TEST("保存するたびに版を積み、消しても戻しても履歴は残る") {
	Fixture f;
	const auto made = f.put_hook("echo 1", 0).at("item");
	LAPILLI_CHECK(made.at("version") == Json(1));
	LAPILLI_CHECK(made.at("executable") == Json(true));
	LAPILLI_CHECK_EQ(made.at("sha256").get<std::string>(), lapilli::crypto::sha256_hex(made.at("content").get<std::string>()));
	LAPILLI_CHECK(f.put_hook("echo 1", 1).at("item").at("version") == Json(1));	//同じ中身なら増えない
	LAPILLI_CHECK(f.put_hook("echo 2", 1).at("item").at("version") == Json(2));
	const auto conflict = f.put_hook("echo 3", 1);
	LAPILLI_CHECK(conflict.at("error") == Json("version_conflict"));
	LAPILLI_CHECK(conflict.at("current").at("version") == Json(2));
	const std::string item = "/v1/dictionary/hook/notify";
	LAPILLI_CHECK_EQ(f.error("DELETE", item, Json::object()).first, 400);
	const auto removed = f.json("DELETE", item, Json{{"expected_version", 2}, {"note", "古い"}}).at("item");
	LAPILLI_CHECK(removed.at("removed") == Json(true));
	LAPILLI_CHECK(removed.at("version") == Json(3));
	LAPILLI_CHECK_EQ(f.error("DELETE", item, Json{{"expected_version", 3}}), std::pair(409, std::string("already_removed")));
	LAPILLI_CHECK_EQ(f.error("POST", item + "/restore", Json{{"version", 3}, {"expected_version", 3}}), std::pair(404, std::string("version_not_found")));
	const auto restored = f.json("POST", item + "/restore", Json{{"version", 1}, {"expected_version", 3}}).at("item");
	LAPILLI_CHECK(restored.at("version") == Json(4));
	LAPILLI_CHECK(restored.at("content") == made.at("content"));
	const auto shown = f.json("GET", item);
	LAPILLI_CHECK_EQ(shown.at("versions").size(), 4u);
	LAPILLI_CHECK(shown.at("versions").at(0).at("note") == Json("版 1 に戻す"));
	LAPILLI_CHECK(!shown.at("versions").at(0).contains("content"));
	LAPILLI_CHECK(f.json("GET", item + "/versions/2").at("item").at("parsed").at("command") == Json("echo 2"));
	LAPILLI_CHECK_EQ(f.error("GET", item + "/versions/9"), std::pair(404, std::string("version_not_found")));
	LAPILLI_CHECK_EQ(f.error("GET", "/v1/dictionary/hook/none"), std::pair(404, std::string("not_found")));
	LAPILLI_CHECK_EQ(f.error("GET", "/v1/dictionary/nope/x"), std::pair(404, std::string("unknown_kind")));
}

LAPILLI_TEST("種類ごとの形に合わない中身・鍵の形・書けない名前は断る") {
	Fixture f;
	const auto put = [&](const std::string& target, const Json& content, const Json& more = Json::object()) {
		Json body{{"title", "t"}, {"content", content}};
		for (const auto& [key, value] : more.items()) body[key] = value;
		return f.error("PUT", "/v1/dictionary/" + target, body);
	};
	LAPILLI_CHECK_EQ(put("hook/x", Json{{"event", "Stop"}}).first, 400);
	LAPILLI_CHECK_EQ(put("hook/x", Json{{"event", "Stop"}, {"command", "x"}, {"run", true}}).first, 400);
	LAPILLI_CHECK_EQ(put("hook/x", "echo").first, 400);
	LAPILLI_CHECK_EQ(put("tool/x", Json{{"type", "mcp"}, {"transport", "stdio"}}).first, 400);
	LAPILLI_CHECK_EQ(put("tool/x", Json{{"type", "mcp"}, {"transport", "http"}, {"url", "https://example.com/mcp"}}).first, 201);
	LAPILLI_CHECK_EQ(put("tool/run", Json{{"type", "script"}, {"language", "bash"}, {"body", "ls"}}).first, 201);
	LAPILLI_CHECK_EQ(put("setting/x", Json{{"target", "claude-code"}, {"values", Json{{"env", Json{{"API_TOKEN", "a1B2c3D4e5F6g7H8i9J0k1L2"}}}}}}), std::pair(400, std::string("secret_in_content")));
	LAPILLI_CHECK_EQ(put("setting/x", Json{{"target", "claude-code"}, {"values", Json{{"model", "opus"}}}}).first, 201);
	LAPILLI_CHECK_EQ(put("skill/Bad%20Name", "x"), std::pair(400, std::string("invalid_name")));
	LAPILLI_CHECK_EQ(put("inject/session.work_policy", "x"), std::pair(409, std::string("edit_elsewhere")));
	LAPILLI_CHECK_EQ(put("inject/team.greeting", "あいさつ").first, 201);
	LAPILLI_CHECK_EQ(put("rule/policy.x", Json::object()), std::pair(409, std::string("edit_elsewhere")));
	LAPILLI_CHECK_EQ(put("template/opus", Json{{"prompt_template", "x"}}).first, 400);	//Claude には役割が要る
	LAPILLI_CHECK_EQ(put("template/opus", Json{{"prompt_template", "x"}, {"model_role", "claude-opus-5-5"}}).first, 400);
	LAPILLI_CHECK_EQ(put("template/opus", Json{{"prompt_template", "${who}"}, {"model_role", "opus"}}).first, 400);
	//スキルの題と説明は frontmatter から
	const auto skill = f.json("PUT", "/v1/dictionary/skill/deploy", Json{{"content", "---\nname: 配備\ndescription: 配備をする\n---\n本文"}}).at("item");
	LAPILLI_CHECK(skill.at("title") == Json("配備"));
	LAPILLI_CHECK(skill.at("summary") == Json("配備をする"));
	LAPILLI_CHECK(skill.at("executable") == Json(false));
}

LAPILLI_TEST("差し込みとルールは、別の口の編集がそのまま配る版になる") {
	Fixture f;
	const auto first = f.pull("");
	LAPILLI_CHECK(first.at("complete") == Json(true));
	const auto* policy = find_item(first.at("items"), "inject", "session.work_policy");
	LAPILLI_CHECK(policy && policy->at("version") == Json(1) && policy->at("origin") == Json("builtin"));
	LAPILLI_CHECK(find_item(first.at("items"), "inject", "rules.session_work")->at("meta").at("source_path") == Json("rule/session-work.md"));
	const auto source = f.json("GET", "/v1/admin/inject-sources/session.work_policy").at("source");
	f.json("PUT", "/v1/admin/inject-sources/session.work_policy", Json{{"content", "新しい方針"}, {"expected_revision", source.at("revision")}});
	const auto rule = f.json("POST", "/v1/harness-rules", Json{{"kind", "block"}, {"title", "本番"}, {"description", "本番の DB を消さない"}}).at("rule");
	f.json("POST", "/v1/harness-rules", Json{{"kind", "block"}, {"description", "部署だけ"}, {"department_id", "dept-1"}});
	f.json("PUT", "/v1/rules", Json{{"id", "daily"}, {"trigger_type", "tick"}, {"tick_sec", 60}, {"instructions", "知らせる"}});
	f.json("PUT", "/v1/rules", Json{{"id", "off"}, {"trigger_type", "tick"}, {"tick_sec", 60}, {"instructions", "止めてある"}, {"enabled", false}});
	const auto changed = f.pull("?since=" + first.at("cursor").get<std::string>());
	LAPILLI_CHECK(changed.at("complete") == Json(false));
	LAPILLI_CHECK_EQ(changed.at("items").size(), 3u);
	const auto* edited = find_item(changed.at("items"), "inject", "session.work_policy");
	LAPILLI_CHECK(edited && edited->at("version") == Json(2) && edited->at("origin") == Json("organization"));
	const auto policy_name = "policy." + rule.at("id").get<std::string>();
	LAPILLI_CHECK(find_item(changed.at("items"), "rule", policy_name) != nullptr);
	const auto operation = f.pull("/rule/operation.daily/1").at("item");
	LAPILLI_CHECK(lapilli::json::parse(operation.at("content").get<std::string>()).at("instructions") == Json("知らせる"));
	//消すと「消した」という版が差分に出て、中身はもう渡さない
	f.json("DELETE", "/v1/harness-rules/" + rule.at("id").get<std::string>());
	const auto gone = f.pull("?since=" + changed.at("cursor").get<std::string>());
	LAPILLI_CHECK_EQ(gone.at("items").size(), 1u);
	LAPILLI_CHECK(gone.at("items").at(0).at("removed") == Json(true));
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/nexus/dictionary/rule/" + policy_name + "/1", nullptr, f.token).status, 410);
	LAPILLI_CHECK(find_item(f.pull("").at("items"), "rule", policy_name) == nullptr);
	//変わらなければ何も出ない
	LAPILLI_CHECK_EQ(f.pull("?since=" + gone.at("cursor").get<std::string>()).at("items").size(), 0u);
	//ルールの口も鍵の形を断り、SQL で入った鍵は配らずに止める
	const std::string value = "a1B2c3D4e5F6g7H8i9J0k1L2m3";
	LAPILLI_CHECK_EQ(f.error("POST", "/v1/harness-rules", Json{{"kind", "allow"}, {"description", "手順\nsk-" + value}}), std::pair(400, std::string("secret_in_content")));
	f.files.open().exec("UPDATE rules SET instructions = 'sk-" + value + "' WHERE id = 'daily'");
	const auto listed = f.json("GET", "/v1/dictionary?kind=rule");
	LAPILLI_CHECK_EQ(listed.at("withheld").size(), 1u);
	LAPILLI_CHECK(listed.at("withheld").at(0).at("name") == Json("operation.daily"));
	LAPILLI_CHECK(find_item(listed.at("items"), "rule", "operation.daily")->at("version") == Json(1));	//前の版のまま
}

LAPILLI_TEST("委託テンプレートは固定のモデルの名前を出さず、役割で配る") {
	Fixture f;
	f.files.open().exec("INSERT INTO delegation_templates(id, call_name, title, target_provider, model, prompt_template, runtime_options_json, default_cwd, supervisor_user_id, created_at, updated_at)"
						" VALUES ('t1', 'review', 'レビュー', 'claude', 'claude-fable-5-2', '見る', '{\"reasoning_effort\":\"high\"}', '/home/someone', '123456', 1, 1),"
						" ('t2', 'sol', 'Codex', 'codex', 'gpt-fixed', 'x', '{}', NULL, NULL, 1, 1)");
	const auto item = f.pull("/template/review/1");
	LAPILLI_CHECK(item.contains("error"));	//一覧を取るまで版は無い
	f.pull("");
	const auto given = f.pull("/template/review/1").at("item");
	const auto content = lapilli::json::parse(given.at("content").get<std::string>());
	LAPILLI_CHECK(content.at("model_role") == Json("fable"));
	LAPILLI_CHECK(content.at("reasoning_effort") == Json("high"));
	const auto codex = f.pull("/template/sol/1").at("item").at("content").get<std::string>();
	for (const char* hidden : {"claude-fable", "/home/someone", "123456"}) LAPILLI_CHECK(given.dump().find(hidden) == std::string::npos);
	LAPILLI_CHECK(codex.find("gpt-fixed") == std::string::npos);
	//辞書の口から直すと表も差し込みの一覧も変わる
	auto next = content;
	next["model_role"] = "sonnet";
	next["prompt_template"] = "${what} を見る";
	next["input_schema"] = Json::array({Json{{"name", "what"}, {"type", "string"}, {"required", true}}});
	const auto saved = f.json("PUT", "/v1/dictionary/template/review", Json{{"title", "レビュー"}, {"content", next}, {"expected_version", 1}}).at("item");
	LAPILLI_CHECK(saved.at("version") == Json(2));
	LAPILLI_CHECK(saved.at("meta").at("model_role") == Json("sonnet"));
	const auto source = f.json("GET", "/v1/admin/inject-sources/delegation.template.t1").at("source");
	LAPILLI_CHECK(source.at("content") == Json("${what} を見る"));
	LAPILLI_CHECK(source.at("placeholders") == Json::array({"what"}));
	LAPILLI_CHECK_EQ(f.json("GET", "/v1/admin/inject-sources/delegation.template.t1/history").at("versions").size(), 2u);
	f.json("DELETE", "/v1/dictionary/template/review", Json{{"expected_version", 2}});
	LAPILLI_CHECK(find_item(f.pull("").at("items"), "template", "review") == nullptr);
	const auto back = f.json("POST", "/v1/dictionary/template/review/restore", Json{{"version", 1}, {"expected_version", 3}}).at("item");
	LAPILLI_CHECK(back.at("version") == Json(4));
	LAPILLI_CHECK(back.at("content") == given.at("content"));
	LAPILLI_CHECK_EQ(f.json("PUT", "/v1/dictionary/template/new-one", Json{{"title", "新しい"}, {"content", Json{{"prompt_template", "x"}, {"model_role", "haiku"}}}}).at("item").at("version"), Json(1));
}

LAPILLI_TEST("一覧の印が合わなければ全部を返し、名乗りは観測の口と同じ") {
	Fixture f;
	const auto list = f.pull("");
	LAPILLI_CHECK(f.pull("?since=" + list.at("cursor").get<std::string>()).at("complete") == Json(false));
	for (const char* since : {"?since=", "?since=abc", "?since=9999.000000000000", "?since=1.000000000000"}) LAPILLI_CHECK(f.pull(since).at("complete") == Json(true));
	const auto status = [&](const std::string& method, const std::string& target, const std::string& bearer) { return f.call(method, target, nullptr, bearer).status; };
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", ""), 401);
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", "wrong"), 401);
	LAPILLI_CHECK_EQ(status("POST", "/v1/nexus/dictionary", f.token), 405);
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary/installs", f.token), 405);
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary/hook/x", f.token), 404);
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary/hook/x/0", f.token), 400);
	f.remote = "203.0.113.5";
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", f.token), 403);
	f.remote = "100.100.1.2";
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", f.token), 200);
	f.public_side = true;
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", f.token), 403);
	f.public_side = false;
	//書く旗が切なら、版を足さずに今ある物だけを返す
	f.put_hook("echo 1", 0);
	f.deps.write_enabled = false;
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", f.token), 200);
	LAPILLI_CHECK_EQ(status("POST", "/v1/nexus/dictionary/installs", f.token), 503);
	f.deps.sites = nullptr;
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", f.token), 503);
	f.deps.org_mode = false;
	LAPILLI_CHECK_EQ(status("GET", "/v1/nexus/dictionary", f.token), 404);
}

LAPILLI_TEST("返事は版ごとに残り、誰がどの版かが見える") {
	Fixture f;
	f.put_hook("echo 1", 0);
	const auto first = f.pull("/hook/notify/1").at("item");
	LAPILLI_CHECK(first.at("contentType") == Json("application/json"));
	const auto installed = f.decision(first, "installed");
	LAPILLI_CHECK(f.reply(Json::array({installed})).at("accepted") == Json(1));
	LAPILLI_CHECK(f.reply(Json::array({installed})).at("ignored") == Json(1));	//同じ物を送り直しても増えない
	const auto state = [&] { return f.json("GET", "/v1/dictionary/installs").at("sites").at(0).at("items").at(0); };
	LAPILLI_CHECK(state().at("state") == Json("current"));
	f.put_hook("echo 2", 1);
	LAPILLI_CHECK(state().at("state") == Json("outdated"));
	auto declined = f.decision(f.pull("/hook/notify/2").at("item"), "declined");
	declined["reason"] = "中身が分からない。token=a1B2c3D4e5";
	f.reply(Json::array({declined}));
	const auto both = state();
	LAPILLI_CHECK(both.at("state") == Json("outdated"));
	LAPILLI_CHECK(both.at("installed_version") == Json(1));
	LAPILLI_CHECK(both.at("declined_version") == Json(2));
	LAPILLI_CHECK(both.at("declined_reason").get<std::string>().find("a1B2c3D4e5") == std::string::npos);
	const auto listed = f.json("GET", "/v1/dictionary?kind=hook").at("items").at(0).at("installs");
	LAPILLI_CHECK(listed.at("outdated") == Json(1));
	f.json("DELETE", "/v1/dictionary/hook/notify", Json{{"expected_version", 2}});
	LAPILLI_CHECK(state().at("state") == Json("orphaned"));
	f.now += 1000;
	auto uninstalled = installed;
	uninstalled["decision"] = "removed";
	uninstalled["decidedAt"] = shared::format_iso_ms(f.now);
	f.reply(Json::array({uninstalled}));
	LAPILLI_CHECK(state().at("state") == Json("removed"));
	//無い版・違うハッシュは、その 1 件だけ断る。形の誤りは全部断る
	auto unknown = installed;
	unknown["version"] = 9;
	auto wrong = installed;
	wrong["sha256"] = std::string(64, '0');
	const auto mixed = f.reply(Json::array({unknown, wrong}));
	LAPILLI_CHECK(mixed.at("rejected").at(0).at("error") == Json("unknown_version"));
	LAPILLI_CHECK(mixed.at("rejected").at(1).at("error") == Json("hash_mismatch"));
	auto future = installed;
	future["decidedAt"] = shared::format_iso_ms(f.now + 2 * 60 * 60 * 1000);
	auto extra = installed;
	extra["host"] = "x";
	for (const auto& broken : {future, extra, Json{{"kind", "hook"}}, Json("x")}) LAPILLI_CHECK(f.reply(Json::array({installed, broken})).at("error") == Json("invalid_body"));
	//返事の無い拠点も見える
	f.sites->create("pc-2", std::nullopt);
	const auto view = f.json("GET", "/v1/dictionary/installs");
	LAPILLI_CHECK(view.at("sites").at(0).at("name") == Json("一号機"));
	LAPILLI_CHECK(view.at("no_reply").at(0).at("site_id") == Json("pc-2"));
}

LAPILLI_TEST("セットアップ・道具・整理の一覧は辞書にある物だけで、形は TS 版の鍵を持つ") {
	const auto keys = load_fixture("dictionary-more.json").at("keys");
	Fixture f;
	const auto has_all = [](const Json& object, const Json& names) {
		for (const auto& name : names) {
			if (!object.contains(name.get<std::string>())) return false;
		}
		return true;
	};
	LAPILLI_CHECK_EQ(f.json("GET", "/v1/setup").at("install").at("skills").size(), 0u);
	f.json("PUT", "/v1/dictionary/skill/deploy", Json{{"content", "---\nname: deploy\ndescription: 配備\n---\n本文"}});
	f.json("PUT", "/v1/dictionary/hook/notify", Json{{"content", Json{{"event", "PostToolUse"}, {"matcher", "Edit"}, {"command", "x"}, {"timeout_sec", 5}, {"providers", Json::array({"claude-code"})}}}});
	f.json("PUT", "/v1/dictionary/tool/graph", Json{{"content", Json{{"type", "mcp"}, {"transport", "stdio"}, {"command", "graph"}, {"env", Json::array({"GRAPH_HOME"})}}}});
	f.json("PUT", "/v1/dictionary/tool/build", Json{{"summary", "組み立てる"}, {"content", Json{{"type", "command"}, {"usage", "build <dir>"}}}});
	f.json("PUT", "/v1/dictionary/tool/lint", Json{{"summary", "調べる"}, {"content", Json{{"type", "script"}, {"language", "node"}, {"body", "0"}, {"project_codes", Json::array({"Cc"})}}}});
	f.json("PUT", "/v1/dictionary/tool/other", Json{{"content", Json{{"type", "script"}, {"language", "node"}, {"body", "0"}, {"project_codes", Json::array({"Zz"})}}}});
	const auto setup = f.json("GET", "/v1/setup?repo_path=C:%5Cw%5Ca%5C");
	LAPILLI_CHECK(has_all(setup, keys.at("setup")));
	LAPILLI_CHECK(has_all(setup.at("install"), keys.at("install")));
	LAPILLI_CHECK(has_all(setup.at("install").at("skills").at(0), keys.at("skill")));
	LAPILLI_CHECK(setup.at("install").at("skills").at(0).at("target_path") == Json("C:/w/a/.claude/skills/deploy/SKILL.md"));
	const auto hook = setup.at("install").at("settings_merge").at("hooks").at("PostToolUse").at(0);
	LAPILLI_CHECK(hook.at("matcher") == Json("Edit"));
	LAPILLI_CHECK(hook.at("hooks").at(0).at("timeout") == Json(5));
	LAPILLI_CHECK(f.json("GET", "/v1/setup?provider=codex-cli").at("install").at("settings_merge").at("hooks").empty());
	const auto catalog = f.json("GET", "/v1/developer-tools/catalog");
	LAPILLI_CHECK(has_all(catalog, keys.at("catalog")));
	LAPILLI_CHECK_EQ(catalog.at("tools").size(), 1u);
	LAPILLI_CHECK(has_all(catalog.at("tools").at(0), keys.at("tool")));
	LAPILLI_CHECK(f.json("GET", "/v1/developer-tools/commands").at("commands") == Json::array({Json{{"name", "build"}, {"usage", "build <dir>"}, {"description", "組み立てる"}}}));
	LAPILLI_CHECK(f.json("GET", "/v1/developer-tools/scripts/projects").at("projects").at(0).at("code") == Json("Cc"));
	const auto scripts = f.json("GET", "/v1/developer-tools/scripts?code=Cc").at("scripts");
	LAPILLI_CHECK_EQ(scripts.size(), 1u);
	LAPILLI_CHECK(scripts.at(0).at("id") == Json("lint"));
	LAPILLI_CHECK_EQ(f.error("GET", "/v1/developer-tools/scripts"), std::pair(400, std::string("project_code_required")));
	LAPILLI_CHECK_EQ(f.error("GET", "/v1/developer-tools/scripts?code=x"), std::pair(404, std::string("project_code_not_found")));
	const auto library = f.json("GET", "/v1/library");
	LAPILLI_CHECK(library.at("summary").at("skillBlocks") == Json(1));
	LAPILLI_CHECK(library.at("findings").at(0).at("code") == Json("personal-library-in-nexus"));
	LAPILLI_CHECK(f.json("GET", "/v1/library/content?source=skill:dictionary&path=deploy/SKILL.md").at("content").get<std::string>().ends_with("本文"));
	LAPILLI_CHECK_EQ(f.call("GET", "/v1/library/content?source=skill:dictionary&path=../x").status, 404);
	//個人の PC を動かす口は写さない
	for (const char* target : {"/v1/developer-tools/execute", "/v1/library/archive", "/v1/library/analyze"}) LAPILLI_CHECK_EQ(f.error("POST", target, Json::object()), std::pair(404, std::string("not_ported")));
}
