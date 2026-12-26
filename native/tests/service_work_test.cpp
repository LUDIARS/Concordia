// Domain: governance
// 確認・配備・/ex-run・/ex-reboot を、途中で Concordia が再起動しても続けられる仕事 (excubitor/service_work.hpp) として頼む動き。
// 仕事の口は試験の台本で答える。C++ 版だけにある (TS 版は HTTP の口だけ)。HTTP の口のときの動きは release_confirm・checkout_deploy の試験にある。
#include "deploy/checkout_deploy.hpp"
#include "excubitor/service_work.hpp"
#include "notify/release_commands.hpp"
#include "release/confirm.hpp"
#include "release/confirm_runs.hpp"
#include "shared/text.hpp"

#include <lapilli/test/check.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <vector>

using namespace concordia;
using excubitor::ServiceAction;
using excubitor::WorkEnd;
using excubitor::WorkResult;
using lapilli::Json;
namespace fs = std::filesystem;

namespace {

//控えは、作り直した部品にも渡せるように外に持つ
struct FakeWork final : excubitor::ServiceWork {
	std::map<std::string, WorkResult> script;	//段 → 結論。無ければ成功
	std::vector<excubitor::Work> works;
	std::vector<std::string> asked;	//"段 操作 サービス [built]"
	std::map<std::string, WorkResult> kept;	//仕事/段 → 終わった結論
	int opened = 0;

	std::string open(const std::string& kind, const Json& input) override {
		works.push_back({"w" + std::to_string(++opened), kind, input, false});
		return works.back().id;
	}
	WorkResult operate(const std::string& work, const excubitor::WorkStep& step) override {
		if (const auto done = kept.find(work + "/" + step.step); done != kept.end()) return done->second;
		const auto found = script.find(step.step);
		auto result = found == script.end() ? WorkResult{WorkEnd::succeeded, "started", {}, {}} : found->second;
		if (result.end != WorkEnd::stopped) kept[work + "/" + step.step] = result;
		asked.push_back(step.step + " " + excubitor::service_action_name(step.action) + " " + step.code + (step.built ? " built" : ""));
		for (auto& item : works) item.touched = item.touched || item.id == work;
		return result;
	}
	void close(const std::string& work) override {
		std::erase_if(works, [&work](const excubitor::Work& item) { return item.id == work; });
	}
	std::vector<excubitor::Work> pending() override { return works; }

	std::string log() {
		std::string out;
		for (const auto& line : std::exchange(asked, {})) out += (out.empty() ? "" : " | ") + line;
		return out;
	}
};

WorkResult ended(WorkEnd end, const std::string& reason = {}) { return {end, {}, reason, {}}; }

struct Folder {
	fs::path path = fs::temp_directory_path() / ("cc-work-" + shared::random_uuid());
	Folder() {
		for (const char* clone : {"Demo", "develop/Demo"}) fs::create_directories(path / clone / ".git");
	}
	~Folder() {
		std::error_code ignored;
		fs::remove_all(path, ignored);
	}
	void with_build() const { std::ofstream(path / "develop/Demo/package.json") << R"({"scripts":{"build":"x"}})"; }
};

const std::string kSha(40, 'd');

struct Confirm {
	Folder folder;
	FakeWork work;
	std::optional<bool> running;
	std::vector<std::string> completed;
	release::ConfirmRunsRepository repo{open(), [] { return std::int64_t{1000}; }, nullptr};
	release::ConfirmService service{deps()};

	static lapilli::sqlite::Database open() {
		auto db = lapilli::sqlite::Database::open(":memory:", {.create = true});
		release::ensure_confirm_schema(db);
		return db;
	}
	release::ConfirmServiceDeps deps() {
		release::ConfirmServiceDeps out;
		out.repo = &repo;
		out.work = &work;
		out.control = [](const std::string&, ServiceAction) -> excubitor::ControlResult { throw std::runtime_error("HTTP の口は使わない"); };
		out.is_running = [this](const std::string&) { return running; };
		out.is_alive = [](const std::string&, std::int64_t) -> std::optional<bool> { throw std::runtime_error("死活は待たない"); };
		out.sleep = [](std::chrono::milliseconds) { throw std::runtime_error("待たない"); };
		out.git = [](const std::string&, const std::vector<std::string>& args) {
			return release::GitResult{true, args.front() == "rev-parse" ? kSha : "", std::nullopt};
		};
		out.npm = [](const std::string&, const std::vector<std::string>&, std::chrono::milliseconds) {};
		out.workspace_roots = [this] { return std::vector<std::string>{folder.path.string()}; };
		out.complete_task = [this](const std::string&, const std::string& reference) { completed.push_back(reference); };
		return out;
	}
	void queue(std::int64_t number) {
		release::CreateConfirmRunInput input;
		input.repo_origin = "Ars/Demo";
		input.repo_name = "Demo";
		input.service_code = "demo";
		input.pr_number = number;
		input.pr_title = "変更";
		const auto created = repo.create_if_absent(input);
		repo.set_actio_task_reference(created.row.id, "actio:t" + std::to_string(number));
	}
	std::string status(std::size_t index = 0) { return repo.list_open().at(index).status; }
};

} // namespace

LAPILLI_TEST("確認の開始は仕事で頼み、死活を自分では待たない。ビルドした版は二度ビルドさせない") {
	Confirm t;
	t.queue(1);
	auto result = t.service.start("demo", "admin");
	LAPILLI_CHECK(result.ok);
	LAPILLI_CHECK_EQ(t.work.log(), std::string("stop-main stop demo | start-develop start demo-develop"));
	LAPILLI_CHECK_EQ(t.status(), std::string("confirming"));
	LAPILLI_CHECK(t.work.pending().empty());
	t.folder.with_build();
	LAPILLI_CHECK(t.service.start("demo", "admin").ok);
	LAPILLI_CHECK_EQ(t.work.log(), std::string("stop-main stop demo | start-develop start demo-develop built"));
	result = t.service.ok("demo", "admin");
	LAPILLI_CHECK(result.ok);
	LAPILLI_CHECK_EQ(t.work.log(), std::string("stop-develop stop demo-develop | start-main start demo"));
	LAPILLI_CHECK(t.repo.list_open().empty());
	LAPILLI_CHECK_EQ(t.completed.size(), std::size_t{1});
}

LAPILLI_TEST("develop 版が使えると確かめられなければ main 版に戻す。相手の都合なら待ちのまま残す") {
	for (const auto& [end, status] : {std::pair{WorkEnd::failed, "failed"}, std::pair{WorkEnd::not_started, "pending"}, std::pair{WorkEnd::unknown, "pending"}}) {
		Confirm t;
		t.queue(1);
		t.work.script["start-develop"] = ended(end, "理由");
		t.running = true;	//動いて見えても、成功の答えが無ければ使えると決めない
		const auto result = t.service.start("demo", "admin");
		LAPILLI_CHECK(!result.ok);
		LAPILLI_CHECK_EQ(result.message, std::string("⚠️ develop 版の起動に失敗しました (main 版に戻しました): 理由"));
		LAPILLI_CHECK_EQ(t.work.log(),
			std::string("stop-main stop demo | start-develop start demo-develop | undo-develop stop demo-develop | restore-main start demo"));
		LAPILLI_CHECK_EQ(t.repo.list_open_for_service("demo").empty() ? std::string("failed") : t.status(), std::string(status));
		LAPILLI_CHECK(t.work.pending().empty());
	}
}

LAPILLI_TEST("main 版が止まったと確かめられなければ develop 版を起動しない。止まっていると読めれば進む") {
	Confirm t;
	t.queue(1);
	t.work.script["stop-main"] = ended(WorkEnd::unknown, "途切れた");
	auto result = t.service.start("demo", "admin");
	LAPILLI_CHECK_EQ(result.message, std::string("⚠️ main 版を止められませんでした (main 版は動いています): 途切れた"));
	LAPILLI_CHECK_EQ(t.work.log(), std::string("stop-main stop demo | keep-main start demo"));
	t.running = false;
	LAPILLI_CHECK(t.service.start("demo", "admin").ok);
}

LAPILLI_TEST("Concordia が止まるときは台帳を動かさず、次の起動で続きから終わらせる") {
	Confirm t;
	t.queue(1);
	t.work.script["start-develop"] = ended(WorkEnd::stopped);
	auto result = t.service.start("demo", "admin");
	LAPILLI_CHECK(result.stopped && !result.ok);
	LAPILLI_CHECK_EQ(t.status(), std::string("pending"));
	LAPILLI_CHECK_EQ(t.work.log(), std::string("stop-main stop demo | start-develop start demo-develop"));
	t.queue(2);	//再起動をまたぐ間に積まれた変更は、この版に入っていない
	t.work.script.clear();
	const auto pending = t.work.pending();
	LAPILLI_CHECK_EQ(pending.size(), std::size_t{1});
	const auto resumed = t.service.resume(pending[0]);
	LAPILLI_CHECK(resumed && resumed->result.ok);
	LAPILLI_CHECK_EQ(resumed->action + " " + resumed->service_code + " " + resumed->principal, std::string("start demo admin"));
	LAPILLI_CHECK_EQ(t.work.log(), std::string("start-develop start demo-develop"));
	LAPILLI_CHECK_EQ(t.status(0), std::string("confirming"));
	LAPILLI_CHECK_EQ(t.status(1), std::string("pending"));
	LAPILLI_CHECK(t.work.pending().empty());
}

LAPILLI_TEST("OK と NG の途中でも続きから終わらせる") {
	Confirm t;
	t.queue(1);
	LAPILLI_CHECK(t.service.start("demo", "admin").ok);
	t.work.log();
	t.work.script["restore-main"] = ended(WorkEnd::stopped);
	LAPILLI_CHECK(t.service.ng("demo", "だめ").stopped);
	LAPILLI_CHECK_EQ(t.status(), std::string("confirming"));
	t.work.script.clear();
	auto resumed = t.service.resume(t.work.pending().at(0));
	LAPILLI_CHECK(resumed->result.ok);
	LAPILLI_CHECK_EQ(t.repo.list_open().at(0).error.value_or(""), std::string("だめ"));
	LAPILLI_CHECK_EQ(t.status(), std::string("pending"));

	LAPILLI_CHECK(t.service.start("demo", "admin").ok);
	t.work.log();
	t.work.script["start-main"] = ended(WorkEnd::stopped);
	LAPILLI_CHECK(t.service.ok("demo", "boss").stopped);
	t.work.script.clear();
	const auto work = t.work.pending().at(0);
	resumed = t.service.resume(work);
	LAPILLI_CHECK(resumed->result.ok);
	LAPILLI_CHECK_EQ(resumed->principal, std::string("boss"));
	LAPILLI_CHECK_EQ(t.completed.size(), std::size_t{1});
	//台帳まで書いてから落ちた仕事は、もう何も動かさない
	t.work.log();
	LAPILLI_CHECK_EQ(t.service.resume(work)->result.message, std::string("demo: 確認の ok は終わっています"));
	LAPILLI_CHECK_EQ(t.work.log(), std::string());
}

LAPILLI_TEST("何も頼まないうちに落ちた確認は続けず、確認でない仕事には触らない") {
	Confirm t;
	t.queue(1);
	t.work.open(excubitor::kConfirmStartWork, Json{{"service", "demo"}, {"sha", kSha}, {"built", false}, {"principal", "admin"}});
	const auto resumed = t.service.resume(t.work.pending().at(0));
	LAPILLI_CHECK(!resumed->result.ok);
	LAPILLI_CHECK_EQ(t.work.log(), std::string());
	LAPILLI_CHECK(t.work.pending().empty());
	LAPILLI_CHECK(!t.service.resume({"x", excubitor::kExRunWork, Json::object(), true}));
}

LAPILLI_TEST("配備の再起動は仕事で頼み、止まる途中で抜けたら次の起動で結果が分かる") {
	Folder folder;
	FakeWork work;
	deploy::CheckoutDeployDeps deps;
	deps.resolve_service_code = [](const std::string&) { return std::string("demo"); };
	deps.workspace_roots = [&folder] { return std::vector<std::string>{folder.path.string()}; };
	deps.restart = [](const std::string&) -> deploy::RestartResult { throw std::runtime_error("HTTP の口は使わない"); };
	deps.build = [](const std::string&) { return release::BuildResult{true, true, std::nullopt}; };
	deps.work = &work;
	deploy::CheckoutDeployer deployer(deps);
	auto outcome = deployer.deploy({"Ars/Demo", "abc"});
	LAPILLI_CHECK_EQ(outcome.kind, std::string("deployed"));
	LAPILLI_CHECK_EQ(work.log(), std::string("restart restart demo built"));
	LAPILLI_CHECK(work.pending().empty());
	work.script["restart"] = ended(WorkEnd::failed, "ビルドに失敗しました");
	outcome = deployer.deploy({"Ars/Demo", "abd"});
	LAPILLI_CHECK_EQ(outcome.stage + ": " + outcome.detail, std::string("restart: ビルドに失敗しました"));
	work.script["restart"] = ended(WorkEnd::stopped);
	LAPILLI_CHECK_EQ(deployer.deploy({"Ars/Demo", "abe"}).kind, std::string("stopped"));
	work.script.clear();
	const auto resumed = deployer.resume(work.pending().at(0));
	LAPILLI_CHECK_EQ(resumed->outcome.kind, std::string("deployed"));
	LAPILLI_CHECK(resumed->outcome.built);
	LAPILLI_CHECK_EQ(*resumed->input.repository + "@" + *resumed->input.sha, std::string("Ars/Demo@abe"));
	LAPILLI_CHECK(work.pending().empty());
	LAPILLI_CHECK(!deployer.resume({"x", excubitor::kExRunWork, Json::object(), true}));
}

LAPILLI_TEST("/ex-reboot は部品ごとの段で頼み、途中で抜けた続きは残りだけを頼んで全部の結果を出す") {
	FakeWork work;
	notify::ExCommandPorts ports;
	ports.projects = [] {
		excubitor::Project project;
		project.project_code = "demo";
		project.project_name = "Demo";
		for (const char* code : {"concordia", "a", "b"}) project.components.push_back({code, code, "demo", {}, std::string("node"), std::string("running"), false, false});
		return std::vector<excubitor::Project>{project};
	};
	ports.control = [](const std::string&, ServiceAction) -> notify::ExControlResult { throw std::runtime_error("HTTP の口は使わない"); };
	ports.work = &work;
	work.script["target-2"] = ended(WorkEnd::failed, "起動に失敗しました");
	work.script["target-3"] = ended(WorkEnd::stopped);	//自分の再起動
	LAPILLI_CHECK_EQ(notify::ex_reply(ports, ServiceAction::restart, "demo", {}, "ch1"), std::string(excubitor::kWorkStoppedText));
	LAPILLI_CHECK_EQ(work.log(), std::string("target-1 restart a | target-2 restart b | target-3 restart concordia"));
	work.script.clear();
	const auto resumed = notify::resume_ex(ports, work.pending().at(0));
	LAPILLI_CHECK_EQ(resumed->channel_id, std::string("ch1"));
	LAPILLI_CHECK_EQ(resumed->text, std::string("Ex restart completed with 1 failure(s) for `demo`.\nOK `a`: started\nNG `b`: 起動に失敗しました\nOK `concordia`: started"));
	LAPILLI_CHECK_EQ(work.log(), std::string("target-3 restart concordia"));
	LAPILLI_CHECK(work.pending().empty());
	LAPILLI_CHECK(!notify::resume_ex(ports, {"x", excubitor::kConfirmOkWork, Json::object(), true}));
}
