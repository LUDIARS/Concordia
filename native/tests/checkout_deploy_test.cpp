// P7g: checkout 前進の deploy (claim → build → Excubitor 経由の再起動) と、Revisor の知らせの重複の抑止。
// 期待値は TS 版 (src/deploy/deploy-service.ts・outcome.ts・watch.ts) を native/parity/tools/deploy_notices.mjs で
// 動かして書き出したもの (native/parity/fixtures/deploy_notices.json の checkout_deploy と watch)。
// 同じ台本で、結果・1 行の文・呼んだ順 (サービスの引き当て・build・restart)・試験の占有の名義と note・終わった後の占有が同じかを見る。
// 知らせの受け口 (POST /v1/revisor/notices) から deploy の糸へ渡すところと、同じサービスを 1 本ずつにするところは C++ 版だけのテスト
#include "checkouts/claims.hpp"
#include "deploy/checkout_deploy.hpp"
#include "http/revisor_write_routes.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

#include <stdlib.h>

using namespace concordia;
using namespace concordia::deploy;
using lapilli::json::Json;
using lapilli::sqlite::Database;

namespace {

const Json& fixture() {
	static const Json loaded = [] {
		std::ifstream in(std::string(CONCORDIA_PARITY_DIR) + "/deploy_notices.json", std::ios::binary);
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

struct TempDir {
	std::string dir;
	TempDir() {
		char pattern[] = "/tmp/concordia-p7g-checkout-XXXXXX";
		dir = mkdtemp(pattern);
	}
	~TempDir() { std::filesystem::remove_all(dir); }
	Database open() const {
		lapilli::sqlite::OpenOptions options;
		options.create = true;
		return Database::open(dir + "/cc.db", options);
	}
};

std::optional<std::string> opt_text(const Json& value) {
	if (!value.is_string()) return std::nullopt;
	return value.get<std::string>();
}

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
	for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
	return text;
}

} // namespace

LAPILLI_TEST("checkout 前進の deploy は TS 版と同じ (台本 17 通り)") {
	LAPILLI_CHECK_EQ(std::string(kDeployClaimSessionId), fixture().at("claim_session").get<std::string>());
	TempDir root;
	for (const char* dir : {"Revisor/.git", "Memoria/.git", "develop/Nova/.git", "NoGit"}) std::filesystem::create_directories(root.dir + "/" + dir);
	const std::int64_t now_ms = 1765681200000;
	for (const auto& scenario : fixture().at("checkout_deploy")) {
		const auto name = scenario.at("name").get<std::string>();
		TempDir db_dir;
		auto db = db_dir.open();
		checkouts::ensure_claims_schema(db);
		checkouts::ClaimsRepository claims(db_dir.open());
		const auto now_sec = now_ms / 1000;
		if (!scenario.at("holder").is_null()) {
			claims.claim(scenario.at("holder").at("service").get<std::string>(), scenario.at("holder").at("session").get<std::string>(), std::nullopt,
				"手で確認中", now_sec);
		}
		Json calls = Json::array();
		CheckoutDeployDeps deps;
		deps.resolve_service_code = [&](const std::string& repo_name) -> std::optional<std::string> {
			calls.push_back("resolve:" + repo_name);
			if (repo_name == "Boom") throw std::runtime_error("excubitor down");
			if (repo_name == "Revisor") return "revisor";
			if (repo_name == "Memoria") return "memoria-server";
			if (repo_name == "Nova") return "nova";
			if (repo_name == "NoGit") return "nogit";
			return std::nullopt;
		};
		deps.workspace_roots = [&] { return std::vector<std::string>{root.dir}; };
		const auto& control = scenario.at("control");
		deps.restart = [&](const std::string& code) {
			calls.push_back("restart:" + code);
			if (control.is_string()) throw std::runtime_error("Excubitor unreachable");
			RestartResult result;
			if (control.is_null()) {
				result.ok = true;
				result.stderr_text = "";
				result.exit_code = Json(0);
				return result;
			}
			result.ok = control.at("ok").get<bool>();
			if (control.contains("stderr")) result.stderr_text = control.at("stderr").get<std::string>();
			if (control.contains("exit_code")) result.exit_code = control.at("exit_code");
			return result;
		};
		deps.claims = &claims;
		const auto& build = scenario.at("build");
		deps.build = [&](const std::string& path) {
			calls.push_back("build:" + replace_all(path, root.dir, "<ROOT>"));
			if (build.is_null()) return release::BuildResult{true, true, std::nullopt};
			return release::BuildResult{build.at("ok").get<bool>(), build.at("ran").get<bool>(), build.contains("error") ? opt_text(build.at("error")) : std::nullopt};
		};
		deps.now_ms = [now_ms] { return now_ms; };
		CheckoutDeployer deployer(std::move(deps));
		const auto& input = scenario.at("input");
		const auto outcome = deployer.deploy(CheckoutDeployInput{opt_text(input.at("repository")), opt_text(input.at("sha"))});
		LAPILLI_CHECK(same(deploy_outcome_json(outcome), scenario.at("outcome"), name));
		LAPILLI_CHECK(same(Json(describe_deploy_outcome(outcome)), scenario.at("text"), name + " (text)"));
		LAPILLI_CHECK(same(calls, scenario.at("calls"), name + " (calls)"));
		//試験の占有: deploy の名義で取った行 (note 付き) と、終わった後に残る占有
		Json taken = Json::array();
		{
			auto s = db.prepare("SELECT service, session_id, note FROM service_test_claims WHERE session_id = ? ORDER BY id");
			s.bind_all(std::string(kDeployClaimSessionId));
			s.for_each([&](const lapilli::sqlite::Statement& row) {
				taken.push_back(Json{{"service", row.column_optional<std::string>(0).value_or("")}, {"session", row.column_optional<std::string>(1).value_or("")},
					{"note", row.column_optional<std::string>(2).value_or("")}});
			});
		}
		LAPILLI_CHECK(same(taken, scenario.at("claims"), name + " (claims)"));
		Json active = Json::array();
		for (const auto& claim : claims.list_active(now_sec).value_or(std::vector<checkouts::TestClaim>{})) {
			active.push_back(Json{{"service", claim.service}, {"session_id", claim.session_id}});
		}
		LAPILLI_CHECK(same(active, scenario.at("active_after"), name + " (active)"));
		LAPILLI_CHECK_EQ(is_quiet_outcome(outcome), outcome.kind == "skipped" && (outcome.reason == "no_service" || outcome.reason == "no_repository"));
	}
}

LAPILLI_TEST("知らせの重複の抑止は TS 版と同じ (同じ前進は 10 分に 1 回、前進を識別できない知らせは抑止しない)") {
	const std::int64_t base = 1765684800000;	//2026-12-14T04:00:00Z
	std::int64_t now = base;
	CheckoutNoticeWatch watch([&now] { return now; });
	for (const auto& step : fixture().at("watch")) {
		now = base + step.at("offset").get<std::int64_t>();
		const auto input = watch.accept(step.at("text").get<std::string>());
		//TS 版で見えるのは「サービスの引き当てまで進んだか」(リポが読めて安全な名前のとき)
		Json resolved = Json::array();
		if (input && input->repository && release::is_safe_repo_origin(*input->repository)) {
			const auto repo_name = release::repo_name_from_origin(*input->repository);
			if (release::is_safe_repo_name(repo_name)) resolved.push_back(repo_name);
		}
		LAPILLI_CHECK(same(resolved, step.at("resolved"), step.dump()));
	}
	//sha も PR 番号も無い知らせは毎回通す
	CheckoutNoticeWatch fresh([] { return std::int64_t{0}; });
	LAPILLI_CHECK(fresh.accept("checkout_published: Nova の checkout を前進させました").has_value());
	LAPILLI_CHECK(fresh.accept("checkout_published: Nova の checkout を前進させました").has_value());
	LAPILLI_CHECK(!fresh.accept("checkout_publish_skipped: Nova#1").has_value());
}

LAPILLI_TEST("同じサービスへの deploy は 1 本ずつ (C++ 版の mutex)") {
	TempDir root;
	std::filesystem::create_directories(root.dir + "/Revisor/.git");
	std::atomic<int> inside{0};
	std::atomic<int> overlap{0};
	CheckoutDeployDeps deps;
	deps.resolve_service_code = [](const std::string&) -> std::optional<std::string> { return "revisor"; };
	deps.workspace_roots = [&] { return std::vector<std::string>{root.dir}; };
	deps.restart = [](const std::string&) { return RestartResult{true, std::nullopt, std::nullopt}; };
	deps.build = [&](const std::string&) {
		if (++inside > 1) ++overlap;
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		--inside;
		return release::BuildResult{true, true, std::nullopt};
	};
	deps.now_ms = [] { return std::int64_t{0}; };
	CheckoutDeployer deployer(std::move(deps));
	std::vector<std::thread> threads;
	for (int i = 0; i < 3; ++i) {
		threads.emplace_back([&deployer, i] { deployer.deploy({std::string("LUDIARS/Revisor"), "abc123" + std::to_string(i)}); });
	}
	for (auto& t : threads) t.join();
	LAPILLI_CHECK_EQ(overlap.load(), 0);
}

LAPILLI_TEST("Revisor の知らせの受け口は checkout の公開を deploy へ渡す (決定 41 の継ぎ目)") {
	http::RevisorWriteRouteDeps deps;
	deps.notice_token = "hub-token";
	deps.now_ms = [] { return std::int64_t{1}; };
	std::vector<std::string> published;
	deps.on_checkout_published = [&](const std::string& text) { published.push_back(text); };
	const auto send = [&](const std::string& text) {
		lapilli::http::ServerRequest r;
		r.method = "POST";
		r.path = "/v1/revisor/notices";
		r.target = r.path;
		r.remote_address = "127.0.0.1";
		r.headers.emplace_back("x-hub-token", "hub-token");
		r.body = Json{{"text", text}}.dump();
		return http::handle_revisor_write(deps, r, http::RequestContext{});
	};
	const auto first = send("checkout_published: LUDIARS/Revisor#12 を abc1234 へ前進させました");
	LAPILLI_CHECK(first && first->status == 202);
	const auto other = send("審査が終わりました");
	LAPILLI_CHECK(other && other->status == 202);
	LAPILLI_CHECK_EQ(published.size(), std::size_t{1});
}
