// Isolated loopback test fixture for studio_ui.py. No production configuration.
#include "ana/surface/routes.hpp"
#include "ana/surface_bench.hpp"

#include <lapilli/http/server.hpp>

#include <iostream>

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
} // namespace

int main(int argc, char* argv[]) try {
	if (argc == 2 && std::string_view(argv[1]) == "--check") return check();
	if (argc != 1) return 2;
	ana::test::SurfaceBench bench;
	lapilli::http::Server server({}, lapilli::http::synchronous([&](const lapilli::http::ServerRequest& request) {
		if (request.method != "GET" || (request.path != "/ana" && request.path != "/ana/workflows" && !request.path.starts_with("/v1/ana/")))
			return lapilli::http::ServerResponse::text(404, "missing");
		http::RequestContext context;
		context.admin_actor = web_sso::AdminActor::Allowed;
		return surface::handle(*bench.runtime, {config::Mode::solo, "owner-1"}, request, context);
	}));
	const auto port = server.listen();
	server.start();
	std::cout << port << std::endl;
	std::cin.get();
	server.stop();
	return 0;
} catch (const std::exception& e) {
	std::cerr << e.what() << '\n';
	return 1;
}
