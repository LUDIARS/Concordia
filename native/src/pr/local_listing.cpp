// Domain: governance
// Revisor の local PR の一覧の Markdown (TS 版 local-pr-listing.ts の写し)。説明は local_listing.hpp。
#include "pr/local_listing.hpp"

#include "pr/normalize.hpp"
#include "shared/repo_origin.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::pr {

namespace {

constexpr std::size_t kDefaultOpenLimit = 15;
constexpr std::size_t kMergedRecentLimit = 5;
const std::vector<std::string> kUrgency = {"action_required", "failed", "running", "queued", "test_ok"};

std::string escape_inline_markdown(std::string_view value) {
	std::string step;
	//制御文字の並び ([\u0000-\u001f\u007f]+) は空白 1 つに
	for (std::size_t i = 0; i < value.size();) {
		const auto c = static_cast<unsigned char>(value[i]);
		if (c < 0x20 || c == 0x7f) {
			while (i < value.size() && (static_cast<unsigned char>(value[i]) < 0x20 || static_cast<unsigned char>(value[i]) == 0x7f)) ++i;
			step += ' ';
			continue;
		}
		step += value[i++];
	}
	std::string out;
	for (const char c : step) {
		switch (c) {
		case '@':
			out += "@​";
			break;
		case '&':
			out += "&amp;";
			break;
		case '<':
			out += "&lt;";
			break;
		case '>':
			out += "&gt;";
			break;
		case '\\':
		case '`':
		case '*':
		case '_':
		case '{':
		case '}':
		case '[':
		case ']':
		case '(':
		case ')':
		case '#':
		case '+':
		case '.':
		case '!':
		case '|':
		case '~':
		case '-':
			out += '\\';
			out += c;
			break;
		default:
			out += c;
		}
	}
	return lapilli::text::js_trim(out);
}

std::string check_status_mark(const std::string& status) {
	if (status == "action_required") return "⚠️";
	if (status == "failed") return "❌";
	if (status == "running") return "🔄";
	if (status == "queued") return "⏳";
	if (status == "test_ok") return "✅";
	return escape_inline_markdown(status);
}

std::string display_repository(const std::string& repository) {
	const auto normalized = shared::normalize_repo_origin(repository);
	return is_owner_repo(normalized) ? escape_inline_markdown(normalized) : std::string("(unknown repository)");
}

std::string number_text(double number) { return lapilli::json::number_to_js_string(number); }

std::string describe_line(const LocalPr& pr) {
	const std::string lane = pr.review_lane == "fast" ? " / fast" : "";
	const std::string title = lapilli::text::js_trim(pr.title).empty() ? std::string("(no title)") : escape_inline_markdown(pr.title);
	const std::string head = lapilli::text::js_trim(pr.head_ref).empty() ? std::string("(no branch)") : escape_inline_markdown(pr.head_ref);
	return "- " + check_status_mark(pr.check_status) + " #" + number_text(pr.number) + " " + display_repository(pr.repository) + " " + head +
		" — " + title + " (" + escape_inline_markdown(pr.check_status) + lane + ")";
}

bool matches_repository(const LocalPr& pr, const std::string& repository) {
	return lapilli::text::ascii_lower(shared::normalize_repo_origin(pr.repository)) ==
		lapilli::text::ascii_lower(shared::normalize_repo_origin(repository));
}

std::optional<std::string> scope_of(const LocalPrListOptions& options) {
	if (!options.repository) return std::nullopt;
	auto trimmed = lapilli::text::js_trim(*options.repository);
	if (trimmed.empty()) return std::nullopt;
	return trimmed;
}

std::size_t urgency_of(const std::string& status) {
	const auto found = std::find(kUrgency.begin(), kUrgency.end(), status);
	return found == kUrgency.end() ? kUrgency.size() : static_cast<std::size_t>(found - kUrgency.begin());
}

std::string heading_failure(std::string_view reason) {
	return "## Revisor local PR 一覧\n" + std::string(kRevisorPrGuidance) + "\n\n" + std::string(reason);
}

} // namespace

std::string render_local_pr_list_markdown(const std::vector<LocalPr>& prs, const LocalPrListOptions& options) {
	const auto repository = scope_of(options);
	std::vector<LocalPr> scoped;
	for (const auto& pr : prs) {
		if (!repository || matches_repository(pr, *repository)) scoped.push_back(pr);
	}
	std::vector<LocalPr> open;
	std::vector<LocalPr> merged;
	for (const auto& pr : scoped) {
		if (pr.status == "open") open.push_back(pr);
		if (pr.status == "merged") merged.push_back(pr);
	}
	std::stable_sort(merged.begin(), merged.end(),
		[](const LocalPr& a, const LocalPr& b) { return taskflow::locale_compare(b.updated_at, a.updated_at) < 0; });
	if (merged.size() > kMergedRecentLimit) merged.resize(kMergedRecentLimit);
	//要対応が埋もれないよう、件数ではなく状態で並べる
	std::stable_sort(open.begin(), open.end(), [](const LocalPr& a, const LocalPr& b) {
		const auto ua = urgency_of(a.check_status);
		const auto ub = urgency_of(b.check_status);
		if (ua != ub) return ua < ub;
		return taskflow::locale_compare(b.updated_at, a.updated_at) < 0;
	});
	std::size_t limit = kDefaultOpenLimit;
	if (options.limit && lapilli::js_math::js_is_integer(*options.limit) && *options.limit >= 0) limit = static_cast<std::size_t>(*options.limit);
	const std::size_t shown = std::min(limit, open.size());
	const std::string scope_label = repository ? " — " + display_repository(*repository) : std::string();

	std::vector<std::string> lines = {"## Revisor local PR 一覧" + scope_label, std::string(kRevisorPrGuidance), "",
		"**open: " + std::to_string(open.size()) + " 件**"};
	if (shown == 0) {
		lines.emplace_back("- open な local PR はありません");
	} else {
		for (std::size_t i = 0; i < shown; ++i) lines.push_back(describe_line(open[i]));
		if (open.size() > shown) {
			lines.push_back("- …他 " + std::to_string(open.size() - shown) + " 件 (表示上限 " + std::to_string(limit) + " 件)");
		}
	}
	if (!merged.empty()) {
		lines.emplace_back();
		lines.push_back("**直近 merged (" + std::to_string(merged.size()) + " 件)**");
		for (const auto& pr : merged) {
			const std::string title = lapilli::text::js_trim(pr.title).empty() ? std::string("(no title)") : escape_inline_markdown(pr.title);
			lines.push_back("- ✔ #" + number_text(pr.number) + " " + display_repository(pr.repository) + " — " + title);
		}
	}
	std::string out;
	for (std::size_t i = 0; i < lines.size(); ++i) out += (i ? "\n" : "") + lines[i];
	return out;
}

LocalPrDigest build_local_pr_digest(const std::function<std::vector<LocalPr>()>& list, const LocalPrListOptions& options) {
	LocalPrDigest digest;
	if (!list) {
		digest.markdown = heading_failure("Revisor がこの構成では有効になっていません (reader 未注入)。");
		digest.error = "revisor_not_configured";
		return digest;
	}
	try {
		const auto prs = list();
		digest.markdown = render_local_pr_list_markdown(prs, options);
		const auto repository = scope_of(options);
		digest.open_count = static_cast<std::int64_t>(std::count_if(prs.begin(), prs.end(), [&](const LocalPr& pr) {
			return pr.status == "open" && (!repository || matches_repository(pr, *repository));
		}));
	} catch (const std::exception&) {
		digest.markdown = heading_failure("Revisor から一覧を取得できませんでした。サービス状態を確認してください。");
		digest.open_count = 0;
		digest.error = "revisor_request_failed";
	}
	return digest;
}

bool is_valid_repository_filter(const std::string& repository) {
	if (lapilli::text::js_length(repository) > 255 || !is_owner_repo(repository)) return false;
	const auto slash = repository.find('/');
	const auto owner = repository.substr(0, slash);
	const auto name = repository.substr(slash + 1);
	return owner != "." && owner != ".." && name != "." && name != "..";
}

} // namespace concordia::pr
