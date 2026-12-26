// Domain: ana-engine
#include "ana/evidence/git_remote.hpp"

#include "shared/iso_time.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>
#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <sstream>
#include <system_error>

namespace concordia::ana {

namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

constexpr const char* kTipRef = "refs/observed/tip";

//照会 1 回。段ごとに、確かめられなければ理由を返して止まる
class Observation {
public:
	Observation(const GitRemoteOptions& options, const RegisteredRemote& remote, const std::string& commit, milliseconds time_limit)
		: options_(options), remote_(remote), commit_(commit), deadline_(steady_clock::now() + time_limit) {}

	Relation relation = Relation::unknown;
	std::optional<std::string> tip;
	std::string ancestry = "not-checked";	//祖先の判定の結果

	//unknown の理由。空なら relation が決まった
	std::string run() {
		if (!is_commit(commit_) || !remote_.target.remote_ref.starts_with("refs/heads/") || !is_id(remote_.target.remote_id)) return "invalid-query";
		if (auto reason = check_url(); !reason.empty()) return reason;
		if (auto reason = read_tip(); !reason.empty()) return reason;
		if (*tip == commit_) return decide(Relation::exact, "same-commit");
		if (tip->size() != commit_.size()) return "object-format-mismatch";
		return search_history();
	}

private:
	std::string decide(Relation value, std::string how) {
		relation = value;
		ancestry = std::move(how);
		return {};
	}

	lapilli::process::Result git(std::vector<std::string> args, std::optional<std::string> input = std::nullopt) const {
		lapilli::process::Spec spec;
		spec.argv = {options_.git, "-c", "http.followRedirects=false", "-c", "gc.autoDetach=false", "-c", "maintenance.autoDetach=false"};
		spec.argv.insert(spec.argv.end(), std::make_move_iterator(args.begin()), std::make_move_iterator(args.end()));
		spec.env = {{"GIT_ALLOW_PROTOCOL", options_.allowed_protocols}, {"GIT_TERMINAL_PROMPT", "0"}, {"GCM_INTERACTIVE", "never"}, {"GIT_NO_REPLACE_OBJECTS", "1"},
			{"LC_ALL", "C"}};
		//呼び出し元の git の作業場所を継がない (work の clone を指していると、そこへ書いてしまう)
		spec.env_remove = {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR", "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES", "GIT_NAMESPACE",
			"GIT_SHALLOW_FILE"};
		spec.stdin_data = std::move(input);
		//0 以下は「上限なし」の意味になる
		spec.timeout = std::max(milliseconds(1), std::chrono::duration_cast<milliseconds>(deadline_ - steady_clock::now()));
		spec.max_stdout = 1u << 20;
		spec.max_stderr = 64u << 10;
		spec.stderr_tail_only = true;
		return lapilli::process::run(spec);
	}
	lapilli::process::Result in_store(std::vector<std::string> args, std::optional<std::string> input = std::nullopt) const {
		args.insert(args.begin(), "--git-dir=" + lapilli::fs::to_utf8(store_));
		return git(std::move(args), std::move(input));
	}
	static std::string failure(const lapilli::process::Result& result, const char* reason) { return result.timed_out ? "timed-out" : reason; }

	//git の設定 (url.*.insteadOf) で書き換わった後の URL が、登録した repo を指しているか
	std::string check_url() const {
		const auto resolved = git({"ls-remote", "--get-url", "--", remote_.url});
		if (!resolved.ok()) return failure(resolved, "git-unavailable");
		std::string url = lapilli::text::ascii_lower(lapilli::text::js_trim(resolved.out));
		while (url.ends_with('/')) url.pop_back();
		if (url.ends_with(".git")) url.resize(url.size() - 4);
		const std::string repo = lapilli::text::ascii_lower(remote_.target.repo);
		if (repo.empty() || !(url.ends_with("/" + repo) || url.ends_with(":" + repo))) return "remote-url-mismatch";
		return {};
	}

	std::string read_tip() {
		const auto listed = git({"ls-remote", "--heads", "--", remote_.url, remote_.target.remote_ref});
		if (!listed.ok()) return failure(listed, "remote-unreachable");
		//引数は末尾一致の絞り込みなので、完全な ref の行だけを採る
		std::istringstream lines(listed.out);
		for (std::string sha, ref; lines >> sha >> ref;) {
			if (ref == remote_.target.remote_ref && is_commit(sha)) tip = sha;
		}
		return tip ? std::string() : "ref-missing";
	}

	std::string search_history() {
		store_ = options_.store_dir / (remote_.target.remote_id + ".git");
		std::error_code ec;
		if (!std::filesystem::exists(store_ / "HEAD", ec)) {
			std::filesystem::create_directories(store_, ec);
			const auto created = git({"init", "--quiet", "--bare", "--template=", commit_.size() == 64 ? "--object-format=sha256" : "--object-format=sha1", "--", lapilli::fs::to_utf8(store_)});
			if (!created.ok()) return failure(created, "store-unavailable");
		}
		const auto fetched = in_store({"fetch", "--quiet", "--no-tags", "--no-recurse-submodules", "--no-write-fetch-head", "--", remote_.url,
			"+" + remote_.target.remote_ref + ":" + kTipRef});
		if (!fetched.ok()) return failure(fetched, "history-unreadable");
		//ls-remote の後に進んでいたら、履歴を読めた方の先端を観測値にする
		const auto parsed = in_store({"rev-parse", "--verify", "--is-shallow-repository", kTipRef});
		std::istringstream lines(parsed.out);
		std::string shallow;
		std::string fetched_tip;
		if (!parsed.ok() || !(lines >> shallow >> fetched_tip) || !is_commit(fetched_tip)) return failure(parsed, "history-unreadable");
		tip = fetched_tip;
		if (shallow != "false") return "shallow-history";
		if (*tip == commit_) return decide(Relation::exact, "same-commit");

		const auto object = in_store({"cat-file", "--batch-check"}, commit_ + "\n");
		if (!object.ok()) return failure(object, "history-unreadable");
		//全履歴を取った置き場に無い: どの ref にも無いか、試行 merge のように対象の外にだけある
		if (object.out == commit_ + " missing\n") return decide(Relation::absent, "not-in-history");
		if (!object.out.starts_with(commit_ + " commit ")) return "not-a-commit";
		const auto ancestor = in_store({"merge-base", "--is-ancestor", commit_, *tip});
		if (ancestor.ok()) return decide(Relation::contains, "ancestor-of-tip");
		if (!ancestor.spawn_error && !ancestor.timed_out && ancestor.exit_code == 1) return decide(Relation::absent, "not-ancestor-of-tip");
		return failure(ancestor, "history-unreadable");
	}

	const GitRemoteOptions& options_;
	const RegisteredRemote& remote_;
	const std::string& commit_;
	steady_clock::time_point deadline_;
	std::filesystem::path store_;
};

} // namespace

GitRemote::GitRemote(GitRemoteOptions options) : options_(std::move(options)) {
	if (!options_.now) options_.now = shared::now_ms;
}

RemoteReading GitRemote::observe(const RegisteredRemote& remote, const std::string& commit, const std::string& publication_id, milliseconds time_limit) {
	const std::int64_t started_at = options_.now();
	Observation observation(options_, remote, commit, time_limit);
	RemoteReading out;
	{
		std::unique_lock lock(mutex_, time_limit);
		out.reason = lock ? observation.run() : "timed-out";
	}

	auto& o = out.observation;
	o.repo_id = remote.target.repo_id;
	o.remote_id = remote.target.remote_id;
	o.ref = remote.target.remote_ref;
	o.tip_sha = observation.tip;
	o.looked_for_sha = commit;
	o.for_publication_id = publication_id;
	o.relation = observation.relation;
	o.verified_at = options_.now();

	out.record = Json{{"targetId", remote.target.target_id}, {"repoId", o.repo_id}, {"remoteId", o.remote_id}, {"ref", o.ref}, {"publicationId", publication_id},
		{"lookedForSha", commit}, {"relation", std::string(name_of(o.relation))}, {"ancestry", observation.ancestry}, {"startedAt", format_time(started_at)},
		{"verifiedAt", format_time(o.verified_at)}};
	if (o.tip_sha) out.record["tipSha"] = *o.tip_sha;
	if (!out.reason.empty()) out.record["reason"] = out.reason;
	o.proof = "observation-" + lapilli::crypto::sha256_hex(lapilli::json::stringify(out.record));
	return out;
}

} // namespace concordia::ana
