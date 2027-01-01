// Isolated loopback test fixture for studio_ui.py and studio_live_ui.py. No production configuration.
#include "ana/agent_inbox.hpp"
#include "ana/surface/routes.hpp"
#include "ana/surface_bench.hpp"
#include "control_view/board.hpp"
#include "harness_ledger/ledger.hpp"
#include "session_runs_support.hpp"
#include "shared/iso_time.hpp"
#include "state_mirror/mirror.hpp"

#include <lapilli/http/server.hpp>

#include <chrono>
#include <iostream>
#include <thread>
#ifdef CONCORDIA_TEST_PROGRAMS
#include "ana/program_fixture.hpp"
#endif

using namespace concordia;
using namespace concordia::ana;

namespace {
int check() {
	std::string line;
	std::getline(std::cin, line);
	const auto input = lapilli::json::parse(line);
	std::vector<Catalog> catalogs;
	for (const auto& item : input.at("catalogs")) {
		const auto catalog = parse_catalog(item);
		if (!catalog) throw std::runtime_error(catalog.error().text());
		for (const auto& action : catalog->answers) {
			const auto& pin = input.at("pins").at(action.subject);
			if (pin.at("declRev") != catalog->decl_rev || pin.at("version") != action.version.text()) throw std::runtime_error(action.subject);
		}
		catalogs.push_back(*catalog);
	}
	const auto flow = parse_flow(input.at("flow"));
	if (!flow) throw std::runtime_error(flow.error().text());
	const auto errors = check_flow(*flow, [&](std::string_view subject) -> const Action* {
		for (const auto& catalog : catalogs) {
			if (const auto* found = catalog.action(subject)) return found;
		}
		return nullptr;
	});
	for (const auto& error : errors) std::cerr << error.text() << '\n';
	return errors.empty() ? 0 : 1;
}

//本物の実行の台帳と、偽の起動役・ランナー。予約された仕事を順に動かして、成功で終える
struct Jobs {
	concordia::test::RunWorld world;
	concordia::test::FakeProvider cloud;
	concordia::test::FakeLauncher launcher{world, cloud};
	std::jthread worker;

	Jobs() {
		world.ready();
		//文を受けて答えを置く仕事。動かすのは偽のランナーで、AI は呼ばない
		const auto answer = concordia::test::capture_operation({{"service", "claude-cloud"}, {"operation", "answer"}, {"inputKeys", {"previous", "task"}}});
		const auto made = world.human("workflows", concordia::test::workflow_form({{"id", "ask-words"}, {"name", "文で頼む"}, {"operations", Json::array({answer})}}));
		if (made.status != 200) throw std::runtime_error(made.body.dump());
	}
	void start() {
		worker = std::jthread([this](const std::stop_token& stop) {
			for (std::size_t done = 0; !stop.stop_requested(); std::this_thread::sleep_for(std::chrono::milliseconds(300))) {
				launcher.tick();
				for (; done < cloud.sessions.size(); ++done) {
					concordia::test::FakeRunner runner{world, cloud.sessions[done]};
					if (!runner.claim().empty()) continue;
					std::this_thread::sleep_for(std::chrono::milliseconds(700));
					Json more = Json::object();
					if (runner.work.at("input").contains("task")) {
						const std::string commit(40, static_cast<char>('a' + done % 6));
						more["evidence"] = {{"repository", "K/results"}, {"ref", "claude/run-1"}, {"commit", commit}, {"files", {{"ref", "claude/run-1-files"}, {"commit", commit}, {"count", 1}}}};
					}
					(void)runner.finish(more);
				}
			}
		});
	}
};

//取りに来て、決めた返事を返すだけの偽の dots。AI は動かさない。外へ開ける口と同じ物だけを使う
struct Dots {
	ana::test::AgentInbox inbox{[] { return shared::now_ms(); }};
	std::jthread worker;

	void start() {
		worker = std::jthread([this](const std::stop_token& stop) {
			for (; !stop.stop_requested(); std::this_thread::sleep_for(std::chrono::milliseconds(300))) {
				for (const auto& task : inbox.poll()) {
					const std::string id = task.at("id");
					(void)inbox.ack(id);
					std::this_thread::sleep_for(std::chrono::milliseconds(700));
					const bool writes = task.at("params").contains("previous");
					const Json detail = writes ? Json{{"title", "音は式で鳴らせ"}, {"article", "# 何が増えた？\n\n試しの記事です。<b>太字にはならない</b>\n\n# 明日できる事\n\n試しの文です。"}, {"sources", {"https://example.test/officina"}}, {"check", {"音の数が合っているか"}}}
											   : Json{{"from", "試しの始め"}, {"to", "試しの先頭"}, {"changes", Json::array({{{"title", "試しの変更"}, {"use", "試しの使い道"}}})}, {"unmerged", Json::array()}, {"unknown", Json::array()}};
					(void)inbox.result(id, detail, "done", writes ? "試しの記事を書いた" : "試しの変更が 1 件あった");
				}
			}
		});
	}
};

//管制ビューへ、子が送ったことにする状態と判定の記録。写しと台帳は本物で、送る側と時計だけが試験の物
struct Observed {
	ana::test::TempDir dir;
	std::atomic<std::int64_t> ahead = 0;	//先へ進めた時計
	std::atomic<bool> keeps = false;	//子の状態を受ける設定か
	std::function<std::int64_t()> now = [this] { return shared::now_ms() + ahead; };
	state_mirror::Mirror mirror{open("mirror.db"), now};
	harness_ledger::Ledger harness{open("harness.db"), {.assigned = [](const harness_ledger::AttemptKey&) { return true; }, .now_ms = now}};

	lapilli::sqlite::Database open(const std::string& name) const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return lapilli::sqlite::Database::open(dir.file(name), options);
	}
	Json board(const std::function<bool(const std::string&)>& ended) {
		if (!keeps) return control_view::board(nullptr, nullptr, now());
		return control_view::board(mirror.view(), harness.attempts({.ended = [&](const harness_ledger::AttemptKey& key) { return ended(key.workflow_run_id); }}), now());
	}
	//{ahead} 時計を進める、{envelope} 状態の封筒、{harness} 判定の束
	Json take(const Json& body) {
		keeps = true;
		if (body.contains("ahead")) ahead = body.at("ahead").get<std::int64_t>();
		if (body.contains("envelope")) {
			const auto& envelope = body.at("envelope");
			return mirror.receive({envelope.at("environmentId").get<std::string>(), envelope.at("workerId").get<std::string>(), 1}, envelope.dump());
		}
		return body.contains("harness") ? harness.take(body.at("harness").at("workerId").get<std::string>(), body.at("harness").dump()).body : Json::object();
	}
};
} // namespace

int main(int argc, char* argv[]) try {
	if (argc == 2 && std::string_view(argv[1]) == "--check") return check();
	//--live: 画面からの登録を開き、本物のエンジンの糸を回す。提供者は合成のまま
	const bool live = argc == 2 && std::string_view(argv[1]) == "--live";
	if (argc != 1 && !live) return 2;
	Jobs jobs;
	Dots dots;
	Observed observed;
#ifdef CONCORDIA_TEST_PROGRAMS
	ana::test::Directory directory;
#endif
	ana::test::SurfaceBench bench([&](surface::Config& config, surface::RuntimeDeps& deps) {
		if (!live) return;
#ifdef CONCORDIA_TEST_PROGRAMS
		ana::test::add_program_fixture(deps, directory);
		config.gates = {{"p1", ana::test::fixture("gates/implementation"), ana::test::fixture("sheets/revisor-delegation").at("definition")}};
#endif
		config.workflow_projects = {"p1"};
		config.workflow_schedules = true;
		config.job_projects = {"p1"};
		config.unattended_jobs = true;
		config.task_projects = {"p1"};
		config.task_rules = {{"dots"}, 100};
		config.unattended_tasks = true;
		deps.inbox = &dots.inbox.inbox;
		deps.jobs = jobs.world.ledger.get();
		deps.owner = "owner-1";
		config.roles.push_back({"owner-1", {"operator"}, {"*"}});
		deps.control = [&observed](const std::function<bool(const std::string&)>& ended) { return observed.board(ended); };
		deps.now = {};
	});
	if (live) {
		bench.runtime->start();
		jobs.start();
		dots.start();
	}
	lapilli::http::Server server({}, lapilli::http::synchronous([&](const lapilli::http::ServerRequest& request) {
		if ((request.method != "GET" && !live) || (request.path != "/ana" && request.path != "/ana/workflows" && !request.path.starts_with("/v1/ana/")))
			return lapilli::http::ServerResponse::text(404, "missing");
#ifdef CONCORDIA_TEST_PROGRAMS
		if (live && (request.path=="/v1/ana/test-program-workers" || (request.method=="GET" && request.path=="/v1/ana/test-program-workers/next"))) return directory.serve(request, *bench.runtime);
#endif
		if (live && request.method == "POST" && request.path == "/v1/ana/test-control") return lapilli::http::ServerResponse::json(200, observed.take(lapilli::json::parse(request.body)).dump());
		http::RequestContext context;
		if (!live || request.header("x-concordia-admin-token") == "test-token") context.admin_actor = web_sso::AdminActor::Allowed;
#ifdef CONCORDIA_TEST_PROGRAMS
		if (live && request.path=="/v1/ana/test-implementation-events")
			return directory.gates.enqueue(request, *bench.runtime, {"owner-1", true});
#endif
		return surface::handle(*bench.runtime, {config::Mode::solo, "owner-1"}, request, context);
	}));
	const auto port = server.listen();
	server.start();
	std::cout << port << std::endl;
	std::cin.get();
	server.stop();
	jobs.worker = {};
	dots.worker = {};
	bench.runtime->stop();
	return 0;
} catch (const std::exception& e) {
	std::cerr << e.what() << '\n';
	return 1;
}
