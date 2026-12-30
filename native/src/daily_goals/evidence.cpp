// Domain: daily-goal-run
#include "daily_goals/evidence.hpp"

#include "http/taskflow_routes.hpp"
#include "shared/iso_time.hpp"

#include <lapilli/process.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::daily_goals {

namespace {

using lapilli::text::js_slice;

constexpr long long kSummaryLimit = 200;

bool is_sha(const std::string& text) {
	return text.size() >= 7 && text.size() <= 40 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); });
}

EvidenceItem local_pr_evidence(const EvidenceLocalPr& pr) {
	const auto at = shared::parse_iso_ms(pr.updated_at);
	return {"revisor:" + pr.id + ":" + pr.status + ":" + pr.check_status, "revisor",
		js_slice("local PR #" + lapilli::json::number_to_js_string(pr.number) + " " + pr.status + "/" + pr.check_status + ": " + pr.title, 0, kSummaryLimit),
		at && *at != 0 ? at : std::nullopt};
}

//同じキーは、最初の場所に最後の中身を置く (TS 版の Map と同じ)
std::vector<EvidenceItem> by_key(const std::vector<EvidenceItem>& items) {
	std::vector<EvidenceItem> out;
	for (const auto& item : items) {
		const auto it = std::find_if(out.begin(), out.end(), [&](const EvidenceItem& seen) { return seen.key == item.key; });
		if (it == out.end()) out.push_back(item);
		else *it = item;
	}
	return out;
}

} // namespace

std::vector<EvidenceItem> parse_commit_log(const std::string& output) {
	std::vector<EvidenceItem> out;
	for (auto line : lapilli::text::split(output, '\n')) {
		if (line.ends_with('\r')) line.pop_back();
		auto parts = lapilli::text::split(line, '\t');
		const auto sha = lapilli::text::js_trim(parts.front());
		if (!is_sha(sha)) continue;
		const double seconds = parts.size() > 1 ? http::js_number(parts[1]).value_or(std::nan("")) : std::nan("");
		parts.erase(parts.begin(), parts.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(parts.size(), 2)));
		out.push_back({"commit:" + sha, "commit", js_slice(lapilli::text::js_trim(lapilli::text::js_join(parts, "\t")), 0, kSummaryLimit),
			std::isfinite(seconds) ? std::optional(static_cast<std::int64_t>(seconds * 1000)) : std::nullopt});
	}
	return out;
}

std::vector<EvidenceItem> pr_evidence(const std::vector<EvidencePr>& rows, std::int64_t since) {
	std::vector<EvidenceItem> out;
	for (const auto& pr : rows) {
		if (pr.updated_at * (pr.updated_at < 1'000'000'000'000 ? 1000 : 1) < since) continue;
		const auto number = std::to_string(pr.number);
		const auto base = "pr:" + pr.repo_origin + "#" + number;
		out.push_back({base + ":" + pr.state, "pr", js_slice("PR #" + number + " " + pr.state + ": " + pr.title, 0, kSummaryLimit), std::nullopt});
		if (!pr.review_state.empty() && pr.review_state != "none") out.push_back({base + ":review:" + pr.review_state, "pr", "PR #" + number + " 審査 " + pr.review_state, std::nullopt});
	}
	return out;
}

std::vector<std::string> commit_log_args(std::int64_t since) {
	return {"log", "--branches", "--since=@" + std::to_string(since / 1000), "--format=%H%x09%ct%x09%s", "-n", "200", "--"};
}

Evidence collect_evidence(const EvidencePorts& ports, const Goal& goal, std::int64_t since, const GitLog* git) {
	std::vector<EvidenceItem> items;
	Evidence out;
	const auto add = [&items](std::vector<EvidenceItem> more) { items.insert(items.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end())); };
	const auto miss = [&out](const char* source) {
		if (std::find(out.unavailable.begin(), out.unavailable.end(), source) == out.unavailable.end()) out.unavailable.emplace_back(source);
	};
	const auto from = [&miss](const char* source, const auto& read) {
		try {
			read();
		} catch (const std::exception&) {
			miss(source);
		}
	};
	if (goal.session_id) {
		miss("git");
		miss("revisor");
		from("pr_records", [&] { add(pr_evidence(ports.prs_by_session(*goal.session_id), since)); });
	} else {
		if (git && !git->ok) miss("git");
		else from("git", [&] { add(parse_commit_log(git ? git->out : ports.git(goal.repo_path, commit_log_args(since)))); });
		std::optional<std::string> origin;
		from("pr_records", [&] { origin = ports.repo_origin(goal.repo_path); });
		if (!origin) {
			miss("pr_records");
			miss("revisor");
		} else {
			from("pr_records", [&] { add(pr_evidence(ports.prs_by_repo(*origin), since)); });
			from("revisor", [&] {
				for (const auto& pr : ports.local_prs(*origin)) {
					if (shared::parse_iso_ms(pr.updated_at).value_or(0) >= since) items.push_back(local_pr_evidence(pr));
				}
			});
		}
	}
	for (const auto& id : goal.task_ids) {
		std::string status = "unknown";
		from("actio", [&] { status = ports.task_status(goal.repo_path, id); });
		out.task_statuses[id] = status;
		if (status == "done" || status == "cancelled") items.push_back({"actio:" + id + ":" + status, "actio", "Actio task " + id + " " + status, std::nullopt});
	}
	out.items = by_key(items);
	return out;
}

std::string run_git(const std::string& repo_path, const std::vector<std::string>& args) {
	lapilli::process::Spec spec;
	spec.argv = {"git", "-C", repo_path};
	spec.argv.insert(spec.argv.end(), args.begin(), args.end());
	spec.timeout = std::chrono::milliseconds(15'000);
	spec.max_stdout = 1u << 20;
	spec.max_stderr = 16u << 10;
	spec.stderr_tail_only = true;
	auto result = lapilli::process::run(spec);
	if (!result.ok()) throw std::runtime_error("git log failed");
	return std::move(result.out);
}

} // namespace concordia::daily_goals
