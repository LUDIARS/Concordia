// Domain: ana-engine
// 運営エンジンの設定: 既定は閉じる・必須と形の検査・秘密を書かせない・別の DB。
#include "ana/surface_bench.hpp"
#include "ana/wire_peer.hpp"
#include "session_runs_support.hpp"
#include "support/test_paths.hpp"

#include <fstream>

using namespace concordia;
using namespace concordia::ana;
using namespace concordia::ana::test;

namespace {

const std::string kExample = std::string(CONCORDIA_ANA_FIXTURE_DIR) + "/surface-config.json";

struct Setup {
	TempDir dir;
	std::map<std::string, std::string> secrets;
	concordia::config::MapEnv env{{{"CONCORDIA_ANA", "1"}, {"CONCORDIA_ANA_TENANT", "t1"}, {"CONCORDIA_DB_PATH", dir.file("cc.db")}, {"CONCORDIA_ANA_DB_PATH", dir.file("ana.db")}}};

	Checked<std::optional<surface::Config>> read() {
		return surface::read_config(env, [this](std::string_view name) -> std::optional<std::string> {
			const auto node = secrets.extract(std::string(name));
			return node ? std::optional(node.mapped()) : std::nullopt;
		});
	}
	void write(const std::string& name, const std::string& text) const { std::ofstream(dir.file(name), std::ios::binary) << text; }
	void use(const Json& document) {
		write("config.json", document.dump());
		env.set("CONCORDIA_ANA_CONFIG", dir.file("config.json"));
	}
	//断られた理由の全文
	std::string refusal(const Json& document) {
		use(document);
		const auto config = read();
		LAPILLI_CHECK(!config.has_value());
		return config.error().text();
	}
};

Json example() {
	auto out = fixture("surface-config");
	out["flows"] = Json::array();	//フローの道は、この JSON のある所から見る
	return out;
}

} // namespace

LAPILLI_TEST("closed unless opened by the flag") {
	concordia::config::MapEnv env;
	const auto none = [](std::string_view) { return std::optional<std::string>(); };
	LAPILLI_CHECK(!surface::read_config(env, none).value());
	env.set("CONCORDIA_ANA_TENANT", "壊れた値でも、閉じていれば見ない");
	env.set("CONCORDIA_ANA", "0");
	LAPILLI_CHECK(!surface::read_config(env, none).value());
	env.set("CONCORDIA_ANA", "true");
	LAPILLI_CHECK(!surface::read_config(env, none).has_value());
}

LAPILLI_TEST("the example is read whole") {
	Setup s;
	s.env.set("CONCORDIA_ANA_CONFIG", kExample);
	const auto config = s.read().value().value();
	LAPILLI_CHECK_EQ(config.tenant, std::string("t1"));
	LAPILLI_CHECK(!config.public_host && !config.db_create && !config.wire);
	LAPILLI_CHECK_EQ(config.flows.size(), std::size_t{2});
	LAPILLI_CHECK(config.revisor_projects == std::set<std::string>{"demo"});
	LAPILLI_CHECK(config.nexus_projects.empty());
	LAPILLI_CHECK(config.has_role("owner-1", "operator", "demo"));
	LAPILLI_CHECK(!config.has_role("owner-1", "operator", "other"));
	LAPILLI_CHECK(!config.has_role("reviewer-1", "operator", "demo"));
	LAPILLI_CHECK(config.target("demo", "demo-main") != nullptr);
	LAPILLI_CHECK(config.target("other", "demo-main") == nullptr);
}

LAPILLI_TEST("without a document nobody may do anything") {
	Setup s;
	const auto config = s.read().value().value();
	LAPILLI_CHECK(config.roles.empty() && config.flows.empty() && config.targets.empty() && !config.wire);
}

LAPILLI_TEST("tenant and a separate database are required") {
	for (const char* missing : {"CONCORDIA_ANA_TENANT", "CONCORDIA_ANA_DB_PATH"}) {
		Setup s;
		s.env.set(missing, "");
		LAPILLI_CHECK_EQ(s.read().error().path, std::string(missing));
	}
	Setup s;
	s.env.set("CONCORDIA_ANA_DB_PATH", s.dir.file("sub/../cc.db"));	//まだ無いファイルでも道で分かる
	LAPILLI_CHECK_EQ(s.read().error().path, std::string("CONCORDIA_ANA_DB_PATH"));
	s.write("cc.db", "");
	std::filesystem::create_hard_link(s.dir.file("cc.db"), s.dir.file("linked.db"));
	s.env.set("CONCORDIA_ANA_DB_PATH", s.dir.file("linked.db"));
	LAPILLI_CHECK(!s.read().has_value());
}

LAPILLI_TEST("unknown keys and wrong shapes are refused with a place") {
	Setup s;
	const auto refused = [&s](const char* pointer, Json value, const std::string& place) {
		auto document = example();
		document[nlohmann::ordered_json::json_pointer(pointer)] = std::move(value);
		const auto why = s.refusal(document);
		if (why.contains(place)) return true;
		throw lapilli::test::Failure(why);
	};
	LAPILLI_CHECK(refused("/extra", 1, "config"));
	LAPILLI_CHECK(refused("/publicHost", "yes", "config.publicHost"));
	LAPILLI_CHECK(refused("/roles/0/role", "x", "config.roles[0]"));
	LAPILLI_CHECK(refused("/roles/1/projects", Json::array(), "config.roles[1].projects"));
	LAPILLI_CHECK(refused("/providers/actio", Json::object(), "config.providers"));
	LAPILLI_CHECK(refused("/targets/0/remoteRef", "main", "config.targets[0].remoteRef"));
	LAPILLI_CHECK(refused("/targets/0/repo", "demo", "config.targets[0].repo"));
	LAPILLI_CHECK(refused("/targets/1", example()["targets"][0], "config.targets[1].targetId"));
	LAPILLI_CHECK(refused("/flows/0", "nothing.json", "config.flows[0]"));
	s.write("broken.json", "{");
	LAPILLI_CHECK(refused("/flows/0", "broken.json", "config.flows[0]"));
	s.write("flow.json", fixture("surface-flow-approve").dump());
	LAPILLI_CHECK(refused("/flows", Json::array({"flow.json", "flow.json"}), "config.flows[1]"));
}

LAPILLI_TEST("credentials in a url are refused and not repeated") {
	Setup s;
	for (const char* url : {"https://user:hunter2@github.example/example/demo.git", "https://hunter2@github.example/example/demo.git", "ssh://git:hunter2@github.example/example/demo.git",
			 "file:///srv/hunter2/example/demo.git"}) {
		auto document = example();
		document["targets"][0]["url"] = url;
		const auto why = s.refusal(document);
		LAPILLI_CHECK(why.contains("config.targets[0].url"));
		LAPILLI_CHECK(!why.contains("hunter2"));
	}
	for (const char* url : {"ssh://git@github.example/example/demo.git", "git@github.example:example/demo.git"}) {
		auto document = example();
		document["targets"][0]["url"] = url;
		s.use(document);
		LAPILLI_CHECK(s.read().has_value());
	}
}

LAPILLI_TEST("the tls key comes only from the named variable") {
	Setup s;
	const auto identity = make_identity("cc");
	s.write("cc.pem", identity.certificate_pem);
	auto document = example();
	document["wire"] = {{"maxFrameBytes", 65536}, {"identity", {{"certificateFile", "cc.pem"}, {"privateKeyEnv", "CONCORDIA_ANA_TLS_KEY"}}},
		{"peers", Json::array({{{"service", "conflux"}, {"host", "127.0.0.1"}, {"port", 45999}, {"keys", {key_of(identity)}}, {"subjects", {"build.record.read"}}, {"projects", {"demo"}}, {"durableLedger", true}}})}};
	LAPILLI_CHECK(s.refusal(document).contains("CONCORDIA_ANA_TLS_KEY"));
	s.secrets["CONCORDIA_ANA_TLS_KEY"] = identity.private_key_pem;
	const auto config = s.read().value().value();
	LAPILLI_CHECK(config.wire->identity.private_key_pem == identity.private_key_pem);
	LAPILLI_CHECK_EQ(config.wire->peers.at(0).port, std::uint16_t{45999});
	LAPILLI_CHECK_EQ(config.wire->registry.alpn, std::string(wire::kAlpn));
	LAPILLI_CHECK_EQ(config.wire->registry.max_frame_bytes, 65536u);
	LAPILLI_CHECK(!config.wire->listen);
	LAPILLI_CHECK(s.secrets.empty());

	auto written = document;
	written["wire"]["identity"]["privateKeyEnv"] = "-----BEGIN PRIVATE KEY-----";
	LAPILLI_CHECK(!s.refusal(written).contains("BEGIN"));
	const auto refused = [&s, &document, &identity](const char* pointer, const Json& value, const std::string& place) {
		auto changed = document;
		const nlohmann::ordered_json::json_pointer at(pointer);
		if (value.is_null()) changed[at.parent_pointer()].erase(at.back());
		else changed[at] = value;
		s.secrets["CONCORDIA_ANA_TLS_KEY"] = identity.private_key_pem;
		return s.refusal(changed).contains(place);
	};
	//port はサービスごとに決まるので、書かなければ補わない
	LAPILLI_CHECK(refused("/wire/peers/0/port", nullptr, "peers[0].port"));
	LAPILLI_CHECK(refused("/wire/peers/0/port", 65536, "peers[0].port"));
	LAPILLI_CHECK(refused("/wire/listen", Json{{"address", "127.0.0.1"}}, "wire.listen.port"));
	LAPILLI_CHECK(refused("/wire/maxFrameBytes", nullptr, "wire.maxFrameBytes"));
	LAPILLI_CHECK(refused("/wire/maxFrameBytes", 1023, "wire.maxFrameBytes"));
	LAPILLI_CHECK(refused("/wire/maxFrameBytes", (16 << 20) + 1, "wire.maxFrameBytes"));
	//番号と ALPN は設定で変えられない
	LAPILLI_CHECK(refused("/wire/registry", Json{{"alpn", "other/1"}}, "config.wire"));
	auto inbuilt = document;
	inbuilt["wire"]["peers"][0]["service"] = "revisor";
	s.secrets["CONCORDIA_ANA_TLS_KEY"] = identity.private_key_pem;
	LAPILLI_CHECK(s.refusal(inbuilt).contains("peers[0].service"));
}

LAPILLI_TEST("an outside agent is asked only where the file names it") {
	Setup s;
	const auto tasks = [](Json more) {
		Json value = {{"projects", {"demo"}}, {"agents", {"dots"}}, {"maxPerDay", 4}};
		value.update(more);
		return Json{{"providers", {{"agentTasks", value}}}};
	};
	LAPILLI_CHECK(surface::Config{}.task_projects.empty() && !surface::Config{}.unattended_tasks);
	s.use(tasks(Json::object()));
	const auto config = s.read().value().value();
	LAPILLI_CHECK(config.task_projects == std::set<std::string>{"demo"});
	LAPILLI_CHECK(config.task_rules.agents == std::set<std::string>{"dots"});
	LAPILLI_CHECK_EQ(config.task_rules.max_per_day, 4);
	LAPILLI_CHECK(!config.unattended_tasks && config.task_owner.empty());	//見えるようにしただけでは、頼みは開かない
	s.use(tasks({{"unattended", true}, {"owner", "person-1"}}));
	LAPILLI_CHECK(s.read().value()->unattended_tasks);
	LAPILLI_CHECK_EQ(s.read().value()->task_owner, std::string("person-1"));
	LAPILLI_CHECK(s.refusal(tasks({{"projects", {"*"}}})).contains("agentTasks.projects"));
	LAPILLI_CHECK(s.refusal(tasks({{"agents", {"unknown-agent"}}})).contains("agentTasks.agents"));
	LAPILLI_CHECK(s.refusal(tasks({{"agents", Json::array()}})).contains("agentTasks.agents"));
	LAPILLI_CHECK(s.refusal(tasks({{"maxPerDay", 0}})).contains("agentTasks.maxPerDay"));
	LAPILLI_CHECK(s.refusal(tasks({{"maxPerDay", 101}})).contains("agentTasks.maxPerDay"));
	LAPILLI_CHECK(s.refusal(tasks({{"unattended", "yes"}})).contains("agentTasks.unattended"));
	LAPILLI_CHECK(s.refusal({{"providers", {{"agentTasks", {{"projects", {"demo"}}, {"agents", {"dots"}}}}}}}).contains("maxPerDay"));	//上限は必ず書く
}

LAPILLI_TEST("what the workflow screen may do is written in the file") {
	Setup s;
	s.use({{"workflows", {{"projects", {"demo"}}, {"schedules", true}}}, {"providers", {{"sessionRuns", {{"projects", {"demo"}}}}}}});
	const auto config = s.read().value().value();
	LAPILLI_CHECK(config.workflow_projects == std::set<std::string>{"demo"});
	LAPILLI_CHECK(config.workflow_schedules && !surface::Config{}.workflow_schedules);
	LAPILLI_CHECK(config.job_projects == std::set<std::string>{"demo"});
	LAPILLI_CHECK(!config.unattended_jobs);	//見えるようにしただけでは、確認なしの起動は開かない
	const auto jobs = [](Json projects, Json unattended) { return Json{{"providers", {{"sessionRuns", {{"projects", std::move(projects)}, {"unattended", std::move(unattended)}}}}}}; };
	s.use(jobs({"demo"}, true));
	LAPILLI_CHECK(s.read().value()->unattended_jobs && s.read().value()->job_owner.empty());
	s.use({{"providers", {{"sessionRuns", {{"projects", {"demo"}}, {"owner", "person-1"}}}}}});
	LAPILLI_CHECK_EQ(s.read().value()->job_owner, std::string("person-1"));
	LAPILLI_CHECK(s.refusal(jobs({"*"}, true)).contains("sessionRuns.projects"));	//範囲は名前で書く
	LAPILLI_CHECK(s.refusal(jobs({"demo"}, "yes")).contains("sessionRuns.unattended"));
	LAPILLI_CHECK(s.refusal({{"providers", {{"revisor", {{"projects", {"demo"}}, {"unattended", true}}}}}}).contains("unattended"));	//ほかの書込は開かない
	s.use(Json::object());
	LAPILLI_CHECK(s.read().value()->workflow_projects.empty());
	LAPILLI_CHECK(s.refusal({{"workflows", {{"projects", Json::array()}}}}).contains("workflows.projects"));
	LAPILLI_CHECK(s.refusal({{"workflows", {{"projects", {"*"}}}}}).contains("workflows.projects"));	//全部のプロジェクトには開けない
	//必ず通す検査は、決まりと、検査に使うワークフローの中身を起動のときに読む
	s.write("rule.json", fixture("gates/implementation").dump());
	s.write("sheet.json", fixture("sheets/revisor-delegation").dump());
	const Json gate = {{"project", "demo"}, {"policy", "rule.json"}, {"sheet", "sheet.json"}};
	s.use({{"workflows", {{"projects", {"demo"}}, {"gates", {gate}}}}});
	LAPILLI_CHECK_EQ(s.read().value()->gates.size(), std::size_t{1});
	LAPILLI_CHECK(s.refusal({{"workflows", {{"projects", {"other"}}, {"gates", {gate}}}}}).contains("gates[0].project"));
	LAPILLI_CHECK(s.refusal({{"workflows", {{"projects", {"demo"}}, {"gates", {gate, gate}}}}}).contains("gates[1].policy"));
	auto loose = fixture("gates/implementation");
	loose["merge"] = true;
	s.write("rule.json", loose.dump());
	LAPILLI_CHECK(s.refusal({{"workflows", {{"projects", {"demo"}}, {"gates", {gate}}}}}).contains("merge"));
	//実行の台帳を動かしていなければ、黙って外さずに起動を断る
	std::string why;
	try {
		SurfaceBench bench([](surface::Config& c, surface::RuntimeDeps&) { c.job_projects = {"p1"}; });
	} catch (const std::exception& error) {
		why = error.what();
	}
	LAPILLI_CHECK(why.contains("CONCORDIA_SESSION_RUNS"));
	//持ち主が決まらない・食い違うままでは、確認なしの起動を開かない
	const auto opened = [](const std::string& mode_owner, const std::string& named) -> std::string {
		concordia::test::RunWorld world;
		try {
			SurfaceBench bench([&](surface::Config& c, surface::RuntimeDeps& deps) {
				c.job_projects = {"p1"};
				c.unattended_jobs = true;
				c.job_owner = named;
				deps.owner = mode_owner;
				deps.jobs = world.ledger.get();
			});
		} catch (const std::exception& error) {
			return error.what();
		}
		return {};
	};
	LAPILLI_CHECK(opened("", "").contains("sessionRuns.owner"));
	LAPILLI_CHECK(opened("owner-1", "someone-else").contains("sessionRuns.owner"));
	LAPILLI_CHECK_EQ(opened("", "owner-1"), std::string());
	LAPILLI_CHECK_EQ(opened("owner-1", ""), std::string());
}

LAPILLI_TEST("a wire peer is listed but nothing is sent to it") {
	const auto identity = make_identity("cc");
	SurfaceBench b([&identity](surface::Config& config, surface::RuntimeDeps& deps) {
		deps.providers.clear();
		config.wire = surface::WireConfig{.registry = wire::assigned_registry(65536), .identity = identity, .listen = surface::WireListen{"127.0.0.1", 0},
			.peers = {{"conflux", "127.0.0.1", 1, {key_of(identity)}, {"build.record.read"}, {"p1"}, false}}};
	});
	b.runtime->start();
	b.runtime->stop();
	b.runtime->stop();	//重ねて呼べる
	const auto services = b.runtime->services();
	LAPILLI_CHECK_EQ(services.size(), std::size_t{1});
	LAPILLI_CHECK(services[0].note.contains("資格を発行する口が無い"));
	LAPILLI_CHECK(!services[0].view.catalog && !services[0].writes_open);
}

LAPILLI_TEST("a second process does not take the ledger before it starts") {
	SurfaceBench b;
	{
		const surface::Runtime waiting(surface_config(b.dir.file("ana.db")), {});	//待ち受けに失敗した 2 つ目の Cc
	}
	LAPILLI_CHECK_EQ(b.start("release-check").status == RunStatus::waiting_person, true);
}

LAPILLI_TEST("agent runs need the task ledger") {
	bool refused = false;
	try {
		const SurfaceBench b([](surface::Config& config, surface::RuntimeDeps&) { config.nexus_projects = {"p1"}; });
	} catch (const std::runtime_error& e) {
		refused = std::string(e.what()).contains("CONCORDIA_FEDERATION_LISTEN");
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("the shipped example config is read whole and stays closed by default") {
	Setup s;
	s.env.set("CONCORDIA_ANA_CONFIG", std::string(CONCORDIA_ANA_FIXTURE_DIR) + "/../../../examples/ana-config.example.json");
	const auto config = s.read().value().value();
	LAPILLI_CHECK(config.workflow_projects == std::set<std::string>{"my-app"});
	LAPILLI_CHECK(!config.workflow_schedules && !config.unattended_jobs && !config.unattended_tasks);
	LAPILLI_CHECK(config.job_projects == std::set<std::string>{"my-app"});
	LAPILLI_CHECK(config.task_rules.agents == std::set<std::string>{"dots"});
}

LAPILLI_TEST("schedules and unattended do not open with an empty scope") {
	Setup s;
	auto document = example();
	document["workflows"] = Json{{"projects", Json::array()}, {"schedules", true}};
	LAPILLI_CHECK(s.refusal(document).contains("projects"));
	document = example();
	document["providers"] = Json{{"sessionRuns", Json{{"projects", Json::array()}, {"unattended", true}}}};
	LAPILLI_CHECK(s.refusal(document).contains("projects"));
	document = example();
	document["providers"] = Json{{"agentTasks", Json{{"projects", Json::array({"demo"})}, {"agents", Json::array()}, {"maxPerDay", 6}, {"unattended", true}}}};
	LAPILLI_CHECK(s.refusal(document).contains("agents"));
	//範囲の欄は、閉じていても空では書けない (開いたつもりの空設定を作らせない)
	document = example();
	document["workflows"] = Json{{"projects", Json::array()}, {"schedules", false}};
	LAPILLI_CHECK(s.refusal(document).contains("projects"));
}
