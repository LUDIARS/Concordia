// Isolated loopback test fixture for studio_ui.py and studio_live_ui.py. No production configuration.
#include "ana/surface/routes.hpp"
#include "ana/surface_bench.hpp"
#include "session_runs_support.hpp"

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

	Jobs() { world.ready(); }
	void start() {
		worker = std::jthread([this](const std::stop_token& stop) {
			for (std::size_t done = 0; !stop.stop_requested(); std::this_thread::sleep_for(std::chrono::milliseconds(300))) {
				launcher.tick();
				for (; done < cloud.sessions.size(); ++done) {
					concordia::test::FakeRunner runner{world, cloud.sessions[done]};
					if (!runner.claim().empty()) continue;
					std::this_thread::sleep_for(std::chrono::milliseconds(700));
					(void)runner.finish();
				}
			}
		});
	}
};
} // namespace

int main(int argc, char* argv[]) try {
	if (argc == 2 && std::string_view(argv[1]) == "--check") return check();
	//--live: 画面からの登録を開き、本物のエンジンの糸を回す。提供者は合成のまま
	const bool live = argc == 2 && std::string_view(argv[1]) == "--live";
	if (argc != 1 && !live) return 2;
	Jobs jobs;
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
		deps.jobs = jobs.world.ledger.get();
		deps.owner = "owner-1";
		deps.registered_jobs = true;
		deps.now = {};
	});
	if (live) {
		bench.runtime->start();
		jobs.start();
	}
	lapilli::http::Server server({}, lapilli::http::synchronous([&](const lapilli::http::ServerRequest& request) {
		if ((request.method != "GET" && !live) || (request.path != "/ana" && request.path != "/ana/workflows" && !request.path.starts_with("/v1/ana/")))
			return lapilli::http::ServerResponse::text(404, "missing");
#ifdef CONCORDIA_TEST_PROGRAMS
		if (live && (request.path=="/v1/ana/test-program-workers" || (request.method=="GET" && request.path=="/v1/ana/test-program-workers/next"))) return directory.serve(request, *bench.runtime);
#endif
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
	bench.runtime->stop();
	return 0;
} catch (const std::exception& e) {
	std::cerr << e.what() << '\n';
	return 1;
}
