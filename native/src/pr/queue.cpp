// Domain: governance
// PR のキューと Markdown (TS 版 queue.ts・render.ts・chat-read-models.ts の写し)。説明は queue.hpp。
#include "pr/queue.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <map>

namespace concordia::pr {

using lapilli::json::Json;

namespace {

int priority(Bucket bucket) {
	switch (bucket) {
	case Bucket::ready:
		return 0;
	case Bucket::in_progress:
		return 1;
	case Bucket::needs_review:
		return 2;
	}
	return 2;
}

bool queue_before(const PrRecord& a, const PrRecord& b) {
	const int pa = priority(bucket_of(a.review_state));
	const int pb = priority(bucket_of(b.review_state));
	if (pa != pb) return pa < pb;
	const int fa = a.ci_status == "failure" ? 0 : 1;
	const int fb = b.ci_status == "failure" ? 0 : 1;
	if (fa != fb) return fa < fb;
	return b.updated_at < a.updated_at;
}

std::vector<PrRecord>& slot(PrQueue& queue, Bucket bucket) {
	switch (bucket) {
	case Bucket::ready:
		return queue.ready;
	case Bucket::in_progress:
		return queue.in_progress;
	case Bucket::needs_review:
		return queue.needs_review;
	}
	return queue.needs_review;
}

const char* ci_mark(const std::string& ci) {
	if (ci == "success") return "✅";
	if (ci == "failure") return "❌";
	if (ci == "pending") return "🟡";
	return "";
}

std::string line_of(const PrRecord& row, const RenderOptions& options, bool with_mention) {
	const std::string ref = row.repo_origin + "#" + std::to_string(row.number);
	const std::string title = lapilli::text::js_slice(row.title.empty() ? std::string("(no title)") : row.title, 0, 80);
	const std::string who = row.persona_name && !row.persona_name->empty() ? " - " + *row.persona_name : std::string();
	const std::string ci = ci_mark(row.ci_status);
	std::optional<std::string> mention;
	if (with_mention && options.mention_for) mention = options.mention_for(row);
	const std::string owner = mention && !mention->empty() ? " 担当 " + *mention : std::string();
	const std::string link = row.url && !row.url->empty() ? " <" + *row.url + ">" : std::string();
	return "- `" + ref + "` " + title + who + (ci[0] ? std::string(" ") + ci : std::string()) + owner + link;
}

void section(std::vector<std::string>& out, const std::string& title, const std::vector<PrRecord>& rows, std::size_t limit,
	const RenderOptions& options, bool with_mention) {
	if (rows.empty()) return;
	out.push_back("### " + title + " (" + std::to_string(rows.size()) + ")");
	for (std::size_t i = 0; i < rows.size() && i < limit; ++i) out.push_back(line_of(rows[i], options, with_mention));
	if (rows.size() > limit) out.push_back("- ...残り" + std::to_string(rows.size() - limit) + "件");
}

Json counts_json(const PrQueue& queue) {
	Json counts = Json::object();
	counts["ready"] = queue.ready.size();
	counts["needs_review"] = queue.needs_review.size();
	counts["in_progress"] = queue.in_progress.size();
	counts["merged_recent"] = queue.merged_recent.size();
	counts["total_active"] = queue.queue.size();
	return counts;
}

} // namespace

Bucket bucket_of(const std::string& review_state) {
	if (review_state == "approved") return Bucket::ready;
	if (review_state == "reviewing" || review_state == "changes_requested") return Bucket::in_progress;
	return Bucket::needs_review;
}

const char* bucket_name(Bucket bucket) {
	switch (bucket) {
	case Bucket::ready:
		return "ready";
	case Bucket::in_progress:
		return "in_progress";
	case Bucket::needs_review:
		return "needs_review";
	}
	return "needs_review";
}

PrQueue build_queue(PrRecordsRepository& repo, std::int64_t now_sec, std::int64_t merged_recent_limit) {
	PrQueue queue;
	auto active = repo.list_active();
	queue.merged_recent = repo.list_recently_merged(merged_recent_limit);
	for (const auto& row : active) slot(queue, bucket_of(row.review_state)).push_back(row);
	queue.queue = std::move(active);
	std::stable_sort(queue.queue.begin(), queue.queue.end(), queue_before);
	queue.generated_at = now_sec;
	return queue;
}

PrQueue filter_queue(const PrQueue& queue, const std::string& repo, const std::string& author) {
	if (repo.empty() && author.empty()) return queue;
	const auto match = [&](const PrRecord& row) {
		return (repo.empty() || row.repo_origin == repo) && (author.empty() || row.author_session_id == author);
	};
	const auto keep = [&](const std::vector<PrRecord>& rows) {
		std::vector<PrRecord> out;
		std::copy_if(rows.begin(), rows.end(), std::back_inserter(out), match);
		return out;
	};
	PrQueue out;
	out.generated_at = queue.generated_at;
	out.ready = keep(queue.ready);
	out.needs_review = keep(queue.needs_review);
	out.in_progress = keep(queue.in_progress);
	out.merged_recent = keep(queue.merged_recent);
	out.queue = keep(queue.queue);
	return out;
}

Json queue_json(const PrQueue& queue) {
	Json out = Json::object();
	out["generated_at"] = queue.generated_at;
	//TS 版の counts は絞り込みの無いときも同じ数え方 (total_active は active の件数 = queue の件数)
	out["counts"] = counts_json(queue);
	Json grouped = Json::object();
	grouped["ready"] = records_json(queue.ready);
	grouped["needs_review"] = records_json(queue.needs_review);
	grouped["in_progress"] = records_json(queue.in_progress);
	grouped["merged_recent"] = records_json(queue.merged_recent);
	out["grouped"] = std::move(grouped);
	out["queue"] = records_json(queue.queue);
	return out;
}

std::string render_queue_markdown(const PrQueue& queue, const RenderOptions& options) {
	std::vector<std::string> lines;
	lines.push_back("## " + options.heading);
	lines.push_back("- active " + std::to_string(queue.queue.size()) + " 件 (マージ可 " + std::to_string(queue.ready.size()) +
		" / レビュー待ち " + std::to_string(queue.needs_review.size()) + " / 進行中 " + std::to_string(queue.in_progress.size()) + ")");
	if (options.show_timestamp) lines.push_back("- 更新: <t:" + std::to_string(queue.generated_at) + ":R>");
	if (queue.queue.empty()) {
		lines.emplace_back();
		lines.emplace_back("_対応待ちの PR はありません_");
	} else {
		lines.emplace_back();
		section(lines, "✅ マージ可", queue.ready, options.per_section, options, true);
		section(lines, "🔍 レビュー待ち", queue.needs_review, options.per_section, options, true);
		section(lines, "🛠 進行中", queue.in_progress, options.per_section, options, true);
	}
	if (!queue.merged_recent.empty()) {
		lines.emplace_back();
		section(lines, "🎉 最近マージ", queue.merged_recent, options.merged_limit, options, false);
	}
	if (!queue.queue.empty()) {
		lines.emplace_back();
		section(lines, "📚 全アクティブPR", queue.queue, options.all_active_limit, options, true);
	}
	std::string out;
	for (std::size_t i = 0; i < lines.size(); ++i) out += (i ? "\n" : "") + lines[i];
	return out;
}

std::string truncate_for_discord(const std::string& text, std::size_t limit) {
	using lapilli::text::js_length;
	if (js_length(text) <= limit) return text;
	const std::string marker = "\n...(truncated)";
	const std::size_t budget = limit - js_length(marker);
	const std::string head = lapilli::text::js_slice(text, 0, static_cast<std::int64_t>(budget));
	//lastIndexOf("\n") は UTF-16 の位置で比べる (改行は 1 単位なので、手前の文字の UTF-16 の長さで数える)
	const auto at = head.rfind('\n');
	const bool cut = at != std::string::npos && static_cast<double>(js_length(head.substr(0, at))) > static_cast<double>(budget) * 0.5;
	return (cut ? head.substr(0, at) : head) + marker;
}

std::string queue_channel_content(const PrQueue& queue, const std::function<std::optional<std::string>(const std::string&)>& channel_for) {
	std::map<std::string, std::optional<std::string>> channels;
	const auto visit = [&](const std::vector<PrRecord>& rows) {
		for (const auto& row : rows) {
			if (!row.author_session_id || row.author_session_id->empty() || channels.count(*row.author_session_id)) continue;
			channels[*row.author_session_id] = channel_for(*row.author_session_id);
		}
	};
	visit(queue.queue);
	visit(queue.merged_recent);
	RenderOptions options;
	options.mention_for = [&channels](const PrRecord& row) -> std::optional<std::string> {
		if (!row.author_session_id || row.author_session_id->empty()) return std::nullopt;
		const auto found = channels.find(*row.author_session_id);
		if (found == channels.end() || !found->second || found->second->empty()) return std::nullopt;
		return "<#" + *found->second + ">";
	};
	return truncate_for_discord(render_queue_markdown(queue, options));
}

} // namespace concordia::pr
