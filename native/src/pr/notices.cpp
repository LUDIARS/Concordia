// Domain: governance
// Revisor の知らせの受け口と、読み直しの代わり (P7e)。説明は notices.hpp。
#include "pr/notices.hpp"

#include "shared/iso_time.hpp"
#include "shared/number_text.hpp"

#include <chrono>
#include <regex>

namespace concordia::pr {

using lapilli::json::Json;

std::optional<CheckoutPublishedNotice> parse_checkout_published_notice(const std::string& text) {
	if (text.empty()) return std::nullopt;
	static const std::regex skipped(R"(checkout[_\s-]?publish[_\s-]?skipped)", std::regex::icase);
	static const std::regex event(R"(checkout[_\s-]?published)", std::regex::icase);
	static const std::regex advanced(R"(checkout\s*を.*前進させました)");
	static const std::regex label(R"(([A-Za-z0-9._-]+(?:/[A-Za-z0-9._-]+)?)#(\d+))");
	static const std::regex sha(R"((?:^|[^A-Za-z0-9_])([0-9a-f]{7,40})(?![A-Za-z0-9_]))");
	if (std::regex_search(text, skipped)) return std::nullopt;
	if (!std::regex_search(text, event) && !std::regex_search(text, advanced)) return std::nullopt;
	CheckoutPublishedNotice out;
	std::smatch match;
	std::string masked = text;
	if (std::regex_search(text, match, label)) {
		out.repository = match[1].str();
		out.pr_number = shared::parse_integer<long long>(match[2].str());
		//label (repo#123) の区間を空白で潰した全文から sha を探す (PR 番号を sha と読まない)
		masked = text.substr(0, static_cast<std::size_t>(match.position(0))) + std::string(static_cast<std::size_t>(match.length(0)), ' ') +
			text.substr(static_cast<std::size_t>(match.position(0) + match.length(0)));
	}
	if (std::regex_search(masked, match, sha)) out.sha = match[1].str();
	return out;
}

Json checkout_published_json(const std::optional<CheckoutPublishedNotice>& notice) {
	if (!notice) return Json(nullptr);
	return Json{{"repository", notice->repository ? Json(*notice->repository) : Json(nullptr)}, {"sha", notice->sha ? Json(*notice->sha) : Json(nullptr)},
		{"prNumber", notice->pr_number ? Json(*notice->pr_number) : Json(nullptr)}};
}

std::string revisor_terminal_headline(const std::string& kind, const std::string& repository, long long number) {
	const auto ref = repository + "#" + std::to_string(number);
	if (kind == "merged") return "✅ Revisor レビュー完了: " + ref + " は Test OK で自動マージされました。";
	if (kind == "bypass_merged") return "⚠️ Revisor バイパスマージ: " + ref;
	if (kind == "failed") return "⚠️ Revisor レビュー失敗: " + ref + " は審査を完了できませんでした。";
	return "🔴 Revisor レビュー完了: " + ref + " はマージできません。";
}

std::optional<std::string> terminal_kind_of(const LocalPr& pr) {
	if (pr.status == "merged") return "merged";
	if (pr.status != "open") return std::nullopt;
	if (pr.check_status == "failed") return "failed";
	if (pr.check_status == "action_required") return "action_required";
	return std::nullopt;
}

RevisorNoticeWatcher::RevisorNoticeWatcher(NoticeWatcherDeps deps) : deps_(std::move(deps)) {
	if (!deps_.now) {
		deps_.now = [] {
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		};
	}
}

std::size_t RevisorNoticeWatcher::poll() {
	const auto started = deps_.now();
	const auto rows = deps_.list_local_prs();
	std::vector<std::pair<std::string, std::int64_t>> notices;
	{
		const std::lock_guard lock(mutex_);
		std::map<std::string, std::string> next;
		for (const auto& pr : rows) {
			const auto kind = terminal_kind_of(pr).value_or("");
			next[pr.id] = kind;
			if (!seeded_ || kind.empty()) continue;
			const auto before = last_.find(pr.id);
			if (before != last_.end() && before->second == kind) continue;
			const auto at = shared::parse_iso_ms(pr.updated_at);
			//前回の一覧に無かった PR は、前回の読み直しより後に変わったものだけ知らせる (古い決着を拾い直さない)
			if (before == last_.end() && !(at && *at >= last_poll_ms_)) continue;
			notices.emplace_back(revisor_terminal_headline(kind, pr.repository, static_cast<long long>(pr.number)), at ? *at : deps_.now());
		}
		//一覧から消えた PR は覚えたままにしない (要約が読めずに open だけになった回の後で、決着を取り違えないように前回の値を残す)
		for (const auto& [id, kind] : last_) {
			if (!next.count(id)) next[id] = kind;
		}
		last_ = std::move(next);
		seeded_ = true;
		last_poll_ms_ = started;
	}
	for (const auto& [text, ts] : notices) {
		if (deps_.notice) deps_.notice(text, ts);
	}
	return notices.size();
}

} // namespace concordia::pr
