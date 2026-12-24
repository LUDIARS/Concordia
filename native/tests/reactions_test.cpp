// Domain: chat-platforms
// P9 の 15 段め (計画の決定 71): リアクション操作の語彙・権限・割り当て・設定の口・判断の順と AI へ渡す文が TS 版 (native/parity/tools/reactions.mjs) と同じかを見る。
// 台帳へ積むところ・受ける場所・旗は C++ 版だけのテストで見る。
#include "app/reaction_runtime.hpp"
#include "desk/repository.hpp"
#include "http/not_ported_routes.hpp"
#include "projects/registry.hpp"
#include "reactions/policy.hpp"
#include "settings_support.hpp"

#include <lapilli/test/check.hpp>
#include <string_view>
#include <cctype>
#include <algorithm>
#include <lapilli/text.hpp>

using namespace concordia;
using namespace concordia::test;
namespace fs = std::filesystem;

namespace {

const Json& data() {
	static const Json kData = load_fixture("reactions.json");
	return kData;
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
	for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
	return text;
}

//置き場所を伏せる。Windows の区切り (JSON の中では 2 つ重なる) も / にそろえる
std::string masked(const std::string& text, const std::string& from, const std::string& to) {
	const auto quoted = Json(from).dump();
	auto out = replaced(replaced(text, quoted.substr(1, quoted.size() - 2), to), from, to);
	if (from.find('\\') == std::string::npos) return out;
	for (auto at = out.find(to); at != std::string::npos; at = out.find(to, at + to.size())) {
		for (auto i = at + to.size(); i < out.size() && (std::isalnum(static_cast<unsigned char>(out[i])) || std::string_view("\\/._-").find(out[i]) != std::string_view::npos); ++i) {
			if (out[i] != '\\') continue;
			const auto end = std::min(out.find_first_not_of('\\', i), out.size());
			out.replace(i, end - i, "/");
		}
	}
	return out;
}

struct Files {
	TempDb temp;
	std::string work;
	std::unique_ptr<settings::ConfigTables> tables;
	std::unique_ptr<dictionary::SkillCatalog> catalog;
	config::MapEnv env;

	Files() {
		work = fs::canonical(temp.dir).string();
		for (const auto& [path, text] : data().at("files").items()) write(path, text.get<std::string>());
		tables = std::make_unique<settings::ConfigTables>(temp.open(), box());
		catalog = std::make_unique<dictionary::SkillCatalog>([this] { return dictionary::SkillRoots{root(), work + "/home"}; }, [] { return data().at("now").get<std::int64_t>(); });
		catalog->refresh();
	}
	[[nodiscard]] std::string root() const { return work + "/root"; }
	void write(const std::string& path, const std::string& text) const {
		fs::create_directories(fs::path(work + "/" + path).parent_path());
		std::ofstream(work + "/" + path, std::ios::binary) << text;
	}
	[[nodiscard]] std::string file_path() const { return root() + "/.claude/custom-reaction-workflows.json"; }
	[[nodiscard]] Json file() const {
		std::ifstream in(file_path(), std::ios::binary);
		if (!in) return nullptr;
		std::stringstream text;
		text << in.rdbuf();
		return text.str();
	}
};

lapilli::http::ServerResponse call(const http::ReactionRouteDeps& deps, const std::string& method, const std::string& path, const std::string& body = {}, bool admin = true) {
	lapilli::http::ServerRequest request;
	request.method = method;
	request.path = request.target = path;
	request.body = body;
	request.remote_address = "127.0.0.1";
	http::RequestContext context;
	if (admin) context.admin_actor = web_sso::AdminActor::Allowed;
	return http::handle_reactions(deps, request, context).value_or(lapilli::http::ServerResponse::json(599, "null"));
}

} // namespace

LAPILLI_TEST("語彙・既定の割り当て・予約と上書きの順は TS 版と同じ") {
	const auto& expected = data().at("vocabulary");
	Json names = Json::array();
	Json help = Json::object();
	for (const auto& action : reactions::actions()) {
		names.push_back(action.name);
		help[std::string(action.name)] = action.help();
	}
	LAPILLI_CHECK(names == expected.at("actions"));
	LAPILLI_CHECK_EQ(help.size(), expected.at("help").size());
	for (const auto& [name, value] : expected.at("help").items()) LAPILLI_CHECK(same(help.value(name, Json()), value, name));
	LAPILLI_CHECK_EQ(lapilli::json::stringify(reactions::default_emoji_map()), lapilli::json::stringify(expected.at("defaults")));
	for (const auto& row : expected.at("classify")) {
		const auto emoji = row.at(0).get<std::string>();
		LAPILLI_CHECK(org::or_null(reactions::classify(emoji)) == row.at(1));
		LAPILLI_CHECK(org::or_null(reactions::classify(emoji, data().at("overrides"))) == row.at(2));
		LAPILLI_CHECK_EQ(reactions::normalize_emoji(emoji), row.at(3).get<std::string>());
	}
}

LAPILLI_TEST("操作ごとの権限・子会社の可否・断りの文は TS 版と同じ") {
	const auto& expected = data().at("policy");
	const auto& policies = expected.at("policies");
	const auto name_of = [](const std::optional<staff::StaffCapability>& capability) { return capability ? Json(staff::capability_name(*capability)) : Json(nullptr); };
	for (const auto& row : expected.at("rows")) {
		const auto action = row.at("action").get<std::string>();
		LAPILLI_CHECK(same(reactions::policy_defaults(action), row.at("defaults"), action));
		LAPILLI_CHECK(name_of(reactions::required_capability(action, Json::object())) == row.at("base"));
		const auto needed = reactions::required_capability(action, policies);
		LAPILLI_CHECK(name_of(needed) == row.at("needed"));
		LAPILLI_CHECK(Json(reactions::subsidiary_allowed(action, policies)) == row.at("subsidiary"));
		LAPILLI_CHECK((needed ? Json(reactions::denial_message(action, *needed)) : Json(nullptr)) == row.at("denial"));
	}
	LAPILLI_CHECK(reactions::readiness(true, 0, 0) == expected.at("readiness").at(0));
	LAPILLI_CHECK(reactions::readiness(true, 1, 0) == expected.at("readiness").at(1));
	LAPILLI_CHECK(reactions::readiness(true, 2, 3) == expected.at("readiness").at(2));
	LAPILLI_CHECK(reactions::readiness(false, 1, 1) == expected.at("readiness").at(3));
}

LAPILLI_TEST("割り当ての検査・スキルの宣言の読み取り・投稿の囲いは TS 版と同じ") {
	LAPILLI_CHECK_EQ(lapilli::json::stringify(reactions::normalize_entries(data().at("rawEntries"))), lapilli::json::stringify(data().at("entries")));
	for (const auto& row : data().at("documents")) {
		LAPILLI_CHECK(same(dictionary::parse_skill_document(row.at(0).get<std::string>(), "fallback").rwf, row.at(1), row.at(0).get<std::string>()));
	}
	for (const auto& row : data().at("frames")) LAPILLI_CHECK_EQ(reactions::frame_message(row.at(0), row.at(1)), row.at(2).get<std::string>());
	//読めない書き方は割り当て無し
	LAPILLI_CHECK(dictionary::parse_skill_document("---\nname: a\nmetadata:\n  rwf: {emoji: x}\n---\n", "a").rwf.empty());
	LAPILLI_CHECK(dictionary::parse_skill_document("---\nname: a\nmetadata:\n  rwf:\n    - emoji: [\"x\n---\n", "a").rwf.empty());
}

LAPILLI_TEST("設定の口は TS 版と同じ手順で同じ応答・同じファイル・同じ設定の値になる") {
	Files files;
	reactions::EntryFile entries([&files] { return files.root(); });
	std::pair<std::int64_t, std::int64_t> authorized{0, 0};
	http::ReactionRouteDeps deps{true, files.tables.get(), &files.env, &entries, files.catalog.get(), [&authorized] { return authorized; }, [](const std::string& line) { std::cerr << line << "\n"; }};
	for (const auto& step : data().at("routes")) {
		const auto what = step.at("method").get<std::string>() + " " + step.at("path").get<std::string>() + " " + step.at("body").dump();
		const auto& prepare = step.at("prepare");
		if (prepare.contains("authorized")) authorized = {prepare.at("authorized").at("discord"), prepare.at("authorized").at("slack")};
		if (prepare.contains("file")) std::ofstream(files.file_path(), std::ios::binary) << prepare.at("file").get<std::string>();
		const auto body = step.at("raw") == Json(true) ? step.at("body").get<std::string>() : lapilli::json::stringify(step.at("body"));
		const auto response = call(deps, step.at("method"), step.at("path"), body);
		LAPILLI_CHECK_EQ(response.status, step.at("status").get<int>());
		LAPILLI_CHECK(same(lapilli::json::parse(masked(response.body, files.work, "<work>")), step.at("answer"), what));
		if (files.file() != step.at("file")) std::cerr << what << "\n" << files.file() << "\n";
		LAPILLI_CHECK(files.file() == step.at("file"));
		for (const auto& [key, value] : step.at("settings").items()) LAPILLI_CHECK(org::or_null(files.tables->snapshot().get(SettingStore::Meta, key)) == value);
	}
	//C++ 版の守り
	deps.write_enabled = false;
	LAPILLI_CHECK_EQ(call(deps, "PUT", "/v1/admin/reaction-workflow", "{}").status, 503);
	LAPILLI_CHECK_EQ(call(deps, "GET", "/v1/admin/reaction-mappings").status, 200);
	LAPILLI_CHECK(call(deps, "POST", "/v1/reaction-workflow/migrate-builtin", "", false).status >= 401);
	LAPILLI_CHECK_EQ(call(deps, "POST", "/v1/admin/reaction-mappings").status, 503);
	files.env.set("CONCORDIA_WORKFLOW_REACTION_ENABLED", "0");
	const auto off = call(deps, "GET", "/v1/admin/reaction-mappings");
	LAPILLI_CHECK_EQ(off.status, 409);
	LAPILLI_CHECK(lapilli::json::parse(off.body) == data().at("disabled"));
	lapilli::http::ServerRequest request;
	request.path = "/v1/admin/reaction-mappings";
	LAPILLI_CHECK(!http::handle_not_ported(request));
}

LAPILLI_TEST("リアクションの判断・受け付け・断り・AI へ渡す文は TS 版と同じ (実行は台帳へ)") {
	Files files;
	std::int64_t now = data().at("now").get<std::int64_t>();
	for (const auto& scene : data().at("runs")) {
		const auto name = scene.at("name").get<std::string>();
		Json events;
		reactions::Ports ports;
		ports.enabled = [&] { return scene.value("enabled", true); };
		ports.entries = [&] { return reactions::normalize_entries(scene.at("entries")); };
		ports.overrides = [&] { return scene.value("overrides", Json::object()); };
		ports.policies = [&] { return scene.value("policies", Json::object()); };
		ports.has_capability = [&](const std::string&, staff::StaffCapability) { return scene.at("allowed").get<bool>(); };
		ports.skill = [&](const std::string& skill) -> std::optional<reactions::Skill> {
			const auto found = files.catalog->find(skill);
			return found ? std::optional(reactions::Skill{found->at("path").get<std::string>(), dictionary::SkillCatalog::read_body(*found)}) : std::nullopt;
		};
		ports.project_of = [](const std::string& value) { return std::optional("<" + value + ">"); };
		ports.domain_review = [&](const std::string&) { return scene.value("review", true); };
		ports.submit = [&](const reactions::Order& order) -> std::string {
			events.push_back(Json{{"kind", "order"}, {"prompt", masked(order.prompt, files.work, "<work>")}, {"model", order.model}, {"cwd", order.cwd == "repo" ? Json("/w/concordia") : Json(order.cwd)}});
			LAPILLI_CHECK_EQ(order.project, order.cwd == "repo" ? "Cc" : "<" + order.cwd + ">");
			return "task-1";
		};
		ports.now_ms = [&] { return now; };
		ports.log = [](const std::string&) {};
		reactions::Runner runner(std::move(ports));
		for (const auto& step : scene.at("steps")) {
			const auto& given = step.at("input");
			now += given.at("after").get<std::int64_t>() * 1000;
			reactions::Input input{given.at("dedupe"), given.at("emoji"), given.at("user"), given.at("message"), given.at("author"), given.at("project") == Json(true) ? std::optional<std::string>("Cc") : std::nullopt, given.at("session").get<bool>()};
			events = Json::array();
			std::vector<std::string> ledger;
			runner.handle(input, {[&](const std::string& action) { events.push_back(Json{{"kind", "accepted"}, {"action", action}}); },
				[&](const reactions::Reply& reply) {
					if (reply.text.find("連合のタスク台帳に積みました") == 0 || reply.text.find("タスクを配るプロジェクトを決められません") == 0) ledger.push_back(reply.text);
					else events.push_back(Json{{"kind", "reply"}, {"action", reply.action}, {"ok", reply.ok}, {"text", reply.text}});
				}});
			auto expected = step.at("events");
			//自由な指示の割り当ては、TS 版は場所を持たない (C++ 版はスレッドのプロジェクトへ配る)。プロジェクトの分からない物は積まない
			std::size_t orders = 0;
			for (auto it = expected.begin(); it != expected.end();) {
				if (it->at("kind") != Json("order")) {
					++it;
					continue;
				}
				++orders;
				if (it->at("cwd").is_null()) it->at("cwd") = "/w/concordia";
				it = input.project ? std::next(it) : expected.erase(it);
			}
			LAPILLI_CHECK(same(events, expected, name + " " + input.emoji));
			LAPILLI_CHECK_EQ(ledger.size(), orders);
		}
	}
}

LAPILLI_TEST("Revisor の一覧は長さを 1750 字に収め、失敗でも理由を返す") {
	reactions::PrList list{true, std::string(3000, 'x'), ""};
	bool broken = false;
	reactions::Ports ports;
	ports.enabled = [] { return true; };
	ports.entries = [] { return Json::array(); };
	ports.overrides = ports.policies = [] { return Json::object(); };
	std::int64_t now = 0;
	ports.now_ms = [&] { return now += 600000; };
	ports.list_prs = [&](const std::optional<std::string>& project) {
		LAPILLI_CHECK(project == std::optional<std::string>("Cc"));
		if (broken) throw std::runtime_error("secret path");
		return list;
	};
	reactions::Runner runner(std::move(ports));
	const auto ask = [&] {
		reactions::Reply got;
		runner.handle({"m", "📋", "u1", "", "a", "Cc", false}, {[](const std::string&) {}, [&](const reactions::Reply& reply) { got = reply; }});
		return got;
	};
	const auto shown = ask();
	LAPILLI_CHECK(shown.ok);
	LAPILLI_CHECK_EQ(lapilli::text::js_length(shown.text), std::size_t{1750});
	LAPILLI_CHECK(shown.text.ends_with("\n…(truncated)\n実行者: <@u1>"));
	list = {false, "", "Revisor が無い"};
	LAPILLI_CHECK_EQ(ask().text, std::string("Revisor local PR 一覧を出せませんでした — Revisor が無い\n実行者: <@u1>"));
	broken = true;
	LAPILLI_CHECK_EQ(ask().text, std::string("Revisor local PR 一覧を出せませんでした — 一覧処理中にエラーが発生しました\n実行者: <@u1>"));
}

LAPILLI_TEST("依頼窓口とセッションのスレッドだけで受け、台帳に外からの入力として積み、反応を記録する") {
	Files files;
	files.tables->transaction([](settings::ConfigOps& ops) { reactions::set_enabled(ops, true); });
	files.write("root/.claude/custom-reaction-workflows.json", R"([{"kind":"skill","emoji":"🏗️","skill":"impl","mode":"inject","action":"start-impl"}])");
	auto db = files.temp.open();
	projects::ensure_project_codes_schema(db);
	desk::ensure_desk_schema(db);
	db.exec("INSERT INTO desk_requests(id, request_key, origin, requester, provider, body, state, discord_thread_id, created_at, updated_at, project_code) VALUES ('d1', 'k', 'discord', 'u', 'claude', 'b', 'running', 'desk-thread', 1, 1, 'Cc');"
			"CREATE TABLE discord_session_channels(session_id TEXT, channel_id TEXT, channel_kind TEXT, status TEXT, ts INTEGER);"
			"CREATE TABLE sessions(id TEXT, repo_path TEXT);"
			"INSERT INTO discord_session_channels VALUES ('s0', 'sess-thread', 'thread', 'ended', 9), ('s1', 'sess-thread', 'thread', 'active', 1), ('s1', 'plain', 'channel', 'active', 1);"
			"INSERT INTO sessions VALUES ('s0', '/w/none'), ('s1', '/w/concordia');"
			"CREATE TABLE discord_message_map(discord_message_id TEXT, chat_message_id INTEGER, ts INTEGER); INSERT INTO discord_message_map VALUES ('m1', 42, 1);");
	projects::ProjectCodesRepository projects(files.temp.open());
	projects.register_project({"Cc", "Concordia", "/w/concordia", std::nullopt, "test"}, 1);

	int ids = 0;
	federation::TaskLedgerDeps ledger_deps;
	ledger_deps.send = [](const std::string&, const federation::Frame&) { return false; };
	ledger_deps.now = [] { return std::int64_t{1}; };
	ledger_deps.new_id = [&ids](std::string_view prefix) { return std::string(prefix) + "-" + std::to_string(++ids); };
	federation::TaskLedger ledger(std::move(ledger_deps));
	Json sent = Json::array();
	const notify::Fetch fetch = [&](const lapilli::http::ClientRequest& request) {
		lapilli::http::ClientResponse response;
		response.status = 200;
		if (request.method == "POST") {
			sent.push_back(Json{{"url", request.url}, {"body", lapilli::json::parse(request.body)}});
			response.body = "{}";
		} else {
			response.body = R"({"id":"m1","content":"作って","author":{"username":"neco"}})";
		}
		return response;
	};
	app::ReactionRuntimeDeps deps;
	deps.open_db = [&files] { return files.temp.open(); };
	deps.enabled = true;
	deps.config = files.tables.get();
	deps.env = &files.env;
	deps.workspace_root = [&files] { return files.root(); };
	deps.catalog = files.catalog.get();
	deps.projects = &projects;
	deps.ledger = &ledger;
	deps.allowed = [](const std::string& user, staff::StaffCapability) { return user == "owner"; };
	deps.guild.emplace(std::make_shared<const notify::DiscordRest>(notify::DiscordRestConfig{.api_base = "http://discord.test", .token = "t"}, fetch), "g1");
	deps.log = [](const std::string&) {};
	app::ReactionRuntime runtime(std::move(deps));
	const auto event = [](const std::string& channel, const std::string& message, const std::string& user, const std::string& emoji) {
		return Json{{"guild_id", "g1"}, {"channel_id", channel}, {"message_id", message}, {"user_id", user}, {"emoji", Json{{"id", nullptr}, {"name", emoji}}}};
	};
	const auto count = [&] {
		auto stmt = db.prepare("SELECT COUNT(*) FROM chat_message_reactions WHERE message_id = 42 AND kind = 'raw:🏗️'");
		return stmt.first([](const lapilli::sqlite::Statement& s) { return s.column_int64(0); }).value_or(-1);
	};

	runtime.process(true, event("general", "m1", "owner", "🏗️"));	//ほかの場所は記録だけ
	runtime.process(true, event("plain", "m1", "owner", "🏗️"));
	runtime.process(true, event("desk-thread", "m1", "someone", "🏗️"));	//持ち主でない
	LAPILLI_CHECK_EQ(ledger.list().size(), std::size_t{0});
	LAPILLI_CHECK(sent.empty());
	LAPILLI_CHECK_EQ(count(), std::int64_t{2});
	runtime.process(false, event("general", "m1", "owner", "🏗️"));
	LAPILLI_CHECK_EQ(count(), std::int64_t{1});

	runtime.process(true, event("desk-thread", "m2", "owner", "🏗️"));
	runtime.process(true, event("sess-thread", "m3", "owner", "🏗️"));
	const auto tasks = ledger.list();
	LAPILLI_CHECK_EQ(tasks.size(), std::size_t{2});
	for (const auto& task : tasks) {
		LAPILLI_CHECK_EQ(task.project, std::string("Cc"));
		LAPILLI_CHECK(task.untrusted_input);
	}
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{4});
	LAPILLI_CHECK_EQ(sent.at(0).at("body").at("message_reference").at("message_id").get<std::string>(), std::string("m2"));
	LAPILLI_CHECK_EQ(sent.at(0).at("body").at("embeds").at(0).at("title").get<std::string>(), std::string("🏗️ 実装着手 を受け付けました"));
	LAPILLI_CHECK(sent.at(1).at("body").at("embeds").at(0).at("description").get<std::string>().find(tasks[0].task_id) != std::string::npos ||
		sent.at(1).at("body").at("embeds").at(0).at("description").get<std::string>().find(tasks[1].task_id) != std::string::npos);

	//Bot の反応・よそのサーバーは見ない
	auto own = event("desk-thread", "m4", "owner", "🏗️");
	own["member"] = Json{{"user", Json{{"bot", true}}}};
	runtime.on_dispatch({"MESSAGE_REACTION_ADD", own});
	auto other = event("desk-thread", "m5", "owner", "🏗️");
	other["guild_id"] = "g2";
	runtime.on_dispatch({"MESSAGE_REACTION_ADD", other});
	runtime.on_dispatch({"MESSAGE_REACTION_ADD", event("desk-thread", "m6", "owner", "🏗️")});
	runtime.stop();
	LAPILLI_CHECK_EQ(ledger.list().size(), std::size_t{3});

	LAPILLI_CHECK(same(table_shape(db, "chat_message_reactions"), data().at("columns"), "chat_message_reactions"));
}
