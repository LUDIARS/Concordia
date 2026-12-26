// Domain: ana-engine
#include "ana/evidence/git_remote.hpp"

#include <lapilli/process.hpp>
#include <lapilli/test/check.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>

using namespace concordia::ana;
namespace fs = std::filesystem;

namespace {

//本物の git で作る隔離した origin (bare) と作業用の clone。利用者の git の設定は読まない
class Lab {
public:
	Lab() : root(fs::temp_directory_path() / ("ana-evidence-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
		fs::create_directories(root);
		create("acme/app");
		git(root, {"clone", "--quiet", path("acme/app").string(), work().string()});
		base = commit("base");
		git(work(), {"push", "--quiet", "origin", "main"});
	}
	Lab(const Lab&) = delete;
	Lab& operator=(const Lab&) = delete;
	~Lab() {
		std::error_code ec;
		fs::remove_all(root, ec);
	}

	std::string git(const fs::path& cwd, std::vector<std::string> args) const {
		lapilli::process::Spec spec;
		spec.argv = {"git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "init.defaultBranch=main"};
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.cwd = cwd;
		spec.env = {{"GIT_CONFIG_GLOBAL", (root / "no-config").string()}, {"GIT_CONFIG_NOSYSTEM", "1"}};
		const auto result = lapilli::process::run(spec);
		if (!result.ok()) throw lapilli::test::Failure("git " + args.front() + " failed: " + result.err);
		return lapilli::text::js_trim(result.out);
	}
	fs::path path(const std::string& repo) const { return root / "origin" / (repo + ".git"); }
	fs::path work() const { return root / "work"; }
	void create(const std::string& repo) const {
		fs::create_directories(path(repo));
		git(path(repo), {"init", "--quiet", "--bare"});
	}
	std::string commit(const std::string& message) const {
		git(work(), {"commit", "--quiet", "--allow-empty", "-m", message});
		return git(work(), {"rev-parse", "HEAD"});
	}
	RegisteredRemote remote(const std::string& repo = "acme/app", const std::string& ref = "refs/heads/main") const {
		const auto generic = path(repo).generic_string();
		auto id = repo;
		std::ranges::replace(id, '/', '-');
		return {{"target-1", id, repo, id, ref}, "file://" + std::string(generic.starts_with('/') ? "" : "/") + generic};
	}
	RemoteReading observe(const RegisteredRemote& target, const std::string& sha, std::chrono::milliseconds limit = std::chrono::seconds(30)) {
		return reader.observe(target, sha, "publication-1", limit);
	}

	fs::path root;
	std::string base;
	GitRemote reader{{.store_dir = root / "store", .allowed_protocols = "file", .git = "git", .now = {}}};
};

}

LAPILLI_TEST("the pushed squash is the tip: exact") {
	Lab lab;
	const auto squash = lab.commit("squash");
	lab.git(lab.work(), {"push", "--quiet", "origin", "main"});
	const auto seen = lab.observe(lab.remote(), squash);
	const auto& o = seen.observation;
	LAPILLI_CHECK_EQ(seen.reason, std::string());
	LAPILLI_CHECK(o.relation == Relation::exact && o.tip_sha == squash && o.looked_for_sha == squash);
	LAPILLI_CHECK_EQ(o.for_publication_id, std::string("publication-1"));
	LAPILLI_CHECK(o.repo_id == "acme-app" && o.remote_id == "acme-app" && o.ref == "refs/heads/main" && o.verified_at > 0);
	LAPILLI_CHECK(is_id(o.proof) && seen.record["tipSha"] == squash && seen.record["publicationId"] == "publication-1");
	LAPILLI_CHECK(!seen.record.dump().contains("file:"));
}

LAPILLI_TEST("later commits on main still contain the squash, never the other way round") {
	Lab lab;
	const auto squash = lab.commit("squash");
	lab.git(lab.work(), {"push", "--quiet", "origin", "main"});
	const auto ahead = lab.commit("not pushed yet");
	auto seen = lab.observe(lab.remote(), ahead);
	LAPILLI_CHECK(seen.observation.relation == Relation::absent && seen.observation.tip_sha == squash);

	lab.git(lab.work(), {"push", "--quiet", "origin", "main"});
	seen = lab.observe(lab.remote(), squash);
	LAPILLI_CHECK(seen.observation.relation == Relation::contains && seen.observation.tip_sha == ahead);
	LAPILLI_CHECK_EQ(seen.record["ancestry"].get<std::string>(), std::string("ancestor-of-tip"));
	//作業用の clone と origin に、照会の跡を残さない
	LAPILLI_CHECK(!lab.git(lab.work(), {"for-each-ref"}).contains("observed"));
	LAPILLI_CHECK(!lab.git(lab.path("acme/app"), {"for-each-ref"}).contains("observed"));
}

LAPILLI_TEST("a squash that is only in another repo or on another ref is absent") {
	Lab lab;
	lab.git(lab.work(), {"checkout", "--quiet", "-b", "develop"});
	const auto squash = lab.commit("squash");
	lab.git(lab.work(), {"push", "--quiet", "origin", "develop"});
	lab.create("other/app");
	lab.git(lab.work(), {"push", "--quiet", lab.path("other/app").string(), "develop:main"});

	const auto seen = lab.observe(lab.remote(), squash);
	LAPILLI_CHECK(seen.observation.relation == Relation::absent && seen.observation.tip_sha == lab.base && seen.reason.empty());
	LAPILLI_CHECK(lab.observe(lab.remote("other/app"), squash).observation.relation == Relation::exact);
	LAPILLI_CHECK(lab.observe(lab.remote("acme/app", "refs/heads/develop"), squash).observation.relation == Relation::exact);
}

LAPILLI_TEST("a test merge commit outside refs/heads is absent") {
	Lab lab;
	lab.git(lab.work(), {"checkout", "--quiet", "--detach"});
	const auto test_merge = lab.commit("test merge");
	lab.git(lab.work(), {"push", "--quiet", "origin", "HEAD:refs/pull/1/merge"});
	const auto seen = lab.observe(lab.remote(), test_merge);
	LAPILLI_CHECK(seen.observation.relation == Relation::absent);
	LAPILLI_CHECK_EQ(seen.record["ancestry"].get<std::string>(), std::string("not-in-history"));
}

LAPILLI_TEST("a squash removed by a force push is absent even when the store still has it") {
	Lab lab;
	const auto squash = lab.commit("squash");
	lab.commit("later");
	lab.git(lab.work(), {"push", "--quiet", "origin", "main"});
	LAPILLI_CHECK(lab.observe(lab.remote(), squash).observation.relation == Relation::contains);
	lab.git(lab.work(), {"reset", "--quiet", "--hard", lab.base});
	const auto rewritten = lab.commit("rewritten");
	lab.git(lab.work(), {"push", "--quiet", "--force", "origin", "main"});
	const auto seen = lab.observe(lab.remote(), squash);
	LAPILLI_CHECK(seen.observation.relation == Relation::absent && seen.observation.tip_sha == rewritten);
	LAPILLI_CHECK_EQ(seen.record["ancestry"].get<std::string>(), std::string("not-ancestor-of-tip"));
}

LAPILLI_TEST("anything that cannot be read is unknown with a reason, never absent") {
	Lab lab;
	const auto unknown = [&lab](const RegisteredRemote& remote, const std::string& sha, std::chrono::milliseconds limit = std::chrono::seconds(30)) {
		const auto seen = lab.observe(remote, sha, limit);
		LAPILLI_CHECK(seen.observation.relation == Relation::unknown);
		LAPILLI_CHECK_EQ(seen.record["reason"].get<std::string>(), seen.reason);
		return seen.reason;
	};
	const std::string missing(40, 'f');
	LAPILLI_CHECK_EQ(unknown(lab.remote("acme/app", "refs/heads/gone"), missing), std::string("ref-missing"));
	LAPILLI_CHECK_EQ(unknown(lab.remote("acme/app", "refs/tags/v1"), missing), std::string("invalid-query"));
	LAPILLI_CHECK_EQ(unknown(lab.remote(), lab.base.substr(0, 7)), std::string("invalid-query"));
	LAPILLI_CHECK_EQ(unknown(lab.remote(), missing, std::chrono::milliseconds(0)), std::string("timed-out"));

	//登録した repo と URL が食い違う・許していない protocol
	auto crossed = lab.remote();
	crossed.target.repo = "acme/other";
	LAPILLI_CHECK_EQ(unknown(crossed, lab.base), std::string("remote-url-mismatch"));
	auto shell = lab.remote();
	shell.url = "ext::sh -c touch% " + (lab.root / "pwned").string() + "% /acme/app";
	LAPILLI_CHECK_EQ(unknown(shell, lab.base), std::string("remote-unreachable"));
	LAPILLI_CHECK(!fs::exists(lab.root / "pwned"));
	auto option = lab.remote();
	option.url = "--upload-pack=touch " + (lab.root / "pwned").string() + "/acme/app";
	LAPILLI_CHECK_EQ(unknown(option, lab.base), std::string("remote-unreachable"));

	//浅い origin では、無いことを確かめられない
	const auto later = lab.commit("later");
	lab.git(lab.work(), {"push", "--quiet", "origin", "main"});
	fs::create_directories(lab.path("shallow/app").parent_path());
	lab.git(lab.root, {"clone", "--quiet", "--bare", "--depth", "1", lab.remote().url, lab.path("shallow/app").string()});
	LAPILLI_CHECK(lab.observe(lab.remote("shallow/app"), later).observation.relation == Relation::exact);
	const auto reason = unknown(lab.remote("shallow/app"), lab.base);
	LAPILLI_CHECK(reason == "shallow-history" || reason == "history-unreadable");

	//消えた remote
	LAPILLI_CHECK(lab.observe(lab.remote(), lab.base).observation.relation == Relation::contains);
	fs::remove_all(lab.path("acme/app"));
	LAPILLI_CHECK_EQ(unknown(lab.remote(), lab.base), std::string("remote-unreachable"));
}
