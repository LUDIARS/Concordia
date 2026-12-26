// Domain: governance
// P7f: develop の確認 (confirm_runs・確認の状態機械・develop マージの取り込み・クローンの場所・ビルド・/v1/confirm の口・
// Discord の /confirm・/ex-run・/ex-reboot)。
// 期待値は TS 版 (src/release/*・db/confirm-runs-repo.ts・api/confirm.ts・inbox/read-model.ts の confirmPendingItems・
// discord/commands/confirm.ts・excubitor.ts) を native/parity/tools/confirm_testing.mjs で動かして書き出したもの
// (native/parity/fixtures/confirm_testing.json)。確認の状態機械は TS 版と同じ試しのリポ (confirm_repos.sh が作る本物の git)・
// 同じ偽の npm・同じ台本の偽の Excubitor で動かし、Excubitor を止める・起こす順と confirm_runs の移り変わりを比べる。
// Discord の受け口の門・考え中・途中の書き換えは C++ 版だけのテスト
#include "excubitor/client.hpp"
#include "http/testing_routes.hpp"
#include "notify/discord_interactions.hpp"
#include "notify/discord_rest.hpp"
#include "notify/release_commands.hpp"
#include "release/clones.hpp"
#include "release/confirm.hpp"
#include "release/confirm_runs.hpp"
#include "support/root_text.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/json.hpp>
#include <lapilli/process.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <sstream>

#include <stdlib.h>

//CMake が絶対パスで渡す。静的解析のようにビルドの外で読むときは、リポの根からの場所にする
#ifndef CONCORDIA_PARITY_DIR
#define CONCORDIA_PARITY_DIR "native/parity/fixtures"
#endif

using namespace concordia;
using namespace concordia::release;
using lapilli::json::Json;
using lapilli::sqlite::Database;
namespace fs = std::filesystem;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/confirm_testing.json", std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return lapilli::json::parse(text.str());
	}();
	return loaded;
}

bool same(const Json& actual, const Json& expected, const std::string& what = {}) {
	const auto a = nlohmann::json::parse(actual.dump());
	const auto e = nlohmann::json::parse(expected.dump());
	if (a == e) return true;
	std::cerr << "mismatch " << what << "\n  actual:   " << a.dump() << "\n  expected: " << e.dump() << "\n";
	return false;
}

Json with_root(const Json& value, const std::string& root) { return test::mask_root(value, root); }

Database memory_db() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = Database::open(":memory:", options);
	ensure_confirm_schema(db);
	return db;
}

void set_env(const char* name, const std::string& value) {
#ifdef _WIN32
	_putenv_s(name, value.c_str());
#else
	setenv(name, value.c_str(), 1);
#endif
}

void unset_env(const char* name) {
#ifdef _WIN32
	_putenv_s(name, "");
#else
	unsetenv(name);
#endif
}

std::string get_env(const char* name) {
#ifdef _WIN32
	std::size_t size = 0;
	std::array<char, 32768> value{};
	return getenv_s(&size, value.data(), value.size(), name) == 0 && size > 0 ? std::string(value.data()) : std::string();
#else
	const char* value = std::getenv(name);
	return value != nullptr ? value : "";
#endif
}

struct TempDir {
	fs::path path;
	explicit TempDir(const char* tag) {
		std::random_device random;
		path = fs::temp_directory_path() / (std::string("concordia-p7f-") + tag + "-" + std::to_string(random()));
		LAPILLI_CHECK(fs::create_directory(path));
		//Windows の短い名前 (RUNNER~1 など) を、git が返す長い名前にそろえる
		path = fs::canonical(path);
	}
	~TempDir() { fs::remove_all(path); }
};

const std::string& repos_script() {
	static const std::string script = (fs::path(CONCORDIA_PARITY_DIR) / ".." / "tools" / "confirm_repos.sh").lexically_normal().string();
	return script;
}

void run_script(const std::string& op, const fs::path& target, const std::string& extra = {}) {
	lapilli::process::Spec spec;
#ifdef _WIN32
	spec.argv = {"sh"};	//Git for Windows の sh で動かす
#endif
	spec.argv.insert(spec.argv.end(), {repos_script(), op, target.string()});
	if (!extra.empty()) spec.argv.push_back(extra);
	LAPILLI_CHECK(lapilli::process::run(spec).ok());
}

std::string read_file(const fs::path& path) {
	std::ifstream in(path, std::ios::binary);
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}

std::string git_head(const fs::path& cwd, const std::string& ref) {
	const auto result = git_process_command()(cwd.string(), {"rev-parse", ref});
	return result.stdout_text;
}

std::vector<std::string> lines_of(const std::string& text) {
	std::vector<std::string> out;
	std::istringstream in(text);
	for (std::string line; std::getline(in, line);) {
		if (!line.empty()) out.push_back(line);
	}
	return out;
}

#ifdef _WIN32
constexpr char kPathListSeparator = ';';
#else
constexpr char kPathListSeparator = ':';
#endif

//TS 版と同じ git の設定・偽の npm を PATH の先頭に置く (このテストの間だけ)
struct GitEnvironment {
	TempDir bin{"bin"};
	std::string saved_path;
	fs::path npm_log;
	GitEnvironment() {
		set_env("GIT_CONFIG_NOSYSTEM", "1");
		set_env("GIT_CONFIG_GLOBAL", "/dev/null");
		run_script("fake-npm", bin.path);
		saved_path = get_env("PATH");
		set_env("PATH", bin.path.string() + kPathListSeparator + saved_path);
		npm_log = bin.path / "npm.log";
		set_env("FAKE_NPM_LOG", npm_log.string());
	}
	~GitEnvironment() {
		set_env("PATH", saved_path);
		unset_env("FAKE_NPM_LOG");
		unset_env("FAKE_NPM_FAIL");
	}
};

//台本の偽の Excubitor (TS 版の makeExcubitor と同じ)
struct FakeExcubitor {
	std::vector<std::string> calls;
	std::size_t alive_calls = 0;
	Json spec = Json::object();

	excubitor::ControlResult control(const std::string& code, excubitor::ServiceAction action) {
		const auto key = excubitor::service_action_name(action) + std::string(":") + code;
		calls.push_back(key);
		bool fails = false;
		if (spec.contains("control_fails")) {
			for (const auto& item : spec.at("control_fails")) fails = fails || item == key;
		}
		excubitor::ControlResult result;
		result.ok = !fails;
		result.stderr_text = fails ? (spec.contains("control_stderr") ? spec.at("control_stderr").get<std::string>() : std::string("boom")) : std::string();
		return result;
	}
	std::optional<bool> is_alive() {
		const Json answers = spec.contains("alive") ? spec.at("alive") : Json::array({true});
		const auto& a = answers.at(std::min(alive_calls, answers.size() - 1));
		++alive_calls;
		if (a == "throw") throw std::runtime_error("probe failed");
		if (a.is_null()) return std::nullopt;
		return a.get<bool>();
	}
};

Json runs_json(const std::vector<ConfirmRun>& runs) {
	Json out = Json::array();
	for (const auto& run : runs) out.push_back(confirm_run_json(run));
	return out;
}

std::vector<ConfirmRun> all_rows(ConfirmRunsRepository& repo) {
	auto rows = repo.list_recent(1000);
	std::sort(rows.begin(), rows.end(), [](const ConfirmRun& a, const ConfirmRun& b) { return a.id < b.id; });
	return rows;
}

} // namespace

LAPILLI_TEST("確認の状態機械: 本物の git と偽の Excubitor で、止める・起こす順と confirm_runs の移り変わりが TS 版と同じ") {
	GitEnvironment env;
	for (const auto& scenario : fixture().at("confirm")) {
		const auto name = scenario.at("name").get<std::string>();
		TempDir scratch("confirm");
		const auto root = scratch.path / name;
		run_script("init", root, scenario.at("build").get<bool>() ? "build" : "");
		if (scenario.at("no_develop").get<bool>()) fs::remove_all(root / "develop");
		if (scenario.at("npm_fail").is_string()) {
			set_env("FAKE_NPM_FAIL", scenario.at("npm_fail").get<std::string>());
		} else {
			unset_env("FAKE_NPM_FAIL");
		}
		std::ofstream(env.npm_log, std::ios::trunc).close();

		std::int64_t now_ms = 1797217200000;
		int next_id = 0;
		ConfirmRunsRepository repo(memory_db(), [&] { return now_ms; }, [&] { return "run-" + std::to_string(++next_id); });
		for (const auto& seed : scenario.at("runs")) {
			CreateConfirmRunInput input;
			input.repo_origin = seed.at("origin");
			input.repo_name = seed.at("repo");
			input.service_code = seed.at("service").get<std::string>();
			input.pr_number = seed.at("pr").get<std::int64_t>();
			input.pr_title = "実装 " + std::to_string(input.pr_number);
			input.pr_url = "https://github.com/" + input.repo_origin + "/pull/" + std::to_string(input.pr_number);
			const auto created = repo.create_if_absent(input);
			if (scenario.at("actio_refs").get<bool>()) repo.set_actio_task_reference(created.row.id, "tasks/confirm-" + std::to_string(input.pr_number) + ".md");
			now_ms += 1000;
		}
		FakeExcubitor excubitor;
		excubitor.spec = scenario.at("excubitor");
		Json task_calls = Json::array();
		ConfirmServiceDeps deps;
		deps.repo = &repo;
		deps.separate_approver = true;	//TS 版の前の形で比べる
		deps.control = [&](const std::string& code, excubitor::ServiceAction action) { return excubitor.control(code, action); };
		deps.is_alive = [&](const std::string&, std::int64_t) { return excubitor.is_alive(); };
		deps.git = git_process_command();
		deps.npm = npm_process_command();
		deps.workspace_roots = [&] { return std::vector<std::string>{root.string()}; };
		deps.sleep = [](std::chrono::milliseconds) {};
		if (scenario.at("actio_store").get<bool>()) {
			deps.complete_task = [&](const std::string& repo_name, const std::string& reference) {
				task_calls.push_back(Json{{"repoPath", repo_name}, {"reference", reference}, {"status", "done"}, {"subsidiary", nullptr}});
			};
		}
		ConfirmService service(deps);
		const auto& steps = scenario.at("steps");
		for (std::size_t i = 0; i < steps.size(); ++i) {
			const auto& step = steps[i];
			const auto op = step.at("op").get<std::string>();
			const std::string what = name + " #" + std::to_string(i) + " " + op;
			if (op == "diverge" || op == "advance") {
				run_script(op, root);
				now_ms += 1000;
				continue;
			}
			if (op == "dirty_main" || op == "dirty_develop") {
				run_script("dirty", op == "dirty_main" ? root / "Concordia" : root / "develop" / "Concordia");
				now_ms += 1000;
				continue;
			}
			LAPILLI_CHECK_EQ(now_ms, step.at("now_ms").get<std::int64_t>());
			const auto before = excubitor.calls.size();
			const auto alive_before = excubitor.alive_calls;
			Json actual;
			std::optional<std::string> error;
			try {
				if (op == "start") {
					actual = confirm_action_json(service.start("concordia", step.at("arg")));
				} else if (op == "ok") {
					actual = confirm_action_json(service.ok("concordia", step.at("arg")));
				} else if (op == "ng") {
					const auto reason = step.at("arg").is_string() ? std::optional<std::string>(step.at("arg").get<std::string>()) : std::nullopt;
					actual = confirm_action_json(service.ng("concordia", reason));
				} else {
					actual = runs_json(service.list());
				}
			} catch (const std::exception& e) {
				error = e.what();
			}
			if (name == "task_ref_missing" && op == "ok") {
				//TS 版は、反映と起動が済んだ後に投げて 500 になった。C++ 版は済んだことを答え、閉じられなかったタスクを知らせる
				LAPILLI_CHECK(!error);
				LAPILLI_CHECK(actual.at("ok") == true);
				LAPILLI_CHECK(actual.at("message").get<std::string>().find("Actio の確認タスクを完了にできませんでした: #") != std::string::npos);
			} else if (step.contains("error")) {
				LAPILLI_CHECK(error == std::optional<std::string>(step.at("error").get<std::string>()));
			} else {
				LAPILLI_CHECK(!error);
				if (error) std::cerr << what << " threw " << *error << "\n";
				LAPILLI_CHECK(same(with_root(actual, root.string()), step.at("result"), what));
			}
			const std::vector<std::string> calls(excubitor.calls.begin() + static_cast<std::ptrdiff_t>(before), excubitor.calls.end());
			LAPILLI_CHECK(same(Json(calls), step.at("calls"), what + " calls"));
			LAPILLI_CHECK_EQ(excubitor.alive_calls - alive_before, step.at("alive_probes").get<std::size_t>());
			LAPILLI_CHECK(same(with_root(runs_json(all_rows(repo)), root.string()), step.at("rows"), what + " rows"));
			now_ms += 1000;
		}
		LAPILLI_CHECK(same(task_calls, scenario.at("task_calls"), name + " tasks"));
		LAPILLI_CHECK(same(Json(lines_of(read_file(env.npm_log))), scenario.at("npm"), name + " npm"));
		LAPILLI_CHECK_EQ(git_head(root / "origin.git", "main"), scenario.at("git").at("origin_main").get<std::string>());
		LAPILLI_CHECK_EQ(git_head(root / "origin.git", "develop"), scenario.at("git").at("origin_develop").get<std::string>());
		LAPILLI_CHECK_EQ(git_head(root / "Concordia", "HEAD"), scenario.at("git").at("main_head").get<std::string>());
		Json cards = Json::array();
		for (const auto& item : confirm_pending_cards(repo.list_open())) {
			cards.push_back(Json{{"key", item.source_key}, {"summary", item.summary}, {"raised_at", item.raised_at}});
		}
		LAPILLI_CHECK(same(cards, scenario.at("cards"), name + " cards"));
	}
}

//起動・停止がうまくいかないときの台本。本物の Excubitor と同じく、サービスごとに動いているかを持つ
struct FlakyExcubitor {
	std::map<std::string, bool> up{{"concordia", true}, {"concordia-develop", false}};
	std::map<std::string, std::string> trouble;	//"start:concordia" → refuse (失敗と答える)・lost (してから答えが切れる)・down (何もせず切れる)
	std::vector<std::string> calls;
	bool state_known = true;

	excubitor::ControlResult control(const std::string& code, excubitor::ServiceAction action) {
		const auto key = excubitor::service_action_name(action) + std::string(":") + code;
		calls.push_back(key);
		const auto it = trouble.find(key);
		const std::string kind = it == trouble.end() ? std::string() : it->second;
		const bool stops = action == excubitor::ServiceAction::stop;
		if (kind == "down") throw excubitor::ExcubitorError("excubitor: unreachable");
		if (kind == "refuse" || (stops && !up[code])) return {false, "service " + code + " is not managed", Json::object()};
		up[code] = !stops;
		if (kind == "lost") throw excubitor::ExcubitorError("excubitor: unreachable");
		return {true, std::nullopt, Json::object()};
	}
};

struct FlakyBench {
	TempDir roots{"flaky"};
	std::int64_t now_ms = 1797217200000;
	int next_id = 0;
	ConfirmRunsRepository repo{memory_db(), [this] { return now_ms; }, [this] { return "run-" + std::to_string(++next_id); }};
	FlakyExcubitor excubitor;
	std::vector<std::string> done;
	std::unique_ptr<ConfirmService> service;

	explicit FlakyBench(int runs = 1, bool separate_approver = false) {
		for (const char* dir : {"Concordia/.git", "develop/Concordia/.git"}) fs::create_directories(roots.path / dir);
		for (int i = 1; i <= runs; ++i) {
			CreateConfirmRunInput input;
			input.repo_origin = "LUDIARS/Concordia";
			input.repo_name = "Concordia";
			input.service_code = std::string("concordia");
			input.pr_number = i;
			const auto created = repo.create_if_absent(input);
			repo.set_actio_task_reference(created.row.id, "actio:" + std::to_string(i));
		}
		ConfirmServiceDeps deps;
		deps.repo = &repo;
		deps.separate_approver = separate_approver;
		deps.control = [this](const std::string& code, excubitor::ServiceAction action) { return excubitor.control(code, action); };
		deps.is_alive = [this](const std::string& code, std::int64_t) { return std::optional<bool>(excubitor.up[code]); };
		deps.is_running = [this](const std::string& code) { return excubitor.state_known ? std::optional<bool>(excubitor.up[code]) : std::nullopt; };
		deps.git = [](const std::string&, const std::vector<std::string>& args) {
			return GitResult{true, args[0] == "status" ? std::string() : std::string("0123456789012345678901234567890123456789"), std::nullopt};
		};
		deps.npm = [](const std::string&, const std::vector<std::string>&, std::chrono::milliseconds) {};
		deps.workspace_roots = [this] { return std::vector<std::string>{roots.path.string()}; };
		deps.sleep = [](std::chrono::milliseconds) {};
		deps.now_ms = [this] { return now_ms; };
		deps.complete_task = [this](const std::string&, const std::string& reference) {
			if (reference == "actio:1") throw std::runtime_error("actio is down");
			done.push_back(reference);
		};
		service = std::make_unique<ConfirmService>(deps);
	}
	bool up(const char* code) { return excubitor.up[code]; }
	std::string status() { return repo.find("run-1")->status; }
	void confirming() {
		LAPILLI_CHECK(service->start("concordia", "a").ok);
		excubitor.calls.clear();
	}
};

LAPILLI_TEST("確認: Excubitor の答えが切れても投げず、main 版を動いている状態に戻す") {
	{
		//develop 版の起動が、何もしないまま切れる
		FlakyBench bench;
		bench.excubitor.trouble["start:concordia-develop"] = "down";
		const auto result = bench.service->start("concordia", "a");
		LAPILLI_CHECK(!result.ok);
		LAPILLI_CHECK(result.message.find("main 版に戻しました") != std::string::npos);
		LAPILLI_CHECK(bench.up("concordia") && !bench.up("concordia-develop"));
		//待ちのまま残るので、もう一度始められる
		LAPILLI_CHECK_EQ(bench.status(), std::string("pending"));
		bench.excubitor.trouble.clear();
		LAPILLI_CHECK(bench.service->start("concordia", "a").ok);
	}
	{
		//起動はしたが、答えだけが切れた。送り直さず、今の状態を読んで続ける
		FlakyBench bench;
		bench.excubitor.trouble["start:concordia-develop"] = "lost";
		LAPILLI_CHECK(bench.service->start("concordia", "a").ok);
		LAPILLI_CHECK(bench.up("concordia-develop") && !bench.up("concordia"));
		LAPILLI_CHECK_EQ(std::count(bench.excubitor.calls.begin(), bench.excubitor.calls.end(), "start:concordia-develop"), 1);
	}
	{
		//main 版を止められない間は、同じポートの develop 版を起動しない
		FlakyBench bench;
		bench.excubitor.trouble["stop:concordia"] = "refuse";
		const auto result = bench.service->start("concordia", "a");
		LAPILLI_CHECK(!result.ok);
		LAPILLI_CHECK(result.message.find("main 版は動いています") != std::string::npos);
		LAPILLI_CHECK(bench.up("concordia") && !bench.up("concordia-develop"));
		LAPILLI_CHECK_EQ(std::count(bench.excubitor.calls.begin(), bench.excubitor.calls.end(), "start:concordia-develop"), 0);
		LAPILLI_CHECK_EQ(bench.status(), std::string("pending"));
	}
	{
		//止まっている main 版の停止は失敗と返るが、目的は果たしている
		FlakyBench bench;
		bench.excubitor.up["concordia"] = false;
		LAPILLI_CHECK(bench.service->start("concordia", "a").ok);
		LAPILLI_CHECK(bench.up("concordia-develop"));
	}
	{
		//main 版にも戻せなければ、そう言う
		FlakyBench bench;
		bench.excubitor.trouble["start:concordia-develop"] = "refuse";
		bench.excubitor.trouble["start:concordia"] = "refuse";
		const auto result = bench.service->start("concordia", "a");
		LAPILLI_CHECK(result.message.find("戻せませんでした") != std::string::npos);
		LAPILLI_CHECK(result.message.find("戻しました") == std::string::npos);
	}
}

LAPILLI_TEST("確認の OK と NG: 途中で失敗しても、済んだ事と残った事を分けて残す") {
	{
		//戻せなかった NG は確認中のまま。もう一度出せる
		FlakyBench bench;
		bench.confirming();
		bench.excubitor.trouble["start:concordia"] = "refuse";
		LAPILLI_CHECK(!bench.service->ng("concordia", std::nullopt).ok);
		LAPILLI_CHECK_EQ(bench.status(), std::string("confirming"));
		bench.excubitor.trouble.clear();
		LAPILLI_CHECK(bench.service->ng("concordia", std::nullopt).ok);
		LAPILLI_CHECK_EQ(bench.status(), std::string("pending"));
		LAPILLI_CHECK(bench.up("concordia"));
	}
	{
		//develop 版が止まらない間は、main 版を起動しない
		FlakyBench bench;
		bench.confirming();
		bench.excubitor.trouble["stop:concordia-develop"] = "down";
		const auto result = bench.service->ok("concordia", "b");
		LAPILLI_CHECK(!result.ok);
		LAPILLI_CHECK(result.message.find("develop 版を止められませんでした") != std::string::npos);
		LAPILLI_CHECK(!bench.up("concordia"));
		LAPILLI_CHECK_EQ(bench.status(), std::string("confirming"));
		bench.excubitor.trouble.clear();
		LAPILLI_CHECK(bench.service->ok("concordia", "b").ok);
		LAPILLI_CHECK(bench.up("concordia"));
	}
	{
		//Actio のタスクが 1 件閉じられなくても、残りの確認は閉じる
		FlakyBench bench(2);
		bench.confirming();
		const auto result = bench.service->ok("concordia", "b");
		LAPILLI_CHECK(result.ok);
		LAPILLI_CHECK(result.message.find("完了にできませんでした: #1") != std::string::npos);
		LAPILLI_CHECK(bench.done == std::vector<std::string>{"actio:2"});
		LAPILLI_CHECK(bench.repo.list_open().empty());
	}
}

LAPILLI_TEST("/v1/confirm の操作: 管理トークンが要り、だれの操作かは名前でなく証明で決まる") {
	FlakyBench bench;
	http::TestingRouteDeps route;
	route.workflow_enabled = true;
	route.confirm = bench.service.get();
	route.now_ms = [&] { return bench.now_ms; };
	const auto call = [&](const std::string& action, const std::string& name, const http::RequestContext& context) {
		lapilli::http::ServerRequest request;
		request.method = "POST";
		request.path = "/v1/confirm/" + action;
		request.body = Json{{"service", "concordia"}, {"session_id", name}}.dump();
		request.remote_address = "127.0.0.1";
		return *http::handle_testing(route, request, context);
	};
	http::RequestContext tokenless;
	tokenless.admin_actor = web_sso::AdminActor::Missing;
	for (const char* action : {"start", "ok", "ng"}) LAPILLI_CHECK_EQ(call(action, "a", tokenless).status, 401);
	LAPILLI_CHECK(bench.excubitor.calls.empty());
	http::RequestContext tool;
	tool.admin_actor = web_sso::AdminActor::Allowed;
	tool.client = "tool-1";
	LAPILLI_CHECK_EQ(call("start", "a", tool).status, 403);
	http::RequestContext manager;
	manager.admin_actor = web_sso::AdminActor::Allowed;
	//1 人で始めて OK まで出せる。だれが行ったかは、名前でなく証明で残る
	LAPILLI_CHECK_EQ(call("start", "a", manager).status, 200);
	LAPILLI_CHECK_EQ(call("ok", "b", manager).status, 200);
	const auto done = bench.repo.find("run-1").value();
	LAPILLI_CHECK_EQ(done.status, std::string("confirmed"));
	LAPILLI_CHECK_EQ(done.start_approved_by.value_or(""), std::string("admin-token"));
	LAPILLI_CHECK_EQ(done.promotion_approved_by.value_or(""), std::string("admin-token"));

	//別の人が必要な設定では、名前を変えても同じ証明の人の OK を断る
	FlakyBench separate(1, true);
	route.confirm = separate.service.get();
	LAPILLI_CHECK_EQ(call("start", "a", manager).status, 200);
	LAPILLI_CHECK_EQ(call("ok", "b", manager).status, 409);
	LAPILLI_CHECK_EQ(separate.status(), std::string("confirming"));
	http::RequestContext other = manager;
	other.viewer.user_id = "user-2";
	LAPILLI_CHECK_EQ(call("ok", "a", other).status, 200);

	//Discord では、マージできる人だけが操作できる。一覧は誰でも読める
	notify::ConfirmCommandPorts ports;
	int acted = 0;
	ports.list = [] { return notify::LocalCall{200, Json{{"confirms", Json::array()}}}; };
	ports.action = [&](const std::string&, const Json&) {
		++acted;
		return notify::LocalCall{200, Json{{"message", "済み"}}};
	};
	const Json options = Json::array({Json{{"type", 3}, {"name", "service"}, {"value", "concordia"}}});
	LAPILLI_CHECK(notify::confirm_reply(ports, "ok", "1", options).find("マージできる人だけ") != std::string::npos);
	ports.allowed = [](const std::string& user) { return user == "2"; };
	LAPILLI_CHECK(notify::confirm_reply(ports, "ok", "1", options).find("マージできる人だけ") != std::string::npos);
	LAPILLI_CHECK_EQ(acted, 0);
	LAPILLI_CHECK_EQ(notify::confirm_reply(ports, "ok", "2", options), std::string("済み"));
	LAPILLI_CHECK_EQ(notify::confirm_reply(ports, "list", "1", Json::array()), std::string("確認待ちの変更はありません。"));
}

LAPILLI_TEST("/v1/confirm の口と Discord の /confirm は TS 版と同じ答え (作業の占有を通す)") {
	GitEnvironment env;
	TempDir scratch("route");
	const auto root = scratch.path / "route";
	run_script("init", root);
	std::int64_t now_ms = 1797217200000;
	int next_id = 0;
	ConfirmRunsRepository repo(memory_db(), [&] { return now_ms; }, [&] { return "run-" + std::to_string(++next_id); });
	CreateConfirmRunInput first;
	first.repo_origin = "LUDIARS/Concordia";
	first.repo_name = "Concordia";
	first.service_code = std::string("concordia");
	first.pr_number = 7;
	first.pr_title = "画面の修正";
	repo.create_if_absent(first);
	now_ms += 1000;
	CreateConfirmRunInput notes;
	notes.repo_origin = "LUDIARS/Notes";
	notes.repo_name = "Notes";
	notes.pr_number = 3;
	notes.pr_title = "文書";
	repo.create_if_absent(notes);

	FakeExcubitor excubitor;
	ConfirmServiceDeps deps;
	deps.repo = &repo;
	deps.separate_approver = true;	//TS 版の前の形で比べる
	deps.control = [&](const std::string& code, excubitor::ServiceAction action) { return excubitor.control(code, action); };
	deps.is_alive = [&](const std::string&, std::int64_t) { return excubitor.is_alive(); };
	deps.git = git_process_command();
	deps.npm = npm_process_command();
	deps.workspace_roots = [&] { return std::vector<std::string>{root.string()}; };
	deps.sleep = [](std::chrono::milliseconds) {};
	ConfirmService service(deps);

	//占有の表は別の接続からも読む (移り変わりを TS 版の表と比べる)
	TempDir claims_dir("claims");
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	const auto claims_path = (claims_dir.path / "cc.db").string();
	auto claims_db = Database::open(claims_path, options);
	checkouts::ensure_claims_schema(claims_db);
	checkouts::ClaimsRepository claims(Database::open(claims_path, options));
	http::TestingRouteDeps route;
	route.workflow_enabled = true;
	route.claims = &claims;
	route.confirm = &service;
	route.now_ms = [&] { return now_ms; };
	const auto claim_rows = [&] {
		Json out = Json::array();
		auto statement = claims_db.prepare("SELECT id, service, session_id, branch, note, started_at, released_at FROM service_test_claims ORDER BY id");
		statement.for_each([&](const lapilli::sqlite::Statement& row) {
			checkouts::TestClaim claim;
			claim.id = row.column_optional<std::int64_t>(0).value_or(0);
			claim.service = row.column_optional<std::string>(1).value_or("");
			claim.session_id = row.column_optional<std::string>(2).value_or("");
			claim.branch = row.column_optional<std::string>(3);
			claim.note = row.column_optional<std::string>(4).value_or("");
			claim.started_at = row.column_optional<std::int64_t>(5).value_or(0);
			claim.released_at = row.column_optional<std::int64_t>(6);
			out.push_back(checkouts::claim_json(claim));
		});
		return out;
	};

	for (const auto& step : fixture().at("confirm_route")) {
		now_ms = step.at("now_ms").get<std::int64_t>();
		const auto before = excubitor.calls.size();
		lapilli::http::ServerRequest request;
		request.method = step.at("method");
		request.path = step.at("action").is_string() ? "/v1/confirm/" + step.at("action").get<std::string>() : "/v1/confirm";
		request.target = request.path;
		if (!step.at("body").is_null()) request.body = step.at("body") == "<invalid>" ? "{not json" : step.at("body").dump();
		//TS 版は session_id を操作者とした。C++ 版は証明から決めるので、名乗った名前を SSO の人の ID に写して比べる
		http::RequestContext context;
		context.admin_actor = web_sso::AdminActor::Allowed;
		if (step.at("body").is_object() && step.at("body").contains("session_id") && step.at("body").at("session_id").is_string()) {
			context.viewer.user_id = step.at("body").at("session_id").get<std::string>();
		}
		const auto response = http::handle_testing(route, request, context);
		const std::string what = request.method + " " + request.path + " " + request.body.substr(0, 60);
		LAPILLI_CHECK(response.has_value());
		LAPILLI_CHECK_EQ(response->status, step.at("status").get<int>());
		const auto got = lapilli::json::parse(response->body);
		if (step.contains("error")) {
			LAPILLI_CHECK(same(got.at("error"), step.at("error"), what));
		} else {
			LAPILLI_CHECK(same(with_root(got, root.string()), step.at("response"), what));
		}
		const std::vector<std::string> calls(excubitor.calls.begin() + static_cast<std::ptrdiff_t>(before), excubitor.calls.end());
		LAPILLI_CHECK(same(Json(calls), step.at("calls"), what + " calls"));
		//占有は操作の間だけ: 終われば解放されている (行の移り変わりは TS 版の表と同じ)
		LAPILLI_CHECK(claims.list_unreleased().empty());
		LAPILLI_CHECK(same(claim_rows(), step.at("claims"), what + " claims"));
	}

	//Discord の /confirm: 同じ DB の続き
	now_ms += 1000;
	CreateConfirmRunInput more = first;
	more.pr_number = 8;
	more.pr_title = "続きの修正";
	more.pr_url = std::string("https://github.com/LUDIARS/Concordia/pull/8");
	repo.create_if_absent(more);
	notify::ConfirmCommandPorts ports;
	ports.list = [&] {
		const auto local = http::confirm_list_local(route);
		return notify::LocalCall{local.status, local.body};
	};
	ports.action = [&](const std::string& action, const Json& body) {
		const auto local = http::confirm_action_local(route, action, body, body.at("session_id").get<std::string>());
		return notify::LocalCall{local.status, local.body};
	};
	ports.allowed = [](const std::string&) { return true; };
	const auto command = notify::confirm_command(ports);
	LAPILLI_CHECK(command.defer && command.defer_public);
	for (const auto& step : fixture().at("confirm_command")) {
		now_ms = step.at("now_ms").get<std::int64_t>();
		notify::InteractionContext context;
		context.user_id = step.at("user_id");
		Json sub = Json{{"type", 1}, {"name", step.at("sub")}, {"options", Json::array()}};
		for (const auto& [key, value] : step.at("options").items()) sub["options"].push_back(Json{{"type", 3}, {"name", key}, {"value", value}});
		context.options = Json::array({sub});
		const auto reply = command.run(context);
		LAPILLI_CHECK(!reply.ephemeral);
		LAPILLI_CHECK(same(with_root(Json(reply.content), root.string()), step.at("reply").at("content"), "/confirm " + step.at("sub").get<std::string>()));
	}
	//一覧の文面と失敗の文面
	for (const auto& item : fixture().at("confirm_list_render")) {
		notify::ConfirmCommandPorts p;
		if (item.contains("confirms")) {
			p.list = [&] { return notify::LocalCall{200, Json{{"confirms", item.at("confirms")}}}; };
		} else {
			p.list = [&] { return notify::LocalCall{item.at("status").get<int>(), item.at("body")}; };
		}
		LAPILLI_CHECK(same(Json(notify::confirm_reply(p, "list", "u", Json::array())), item.at("reply").at("content"), "list render"));
	}
	for (const auto& item : fixture().at("confirm_action_errors")) {
		notify::ConfirmCommandPorts p;
		p.allowed = [](const std::string&) { return true; };
		p.action = [&](const std::string&, const Json&) { return notify::LocalCall{item.at("status").get<int>(), item.at("body")}; };
		const Json options = Json::array({Json{{"type", 3}, {"name", "service"}, {"value", "x"}}});
		LAPILLI_CHECK(same(Json(notify::confirm_reply(p, "ng", "u", options)), item.at("reply").at("content"), "action error"));
	}
	//名前と説明
	Json definition = Json::array();
	definition.push_back(Json::array({"setName", command.name}));
	definition.push_back(Json::array({"setDescription", command.description}));
	for (const auto& sub : command.options) {
		definition.push_back(Json::array({"setName", sub.at("name")}));
		definition.push_back(Json::array({"setDescription", sub.at("description")}));
		if (sub.contains("options")) {
			for (const auto& option : sub.at("options")) {
				definition.push_back(Json::array({"setName", option.at("name")}));
				definition.push_back(Json::array({"setDescription", option.at("description")}));
				definition.push_back(Json::array({"setRequired", option.at("required")}));
			}
		}
	}
	LAPILLI_CHECK(same(definition, fixture().at("definitions").at("confirm"), "definition confirm"));
}

LAPILLI_TEST("/v1/confirm の口: 設定で切ってあれば操作は 409、一覧は開いたまま。Excubitor が答えなければ 409 と理由") {
	std::int64_t now_ms = 1797217200000;
	ConfirmRunsRepository repo(memory_db(), [&] { return now_ms; }, [] { return std::string("run-1"); });
	ConfirmServiceDeps deps;
	deps.repo = &repo;
	deps.control = [](const std::string&, excubitor::ServiceAction) -> excubitor::ControlResult { throw excubitor::ExcubitorError("excubitor: down"); };
	deps.is_alive = [](const std::string&, std::int64_t) { return std::optional<bool>(true); };
	deps.git = [](const std::string&, const std::vector<std::string>& args) {
		//status --porcelain は空 (汚れていない)、ほかは SHA を返す
		return GitResult{true, args[0] == "status" ? std::string() : std::string("0123456789012345678901234567890123456789"), std::nullopt};
	};
	deps.npm = [](const std::string&, const std::vector<std::string>&, std::chrono::milliseconds) {};
	TempDir roots("routes");
	fs::create_directories(roots.path / "Concordia" / ".git");
	fs::create_directories(roots.path / "develop" / "Concordia" / ".git");
	deps.workspace_roots = [&] { return std::vector<std::string>{roots.path.string()}; };
	deps.sleep = [](std::chrono::milliseconds) {};
	ConfirmService service(deps);
	CreateConfirmRunInput input;
	input.repo_origin = "LUDIARS/Concordia";
	input.repo_name = "Concordia";
	input.service_code = std::string("concordia");
	input.pr_number = 1;
	const auto run_id = repo.create_if_absent(input).row.id;
	http::TestingRouteDeps route;
	route.confirm = &service;
	route.now_ms = [&] { return now_ms; };
	lapilli::http::ServerRequest request;
	request.method = "POST";
	request.path = "/v1/confirm/start";
	request.body = R"({"service":"concordia"})";
	http::RequestContext manager;
	manager.admin_actor = web_sso::AdminActor::Allowed;
	auto response = http::handle_testing(route, request, manager);
	LAPILLI_CHECK_EQ(response->status, 409);
	LAPILLI_CHECK(lapilli::json::parse(response->body).at("error") == "workflow_disabled");
	request.method = "GET";
	request.path = "/v1/confirm";
	request.body.clear();
	response = http::handle_testing(route, request, manager);
	LAPILLI_CHECK_EQ(response->status, 200);
	LAPILLI_CHECK_EQ(lapilli::json::parse(response->body).at("confirms").size(), 1u);
	request.method = "POST";
	response = http::handle_testing(route, request, manager);
	LAPILLI_CHECK_EQ(response->status, 405);
	//Excubitor が答えない: TS 版は投げたまま (Hono の 500) で、行は pending のまま残った。C++ 版は確認の失敗として理由を残す
	route.workflow_enabled = true;
	request.path = "/v1/confirm/start";
	request.body = R"({"service":"concordia","session_id":"discord:u"})";
	response = http::handle_testing(route, request, manager);
	LAPILLI_CHECK_EQ(response->status, 409);
	LAPILLI_CHECK(lapilli::json::parse(response->body).at("ok") == false);
	LAPILLI_CHECK_EQ(repo.find(run_id)->status, std::string("pending"));
	LAPILLI_CHECK(repo.find(run_id)->error.value_or("").find("Excubitor で確かめてください") != std::string::npos);
	//400 の詳細
	request.body = R"({"service":"","session_id":1})";
	response = http::handle_testing(route, request, manager);
	LAPILLI_CHECK_EQ(response->status, 400);
	LAPILLI_CHECK(same(lapilli::json::parse(response->body).at("detail").at("fieldErrors"),
		Json{{"service", Json::array({"String must contain at least 1 character(s)"})}, {"session_id", Json::array({"Expected string, received number"})}},
		"confirm 400"));
	request.path = "/v1/confirm/list";
	LAPILLI_CHECK(!http::handle_testing(route, request, manager));
}

LAPILLI_TEST("develop マージの取り込みは TS 版と同じ (Actio の確認タスクを sourceRef で 1 つだけ作る)") {
	std::int64_t now_ms = 0;
	int next_id = 0;
	ConfirmRunsRepository repo(memory_db(), [&] { return now_ms; }, [&] { return "run-" + std::to_string(++next_id); });
	Json created = Json::array();
	IntakeDeps deps;
	deps.repo = &repo;
	deps.resolve_service_code = [](const std::string& name) -> std::optional<std::string> {
		const auto lowered = lapilli::text::ascii_lower(name);
		if (lowered == "concordia") return std::string("concordia");
		if (lowered == "memoria") return std::string("memoria-server");
		return std::nullopt;
	};
	deps.create_task = [&](const ConfirmTaskInput& task) {
		created.push_back(Json{{"repoPath", task.repo_name}, {"subsidiaryId", nullptr}, {"sourceRef", task.source_ref}, {"title", task.title}, {"body", task.body},
			{"kind", task.kind}, {"memoryLinks", Json::array()}});
		std::string safe;
		for (const char c : task.source_ref) safe += std::isalnum(static_cast<unsigned char>(c)) ? c : '-';
		return "tasks/" + safe + ".md";
	};
	const auto event_of = [](const Json& e) {
		DevelopMergeEvent event;
		event.repo_origin = e.at("repo_origin");
		event.pr_number = e.at("pr_number").get<std::int64_t>();
		event.pr_title = e.at("pr_title");
		if (e.at("pr_url").is_string()) event.pr_url = e.at("pr_url").get<std::string>();
		return event;
	};
	for (const auto& step : fixture().at("intake")) {
		now_ms = step.at("now_ms").get<std::int64_t>();
		const auto before = created.size();
		const auto result = intake_develop_merge(deps, event_of(step.at("event")));
		LAPILLI_CHECK(same(Json{{"row", confirm_run_json(result.row)}, {"created", result.created}}, step.at("result"), step.at("event").dump()));
		Json tasks = Json::array();
		for (std::size_t i = before; i < created.size(); ++i) tasks.push_back(created[i]);
		LAPILLI_CHECK(same(tasks, step.at("tasks"), "tasks " + step.at("event").dump()));
	}
	//Actio が落ちていた: 行は残し、次の観測で作り直す
	int next_id2 = 0;
	ConfirmRunsRepository repo2(memory_db(), [&] { return now_ms; }, [&] { return "run-" + std::to_string(++next_id2); });
	bool fail = true;
	IntakeDeps flaky;
	flaky.repo = &repo2;
	flaky.resolve_service_code = [](const std::string&) { return std::optional<std::string>("concordia"); };
	flaky.create_task = [&](const ConfirmTaskInput&) -> std::string {
		if (fail) throw std::runtime_error("actio down");
		return "tasks/retry.md";
	};
	for (const auto& step : fixture().at("intake_retry")) {
		now_ms = step.at("now_ms").get<std::int64_t>();
		if (step.at("attempt") == 2) fail = false;
		Json actual;
		try {
			const auto result = intake_develop_merge(flaky, event_of(fixture().at("intake")[0].at("event")));
			actual = Json{{"row", confirm_run_json(result.row)}, {"created", result.created}};
		} catch (const std::exception& e) {
			actual = Json{{"error", e.what()}};
		}
		LAPILLI_CHECK(same(actual, step.at("result"), "retry " + step.at("attempt").dump()));
	}
	//Actio の紐付けの選び方: プロジェクトの範囲・小文字・子会社なし・ちょうど 1 つ
	std::vector<actio::Binding> bindings;
	actio::Binding concordia_binding;
	concordia_binding.project = "concordia";
	bindings.push_back(concordia_binding);
	LAPILLI_CHECK_EQ(select_confirm_binding(bindings, "Concordia").project, std::string("concordia"));
	bool refused = false;
	try {
		select_confirm_binding(bindings, "Memoria");
	} catch (const std::exception& e) {
		refused = std::string(e.what()) == "Actio task project binding missing or ambiguous";
	}
	LAPILLI_CHECK(refused);
	bindings.push_back(concordia_binding);
	refused = false;
	try {
		select_confirm_binding(bindings, "concordia");
	} catch (const std::exception&) {
		refused = true;
	}
	LAPILLI_CHECK(refused);
}

LAPILLI_TEST("サービスの対応表は TS 版 ServiceMap と同じ (develop の写しを飛ばし、60 秒覚え、落ちていれば前の表)") {
	const auto& want = fixture().at("service_map");
	std::vector<excubitor::Service> services;
	for (const auto& item : want.at("services")) services.push_back(excubitor::parse_service(item));
	std::int64_t now = 0;
	std::string mode = "ok";
	int listed = 0;
	ServiceMap map(
		[&] {
			++listed;
			if (mode == "throw") throw std::runtime_error("down");
			return services;
		},
		[&] { return now; });
	for (const auto& lookup : want.at("lookups")) {
		now = lookup.at("now").get<std::int64_t>();
		mode = lookup.at("mode");
		const auto before = listed;
		const auto result = map.resolve(lookup.at("name"));
		LAPILLI_CHECK(same(result ? Json(*result) : Json(nullptr), lookup.at("result"), "resolve " + lookup.at("name").get<std::string>()));
		LAPILLI_CHECK_EQ(listed - before, lookup.at("listed").get<int>());
	}
}

LAPILLI_TEST("クローンの場所・リポ名・安全な名前・npm の呼び方・ビルドは TS 版と同じ") {
	TempDir root("paths");
	for (const char* p : {"a/Concordia/.git", "b/Concordia/.git", "b/develop/Concordia/.git", "a/develop/Memoria/.git", "b/Memoria/.git", "a/Plain", "a/develop/Plain"}) {
		fs::create_directories(root.path / p);
	}
	std::ofstream(root.path / "a" / "Loose") << "x";
	const std::vector<std::string> roots{(root.path / "a").string(), (root.path / "b").string(), (root.path / "missing").string()};
	for (const auto& item : fixture().at("clone_paths")) {
		const auto paths = resolve_clone_paths(item.at("name"), roots);
		const Json actual{{"main", paths.main ? Json(*paths.main) : Json(nullptr)}, {"develop", paths.develop ? Json(*paths.develop) : Json(nullptr)}};
		LAPILLI_CHECK(same(with_root(actual, root.path.string()), item.at("result"), "clone " + item.at("name").get<std::string>()));
	}
	//日本語の場所も UTF-8 のまま引ける (C++ 版だけの確かめ)
	const auto japanese = lapilli::fs::from_utf8("作業場");
	fs::create_directories(root.path / japanese / "Concordia" / ".git");
	const auto found = resolve_clone_paths("Concordia", {lapilli::fs::to_utf8(root.path / japanese)});
	LAPILLI_CHECK(found.main == lapilli::fs::to_utf8(root.path / japanese / "Concordia"));
	LAPILLI_CHECK_EQ(service_map_key(lapilli::fs::to_utf8(root.path / japanese)), std::string("作業場"));
	for (const auto& item : fixture().at("repo_names")) LAPILLI_CHECK_EQ(repo_name_from_origin(item.at("input")), item.at("result").get<std::string>());
	for (const auto& item : fixture().at("safe_names")) {
		LAPILLI_CHECK_EQ(is_safe_repo_name(item.at("input")), item.at("name").get<bool>());
		LAPILLI_CHECK_EQ(is_safe_repo_origin(item.at("input")), item.at("origin").get<bool>());
	}
	for (const auto& item : fixture().at("safe_origins")) LAPILLI_CHECK_EQ(is_safe_repo_origin(item.at("input")), item.at("result").get<bool>());
	for (const auto& item : fixture().at("npm_invocation")) {
		std::vector<std::string> args;
		for (const auto& a : item.at("args")) args.push_back(a);
		const auto& env = item.at("env");
		const auto lookup = [&](const char* name) -> std::optional<std::string> {
			if (env.contains(name)) return env.at(name).get<std::string>();
			return std::nullopt;
		};
		try {
			const auto invocation = create_npm_invocation(args, item.at("platform") == "win32", lookup);
			LAPILLI_CHECK(same(Json{{"executable", invocation.executable}, {"args", invocation.args}}, item.at("result"), "npm " + item.dump()));
		} catch (const std::exception& e) {
			LAPILLI_CHECK(item.contains("error") && item.at("error") == e.what());
		}
	}
	TempDir pkg("pkg");
	for (const auto& item : fixture().at("build_script")) {
		fs::remove(pkg.path / "package.json");
		if (item.at("content").is_string()) std::ofstream(pkg.path / "package.json", std::ios::binary) << item.at("content").get<std::string>();
		LAPILLI_CHECK_EQ(has_build_script(pkg.path.string()), item.at("result").get<bool>());
	}
	std::ofstream(pkg.path / "package.json", std::ios::binary) << R"({"scripts":{"build":"tsc"}})";
	for (const auto& item : fixture().at("build")) {
		Json runs = Json::array();
		const auto& failure = item.at("failure");
		const NpmCommand npm = [&](const std::string&, const std::vector<std::string>& args, std::chrono::milliseconds timeout) {
			runs.push_back(Json{{"args", args}, {"timeout_ms", timeout.count()}});
			if (failure.is_null() || lapilli::text::js_join(args, " ") != failure.at("at").get<std::string>()) return;
			throw NpmFailure(failure.contains("stderr") ? failure.at("stderr").get<std::string>() : std::string(),
				failure.contains("message") ? failure.at("message").get<std::string>() : std::string());
		};
		const auto result = build_clone(pkg.path.string(), npm);
		Json actual{{"ok", result.ok}, {"ran", result.ran}};
		if (result.error) actual["error"] = *result.error;
		LAPILLI_CHECK(same(actual, item.at("result"), "build " + item.at("name").get<std::string>()));
		LAPILLI_CHECK(same(runs, item.at("runs"), "build runs " + item.at("name").get<std::string>()));
	}
	const auto skip = build_clone((pkg.path / "nowhere").string(), [](const std::string&, const std::vector<std::string>&, std::chrono::milliseconds) {
		throw std::runtime_error("never");
	});
	LAPILLI_CHECK(same(Json{{"ok", skip.ok}, {"ran", skip.ran}}, fixture().at("build_skip"), "build skip"));
}

LAPILLI_TEST("/ex-run と /ex-reboot は TS 版と同じ文面・同じ順で Excubitor を呼ぶ") {
	const auto& want = fixture().at("ex");
	const auto projects = excubitor::parse_projects(Json{{"projects", want.at("projects")}});
	for (const auto& run : want.at("runs")) {
		Json controls = Json::array();
		notify::ExCommandPorts ports;
		ports.projects = [&] { return projects; };
		ports.control = [&](const std::string& code, excubitor::ServiceAction action) {
			controls.push_back(Json{{"code", code}, {"body", Json{{"action", excubitor::service_action_name(action)}}}, {"actor", "discord-command"}});
			const auto& table = want.at("controls");
			if (!table.contains(code)) return notify::parse_ex_control(200, Json{{"ok", true}, {"action", excubitor::service_action_name(action)}}.dump());
			const auto& answer = table.at(code);
			if (answer.at("status") == 0) {
				notify::ExControlResult down;
				down.error = "connect ECONNREFUSED";
				return down;
			}
			return notify::parse_ex_control(answer.at("status").get<int>(), answer.at("body").is_null() ? std::string() : answer.at("body").dump());
		};
		ports.allowed = [](const std::string&) { return true; };
		const auto name = run.at("name").get<std::string>();
		const auto command = name == "ex-run" ? notify::ex_run_command(ports) : notify::ex_reboot_command(ports);
		LAPILLI_CHECK(command.defer && command.defer_public);
		std::vector<std::string> replies;
		notify::InteractionContext context;
		context.user_id = "owner-1";
		context.options = Json::array({Json{{"type", 3}, {"name", "project"}, {"value", run.at("project")}}});
		context.edit = [&](const std::string& text) { replies.push_back(text); };
		replies.push_back(command.run(context).content);
		//TS 版は queued の書き換えの後に結果で書き換える。C++ 版は queued を edit で出し、結果を答えとして返す
		LAPILLI_CHECK(same(Json(replies), run.at("replies"), name + " " + run.at("project").get<std::string>()));
		LAPILLI_CHECK(same(controls, run.at("controls"), name + " controls " + run.at("project").get<std::string>()));
	}
	//名前と説明 (TS 版の autocomplete は C++ 版には無い。候補は出さない)
	const auto ex_run = notify::ex_run_command({});
	const auto ex_reboot = notify::ex_reboot_command({});
	LAPILLI_CHECK_EQ(ex_run.name, std::string("ex-run"));
	LAPILLI_CHECK_EQ(ex_run.description, std::string("Start an Excubitor dashboard project"));
	LAPILLI_CHECK_EQ(ex_reboot.name, std::string("ex-reboot"));
	LAPILLI_CHECK_EQ(ex_reboot.description, std::string("Restart an Excubitor dashboard project"));
	const auto& defs = fixture().at("definitions").at("excubitor");
	LAPILLI_CHECK(ex_run.options[0].at("name") == defs[0][1] && ex_run.options[0].at("description") == defs[1][1] && ex_run.options[0].at("required") == defs[2][1]);
}

LAPILLI_TEST("受け口: 門で断れば考え中を出さず本人にだけ答え、通れば皆に見える考え中・途中の書き換え・別の列で答える") {
	using namespace notify;
	std::vector<lapilli::http::ClientRequest> requests;
	const auto fetch = [&](const lapilli::http::ClientRequest& r) {
		requests.push_back(r);
		lapilli::http::ClientResponse ok;
		ok.status = 200;
		ok.body = "{}";
		return ok;
	};
	DiscordRest rest(DiscordRestConfig{.api_base = "https://discord.test/api/v10", .token = "tok"}, fetch, [](auto) {});
	std::vector<std::function<void()>> queued;
	bool accept = true;
	ExCommandPorts ports;
	ports.projects = [] {
		return excubitor::parse_projects(Json{{"projects", Json::array({Json{{"project_code", "p"},
			{"components", Json::array({Json{{"code", "p-1"}, {"runtime", "node"}, {"state", "stopped"}}})}}})}});
	};
	ports.control = [](const std::string&, excubitor::ServiceAction) {
		ExControlResult r;
		r.ok = true;
		r.stdout_text = "started";
		return r;
	};
	ports.allowed = [](const std::string& user) { return user == "111111111111111111"; };
	ports.post = [&](std::function<void()> job) {
		if (!accept) return false;
		queued.push_back(std::move(job));
		return true;
	};
	InteractionRouter router({ex_run_command(ports)}, "999999999999999999", rest, [](const std::string&) {});
	const auto interaction = [](const std::string& user) {
		return Json{{"id", "444444444444444444"}, {"token", "itoken-secret"}, {"application_id", "222222222222222222"}, {"type", 2},
			{"guild_id", "999999999999999999"}, {"channel_id", "333333333333333333"}, {"member", Json{{"user", Json{{"id", user}}}}},
			{"data", Json{{"name", "ex-run"}, {"options", Json::array({Json{{"type", 3}, {"name", "project"}, {"value", "p"}}})}}}};
	};
	//持ち主でない: その場で本人にだけ断る (defer しない)
	router.handle(interaction("555555555555555555"));
	LAPILLI_CHECK_EQ(requests.size(), 1u);
	auto body = lapilli::json::parse(requests[0].body);
	LAPILLI_CHECK(body["type"] == 4 && body["data"]["flags"] == 64 && body["data"]["content"] == std::string(kOwnerOnlyReply));
	LAPILLI_CHECK(queued.empty());
	//持ち主: 皆に見える考え中 (flags なし) → 列に積む → 途中の書き換えと答え
	requests.clear();
	router.handle(interaction("111111111111111111"));
	LAPILLI_CHECK_EQ(requests.size(), 1u);
	body = lapilli::json::parse(requests[0].body);
	LAPILLI_CHECK(body["type"] == 5 && !body["data"].contains("flags"));
	LAPILLI_CHECK_EQ(queued.size(), 1u);
	queued[0]();
	LAPILLI_CHECK_EQ(requests.size(), 3u);
	LAPILLI_CHECK(requests[1].method == "PATCH" && lapilli::json::parse(requests[1].body)["content"] == "Ex start queued for `p`: `p-1`");
	LAPILLI_CHECK(lapilli::json::parse(requests[2].body)["content"] == "Ex start requested for `p`.\nOK `p-1`: started");
	//列が詰まっている: 考え中の後に「ほかの操作を処理中」で答える
	accept = false;
	requests.clear();
	router.handle(interaction("111111111111111111"));
	LAPILLI_CHECK_EQ(requests.size(), 2u);
	LAPILLI_CHECK(lapilli::json::parse(requests[1].body)["content"] == std::string(kInteractionBusy));
}
