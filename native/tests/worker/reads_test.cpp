// Domain: execution-worker
// 管制の頼みで読む物: 台帳は本物、管制への道は直に渡す偽物、git は本物、Notion は呼ばない。通しは tests/e2e/session_run_loop.mjs
#include "thinking_support.hpp"
#include "worker/reads.hpp"

#include <lapilli/process.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <thread>

using namespace concordia;
using namespace concordia::worker;
using lapilli::Json;

namespace {

//台帳へそのまま渡す道
struct LedgerControl final : Control {
	test::FakeNexus& nexus;
	std::mutex mutex;
	std::map<std::string, int> lose;	//受けた後の答えを落とす (op → 回数)
	std::map<std::string, int> seen;
	bool allowed = true;
	explicit LedgerControl(test::FakeNexus& ledger) : nexus(ledger) {}
	ControlAnswer launcher(session_runs::LauncherCall, const std::string&, const std::string&, const std::string&) override { return {500, "{}"}; }
	ControlAnswer attempt(session_runs::AttemptCall, const std::string&, const std::string&) override { return {500, "{}"}; }
	ControlAnswer recover(const std::string&) override { return {500, "{}"}; }
	ControlAnswer put(chain::RelayCall call, const std::string& body) override {
		const std::lock_guard lock(mutex);
		LAPILLI_CHECK(call == chain::RelayCall::Think);
		const auto params = Json::parse(body);
		const auto op = params.at("op").get<std::string>();
		++seen[op];
		if (!allowed) return {403, R"({"error":"thinking_not_allowed"})"};
		const auto answer = nexus.ledger->answer("worker_a", params);
		if (lose[op] > 0) return --lose[op], ControlAnswer{504, R"({"error":"control_no_answer"})"};
		return {answer.status, lapilli::json::stringify(answer.body)};
	}
	[[nodiscard]] bool connected() const override { return true; }
	[[nodiscard]] std::string route() const override { return "wss"; }
	int count(const std::string& op) {
		const std::lock_guard lock(mutex);
		return seen[op];
	}
};

struct World {
	test::FakeNexus nexus;
	LedgerControl control{nexus};
	std::mutex mutex;
	std::vector<std::string> logs;
	std::unique_ptr<Reads> reads;

	void start(std::map<std::string, Reader> readers) {
		reads = std::make_unique<Reads>(Reads::Options{.control = &control, .readers = std::move(readers), .log = [this](const std::string& line) {
			const std::lock_guard lock(mutex);
			logs.push_back(line);
		}, .idle = std::chrono::milliseconds(20), .longest = std::chrono::milliseconds(50)});
	}
	thinking::Reply read(const std::string& key, const std::string& kind, const Json& params) {
		thinking::ReadWork work;
		work.feature = "test";
		work.key = key;
		work.kind = kind;
		work.params = params;
		for (int i = 0; i < 1000; ++i) {
			if (auto reply = nexus.ledger->read(work)) return *reply;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		LAPILLI_CHECK(false);
		return {};
	}
	std::string logged() {
		const std::lock_guard lock(mutex);
		std::string out;
		for (const auto& line : logs) out += line + "\n";
		return out;
	}
};

void git(const std::filesystem::path& repo, std::vector<std::string> args) {
	lapilli::process::Spec spec;
	spec.argv = {"git", "-C", repo.string(), "-c", "user.name=t", "-c", "user.email=t@example.org"};
	spec.argv.insert(spec.argv.end(), args.begin(), args.end());
	LAPILLI_CHECK(lapilli::process::run(spec).ok());
}

} // namespace

LAPILLI_TEST("決めた種類だけを受け、返事を失っても 1 度だけ読んで返す。中身はログに出さない") {
	World world;
	std::atomic<int> runs{0};
	world.control.lose = {{"next", 1}, {"part", 1}, {"finish", 1}};
	world.start({{"echo", [&](const Json& params, const std::atomic<bool>&) { return ++runs, Json{{"said", params.at("text")}}; }},
		{"broken", [](const Json&, const std::atomic<bool>&) -> Json { throw std::runtime_error("ひみつの場所"); }},
		{"closed", [](const Json&, const std::atomic<bool>&) -> Json { throw ReadFailed("no_key", true); }}});
	const auto reply = world.read("1", "echo", Json{{"text", "ひみつの文"}});
	LAPILLI_CHECK(reply.ok() && reply.json.value().at("said") == "ひみつの文" && runs == 1);
	const auto broken = world.read("2", "broken", Json::object());
	LAPILLI_CHECK(broken.outcome == thinking::Outcome::Failed && broken.reason == "read_failed");
	const auto closed = world.read("3", "closed", Json::object());
	LAPILLI_CHECK(closed.outcome == thinking::Outcome::Unavailable && closed.reason == "no_key");
	//決めていない種類と、考える仕事は受けない
	thinking::ReadWork other;
	other.feature = "test";
	other.key = "4";
	other.kind = "git-log";
	thinking::Work think;
	think.feature = "test";
	think.key = "5";
	think.prompt = "問い";
	LAPILLI_CHECK(!world.nexus.ledger->read(other) && !world.nexus.ledger->ask(think));
	const auto asked = world.control.count("next");
	while (world.control.count("next") < asked + 3) std::this_thread::sleep_for(std::chrono::milliseconds(5));
	LAPILLI_CHECK(!world.nexus.ledger->read(other) && !world.nexus.ledger->ask(think));
	world.reads.reset();
	LAPILLI_CHECK(world.logged().find("ひみつ") == std::string::npos && world.logged().find("broken を読めない (read_failed)") != std::string::npos);
}

LAPILLI_TEST("任せていないトークンなら読まず、理由は 1 度だけ記録する") {
	World world;
	world.control.allowed = false;
	world.start({{"echo", [](const Json&, const std::atomic<bool>&) { return Json::object(); }}});
	while (world.control.count("next") < 5) std::this_thread::sleep_for(std::chrono::milliseconds(5));
	world.reads.reset();
	LAPILLI_CHECK_EQ(world.logged(), "管制は読む仕事を渡さない (thinking_not_allowed)\n");
}

LAPILLI_TEST("git の記録は、決めた場所の下の作業コピーだけを読む") {
	namespace fs = std::filesystem;
	const test::TempDb files;
	const auto top = fs::canonical(files.dir);
	fs::create_directories(top / "in" / "repo" / "sub");
	fs::create_directories(top / "in" / "plain");
	fs::create_directories(top / "out" / "repo");
	fs::create_directories(top / "in-other" / "repo");
	for (const auto* repo : {"in/repo", "out/repo", "in-other/repo"}) {
		git(top / repo, {"init", "-q"});
		git(top / repo, {"commit", "-q", "--allow-empty", "-m", std::string("件名 ") + repo});
	}
	std::error_code no_links;
	fs::create_directory_symlink(top / "out" / "repo", top / "in" / "link", no_links);
	const auto read = git_log_reader({(top / "in").string()});
	const std::atomic<bool> stop{false};
	const auto ask = [&](const std::string& repo, const Json& since = 1'600'000'000'000) { return read(Json{{"repo", repo}, {"since", since}}, stop).at("log").get<std::string>(); };
	const auto refused = [&](const std::string& repo, const Json& since = 1'600'000'000'000) {
		try {
			ask(repo, since);
		} catch (const ReadFailed& error) {
			return std::string(error.what());
		}
		return std::string();
	};
	LAPILLI_CHECK(ask((top / "in" / "repo").string()).find("件名 in/repo") != std::string::npos);
	LAPILLI_CHECK(ask((top / "in" / "repo").string(), Json(4'000'000'000'000)).empty());
	LAPILLI_CHECK_EQ(refused((top / "out" / "repo").string()), "not_allowed");
	LAPILLI_CHECK_EQ(refused((top / "in-other" / "repo").string()), "not_allowed");
	LAPILLI_CHECK_EQ(refused((top / "in" / ".." / "out" / "repo").string()), "not_allowed");
	if (!no_links) LAPILLI_CHECK_EQ(refused((top / "in" / "link").string()), "not_allowed");
	LAPILLI_CHECK_EQ(refused((top / "in" / "repo" / "sub").string()), "not_a_repository");
	LAPILLI_CHECK_EQ(refused((top / "in" / "plain").string()), "not_a_repository");
	LAPILLI_CHECK_EQ(refused((top / "in" / "gone").string()), "not_found");
	LAPILLI_CHECK_EQ(refused("--help"), "not_allowed");
	LAPILLI_CHECK_EQ(refused((top / "in" / "repo").string(), Json("0; rm")), "invalid_params");
}

LAPILLI_TEST("Notion の頼みは、ページの ID の形でなければ、つながずに断る") {
	const std::atomic<bool> stop{false};
	const auto refused = [&](const Reader& reader, const Json& params) {
		try {
			reader(params, stop);
		} catch (const ReadFailed& error) {
			return std::string(error.what());
		}
		return std::string();
	};
	const auto id = std::string(32, 'a');
	LAPILLI_CHECK_EQ(refused(notion_page_reader("t"), Json{{"pageId", "../users"}}), "invalid_params");
	LAPILLI_CHECK_EQ(refused(notion_material_reader("t"), Json{{"summaryPageId", id}, {"rootPageIds", Json::array({"x"})}, {"question", ""}}), "invalid_params");
	LAPILLI_CHECK_EQ(refused(notion_material_reader("t"), Json{{"summaryPageId", id}, {"question", ""}}), "invalid_params");
}
