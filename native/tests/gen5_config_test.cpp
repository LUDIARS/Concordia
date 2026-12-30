// Domain: gen5-flow
// CONCORDIA_GEN5_PROJECTS (TS 版 project-config.test.ts と同じ場合)
#include "gen5/project_config.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia::gen5;

namespace {

#ifdef _WIN32
const std::string kCwd = "D:/MELPOT/ICEUnityProjects";
#else
const std::string kCwd = "/srv/ICEUnityProjects";
#endif

std::string ice(const std::string& extra = "", const std::string& cwd = kCwd) {
	return R"({"ICE":{"conflux_project":"ICE","praeforma_project":"01M4TQ22SZKTZ6M1NZ7W706PM1","ux_sources":["Docs/Spec"],)"
		R"("actio_assignee":null,"replay":{"command":"node","args":["Tools/autoplay-run.mjs","--json"],"cwd":")" + cwd + "\"}" + extra + "}}";
}

} // namespace

LAPILLI_TEST("未設定・空はどのプロジェクトも無効") {
	LAPILLI_CHECK(parse_projects_config(std::nullopt).empty());
	LAPILLI_CHECK(parse_projects_config(std::string("  ")).empty());
}

LAPILLI_TEST("既定値を埋める (replay の時間切れ 120 分)") {
	const auto config = parse_projects_config(ice());
	const auto& replay = *config.at("ICE").replay;
	LAPILLI_CHECK_EQ(replay.command, std::string("node"));
	LAPILLI_CHECK_EQ(replay.args.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(replay.cwd, kCwd);
	LAPILLI_CHECK_EQ(replay.timeout_minutes, 120);
	const auto minimal = parse_projects_config(std::string(R"({"ICE":{"conflux_project":"ICE","praeforma_project":"p"}})")).at("ICE");
	LAPILLI_CHECK(minimal == (ProjectConfig{.conflux_project = "ICE", .praeforma_project = "p", .ux_sources = {}, .actio_assignee = std::nullopt, .replay = std::nullopt}));
}

LAPILLI_TEST("壊れた値は投げる (黙って無効にしない)") {
	LAPILLI_CHECK_THROWS(parse_projects_config(std::string("{")));
	LAPILLI_CHECK_THROWS(parse_projects_config(std::string(R"({"ICE":{"conflux_project":"ICE"}})")));
	LAPILLI_CHECK_THROWS(parse_projects_config(ice("", "relative")));
	LAPILLI_CHECK_THROWS(parse_projects_config(ice(R"(,"unknown":1)")));
	LAPILLI_CHECK_THROWS(parse_projects_config(std::string(R"({"-bad":{"conflux_project":"ICE","praeforma_project":"p"}})")));
	LAPILLI_CHECK_THROWS(parse_projects_config(std::string(R"({"ICE":{"conflux_project":"ICE","praeforma_project":"p","replay":{"command":"node","cwd":")" + kCwd + R"(","timeout_minutes":0}}})")));
	try {
		parse_projects_config(std::string(R"({"ICE":{"conflux_project":"ICE"}})"));
	} catch (const ProjectsConfigError& e) {
		LAPILLI_CHECK(std::string(e.what()).find("praeforma_project") != std::string::npos);
		LAPILLI_CHECK(std::string(e.what()).find("CONCORDIA_GEN5_PROJECTS") != std::string::npos);
	}
}

LAPILLI_TEST("TS 版 main の Amicii の登録 (fe73e5501、conflux は旧略称 Ai) と ICE の 2 件を読む") {
	const auto config = parse_projects_config(std::string(R"({"ICE":{"conflux_project":"ICE","praeforma_project":"01M4TQ22SZKTZ6M1NZ7W706PM1","ux_sources":["Docs/Spec/OVERVIEW.md"],"actio_assignee":null,"replay":{"command":"node","args":["Tools/autoplay-run.mjs","--json"],"cwd":")" +
		kCwd + R"(","timeout_minutes":120}},"Amicii":{"conflux_project":"Ai","praeforma_project":"01M9V0HJ0GTS4900SX62CJNASQ","ux_sources":["spec/ux/product.md"],"actio_assignee":null,"replay":{"command":"amicii_headless","args":["--server","127.0.0.1:4480","--ingenium-matches","1","--ingenium-arg","playtest","--ingenium-arg","--ticks","--ingenium-arg","3000"],"cwd":")" +
		kCwd + R"(","timeout_minutes":60}}})"));
	LAPILLI_CHECK_EQ(config.size(), std::size_t{2});
	const auto& amicii = config.at("Amicii");
	LAPILLI_CHECK_EQ(amicii.conflux_project, std::string("Ai"));
	LAPILLI_CHECK(amicii.replay.has_value());
	LAPILLI_CHECK_EQ(amicii.replay->args.size(), std::size_t{10});
	LAPILLI_CHECK_EQ(amicii.replay->timeout_minutes, 60);
	LAPILLI_CHECK_EQ(config.at("ICE").replay->timeout_minutes, 120);
}
