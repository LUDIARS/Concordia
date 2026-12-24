// Domain: governance
// @spec Develop confirm flow
#include "release/clones.hpp"

#include <lapilli/fs.hpp>
#include <lapilli/json.hpp>
#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

namespace concordia::release {

namespace fs = std::filesystem;

namespace {

std::string join_path(const std::string& root, const std::string& a, const std::string& b = {}) {
	fs::path path = lapilli::fs::from_utf8(root);
	path /= lapilli::fs::from_utf8(a);
	if (!b.empty()) path /= lapilli::fs::from_utf8(b);
	return lapilli::fs::to_utf8(path.lexically_normal());
}

bool has_git_marker(const std::string& dir) {
	std::error_code ec;
	return fs::exists(lapilli::fs::from_utf8(dir) / ".git", ec);
}

std::string joined(const std::string& program, const std::vector<std::string>& args) {
	std::string out = program;
	for (const auto& arg : args) out += " " + arg;
	return out;
}

GitResult failure(std::string error) { return GitResult{false, "", std::move(error)}; }

} // namespace

ClonePaths resolve_clone_paths(const std::string& repo_name, const std::vector<std::string>& workspace_roots) {
	ClonePaths out;
	for (const auto& root : workspace_roots) {
		if (!out.main) {
			const auto candidate = join_path(root, repo_name);
			if (has_git_marker(candidate)) out.main = candidate;
		}
		if (!out.develop) {
			const auto candidate = join_path(root, kDevelopDir, repo_name);
			if (has_git_marker(candidate)) out.develop = candidate;
		}
		if (out.main && out.develop) break;
	}
	return out;
}

std::string repo_name_from_origin(const std::string& repo_origin) {
	const auto at = repo_origin.rfind('/');
	return at == std::string::npos ? repo_origin : repo_origin.substr(at + 1);
}

bool is_safe_repo_name(const std::string& value) {
	const auto length = lapilli::text::js_length(value);
	return length > 0 && length <= 200 && value != "." && value != ".." && value.find('/') == std::string::npos &&
		value.find('\\') == std::string::npos && value.find(':') == std::string::npos && value.find('\0') == std::string::npos;
}

bool is_safe_repo_origin(const std::string& value) {
	const auto parts = lapilli::text::js_split(value, "/");
	if (parts.size() > 2) return false;
	for (const auto& part : parts) {
		if (!is_safe_repo_name(part)) return false;
	}
	return true;
}

GitCommand git_process_command(std::chrono::milliseconds timeout) {
	return [timeout](const std::string& cwd, const std::vector<std::string>& args) {
		lapilli::process::Spec spec;
		spec.argv = {"git"};
		spec.argv.insert(spec.argv.end(), args.begin(), args.end());
		spec.cwd = lapilli::fs::from_utf8(cwd);
		spec.timeout = timeout;
		spec.max_stdout = 1u << 20;
		spec.max_stderr = 64u << 10;
		spec.stderr_tail_only = true;
		const auto result = lapilli::process::run(spec);
		if (result.spawn_error) return failure("spawn git " + result.spawn_error->errno_name);
		if (result.ok()) return GitResult{true, lapilli::text::js_trim(result.out), std::nullopt};
		//TS 版: (err.stderr || err.message || "git failed").trim()
		if (!result.err.empty()) return failure(lapilli::text::js_trim(result.err));
		return failure("Command failed: " + joined("git", args));
	};
}

bool is_dirty(const GitCommand& git, const std::string& cwd) {
	const auto result = git(cwd, {"status", "--porcelain"});
	return result.ok && !result.stdout_text.empty();
}

GitResult sync_develop_clone(const GitCommand& git, const std::string& cwd) {
	if (is_dirty(git, cwd)) return failure("develop クローンに未コミットの変更があります (自動同期を中止しました)");
	for (const auto& args : std::vector<std::vector<std::string>>{{"fetch", "origin", "develop"}, {"checkout", "develop"}, {"reset", "--hard", "origin/develop"}}) {
		auto result = git(cwd, args);
		if (!result.ok) return result;
	}
	return git(cwd, {"rev-parse", "HEAD"});
}

GitResult promote_develop_to_main(const GitCommand& git, const std::string& cwd, const std::string& approved_develop_sha) {
	static const std::regex kSha("^[0-9a-fA-F]{40}$");
	if (!std::regex_match(approved_develop_sha, kSha)) return failure("承認済み develop SHA が不正です");
	auto fetched = git(cwd, {"fetch", "origin", "main", "develop"});
	if (!fetched.ok) return fetched;
	auto actual = git(cwd, {"rev-parse", "origin/develop"});
	if (!actual.ok) return actual;
	if (lapilli::text::ascii_lower(actual.stdout_text) != lapilli::text::ascii_lower(approved_develop_sha)) {
		return failure("develop HEAD が確認開始時から変わりました (approved=" + lapilli::text::js_slice(approved_develop_sha, 0, 12) +
			", current=" + lapilli::text::js_slice(actual.stdout_text, 0, 12) + ")");
	}
	auto expected_main = git(cwd, {"rev-parse", "origin/main"});
	if (!expected_main.ok) return expected_main;
	const auto ancestor = git(cwd, {"merge-base", "--is-ancestor", expected_main.stdout_text, approved_develop_sha});
	if (!ancestor.ok) {
		return failure("main が develop から分岐しています (ff できません)。 main に直接入った変更が無いか確認してください");
	}
	auto pushed = git(cwd, {"push", "--force-with-lease=refs/heads/main:" + expected_main.stdout_text, "origin", approved_develop_sha + ":refs/heads/main"});
	if (!pushed.ok) return pushed;
	return GitResult{true, approved_develop_sha, std::nullopt};
}

GitResult sync_main_clone(const GitCommand& git, const std::string& cwd) {
	auto fetched = git(cwd, {"fetch", "origin", "main"});
	if (!fetched.ok) return fetched;
	if (is_dirty(git, cwd)) return failure("main クローンに未コミットの変更があるため reset を見送りました (手動で同期してください)");
	const auto branch = git(cwd, {"rev-parse", "--abbrev-ref", "HEAD"});
	if (branch.ok && branch.stdout_text != "main") {
		return failure("main クローンが " + branch.stdout_text + " を checkout 中のため reset を見送りました");
	}
	auto reset = git(cwd, {"reset", "--hard", "origin/main"});
	if (!reset.ok) return reset;
	return git(cwd, {"rev-parse", "HEAD"});
}

NpmInvocation create_npm_invocation(const std::vector<std::string>& args, bool windows, const std::function<std::optional<std::string>(const char*)>& env) {
	if (!windows) return {"npm", args};
	auto com_spec = env("ComSpec");
	if (!com_spec) com_spec = env("COMSPEC");
	if (!com_spec) throw std::runtime_error("ComSpec is not set; cannot launch npm.cmd on Windows");
	NpmInvocation out{*com_spec, {"/d", "/s", "/c", "npm.cmd"}};
	out.args.insert(out.args.end(), args.begin(), args.end());
	return out;
}

NpmCommand npm_process_command() {
	return [](const std::string& cwd, const std::vector<std::string>& args, std::chrono::milliseconds timeout) {
#ifdef _WIN32
		constexpr bool windows = true;
#else
		constexpr bool windows = false;
#endif
		const auto invocation = create_npm_invocation(args, windows, [](const char* name) -> std::optional<std::string> {
			const char* value = std::getenv(name);
			return value ? std::optional<std::string>(value) : std::nullopt;
		});
		lapilli::process::Spec spec;
		spec.argv = {invocation.executable};
		spec.argv.insert(spec.argv.end(), invocation.args.begin(), invocation.args.end());
		spec.cwd = lapilli::fs::from_utf8(cwd);
		spec.timeout = timeout;
		spec.capture_stdout = false;	//npm の出力は大きい。失敗の文言は stderr の末尾で足りる
		spec.max_stderr = 64u << 10;
		spec.stderr_tail_only = true;
		const auto result = lapilli::process::run(spec);
		if (result.spawn_error) throw NpmFailure("", "spawn " + invocation.executable + " " + result.spawn_error->errno_name);
		if (!result.ok()) throw NpmFailure(result.err, "Command failed: " + joined(invocation.executable, invocation.args));
	};
}

bool has_build_script(const std::string& repo_path) {
	std::ifstream file(lapilli::fs::from_utf8(repo_path) / "package.json", std::ios::binary);
	if (!file) return false;
	std::stringstream buffer;
	buffer << file.rdbuf();
	const auto parsed = lapilli::json::try_parse(buffer.str());
	if (!parsed || !parsed->is_object()) return false;
	const auto scripts = parsed->find("scripts");
	if (scripts == parsed->end() || !scripts->is_object()) return false;
	const auto build = scripts->find("build");
	return build != scripts->end() && build->is_string() && !lapilli::text::js_trim(build->get<std::string>()).empty();
}

BuildResult build_clone(const std::string& repo_path, const NpmCommand& npm) {
	if (!has_build_script(repo_path)) return {true, false, std::nullopt};
	try {
		npm(repo_path, {"ci"}, kBuildTimeout);
		npm(repo_path, {"run", "build"}, kBuildTimeout);
		return {true, true, std::nullopt};
	} catch (const NpmFailure& error) {
		//TS 版: (err.stderr || err.message || "build failed").trim().slice(-1500)
		const std::string source = !error.stderr_text.empty() ? error.stderr_text : std::string(error.what());
		return {false, true, lapilli::text::js_slice(lapilli::text::js_trim(source.empty() ? "build failed" : source), -1500)};
	} catch (const std::exception& error) {
		const std::string source = error.what();
		return {false, true, lapilli::text::js_slice(lapilli::text::js_trim(source.empty() ? "build failed" : source), -1500)};
	}
}

} // namespace concordia::release
