// Domain: governance
#include "proposals/digest.hpp"

#include "shared/number_text.hpp"
#include "shared/redact.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <ctime>

namespace concordia::proposals {

using lapilli::text::js_length;
using lapilli::text::js_trim;

namespace {

constexpr int kDefaultHour = 8;
constexpr std::int64_t kItemsPerKind = 5;
constexpr std::size_t kTitleChars = 80;
constexpr std::size_t kMaxLength = 1900;
constexpr const char* kZeroWidth = "\xE2\x80\x8B";

std::string kind_label(const std::string& kind) { return kind == "owner-task" ? "本人のタスク" : kind == "kaizen-fix" ? "カイゼン" : "出し手の依頼"; }

bool is_word(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }

//@everyone・@here・<@id> (! と & 付きも) を、知らせの飛ばない形にする
std::string neutralize(std::string_view text) {
	std::string out;
	for (std::size_t at = 0; at < text.size();) {
		const auto rest = text.substr(at);
		if (rest.starts_with("<@")) {
			std::size_t end = rest.size() > 2 && (rest[2] == '!' || rest[2] == '&') ? 3 : 2;
			const auto digits = end;
			while (end < rest.size() && rest[end] >= '0' && rest[end] <= '9') ++end;
			if (end > digits && end < rest.size() && rest[end] == '>') {
				out += std::string("@") + kZeroWidth + std::string(rest.substr(digits, end - digits));
				at += end + 1;
				continue;
			}
		}
		out += text[at++];
		if (rest.front() != '@') continue;
		for (const std::string_view name : {"everyone", "here"}) {
			const auto found = rest.substr(1, name.size());
			if (lapilli::text::ascii_iequals(found, name) && (rest.size() == name.size() + 1 || !is_word(rest[name.size() + 1]))) out += kZeroWidth;
		}
	}
	return out;
}

std::string safe_title(const std::string& title) {
	auto text = shared::clip_text(neutralize(shared::redact_secrets(title)), kTitleChars);
	if (text.empty()) return "";
	std::string out = "`";
	for (const char c : text) out += c == '`' ? std::string("\xCB\x8B") : std::string(1, c);
	return out + "`";
}

std::optional<std::string> safe_link(const std::string& raw) {
	const auto url = lapilli::url::parse(js_trim(raw));
	if (!url || (url->protocol != "https:" && url->protocol != "http:") || !url->username.empty() || !url->password.empty()) return std::nullopt;
	if (url->pathname != "/control" || !url->search.empty() || !url->hash.empty() || js_length(url->href()) > 512) return std::nullopt;
	return url->href();
}

} // namespace

int digest_hour(const std::optional<std::string>& raw) {
	const auto text = js_trim(raw.value_or(""));
	if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) return kDefaultHour;
	const auto first = std::min(text.find_first_not_of('0'), text.size() - 1);
	if (text.size() - first > 2) return kDefaultHour;
	const int hour = shared::require_integer<int>(text.substr(first));
	return hour <= 23 ? hour : kDefaultHour;
}

DigestMoment local_moment(std::int64_t now_ms) {
	const std::time_t seconds = static_cast<std::time_t>(now_ms / 1000);
	std::tm local{};
#ifdef _WIN32
	localtime_s(&local, &seconds);
#else
	localtime_r(&seconds, &local);
#endif
	char date[16];
	std::strftime(date, sizeof date, "%Y-%m-%d", &local);
	return {date, local.tm_hour};
}

std::optional<std::string> digest_skip(const DigestMoment& now, int hour, std::int64_t pending, const std::optional<std::string>& last_sent, bool quiet) {
	if (quiet) return "quiet_hours";
	if (last_sent == now.date) return "already_sent_today";
	if (now.hour < hour) return "before_hour";
	return pending > 0 ? std::nullopt : std::optional<std::string>("no_proposals");
}

std::string render_digest(const DigestItems& pending, const std::string& date, const std::string& control_url) {
	const auto count_of = [&](const std::string& kind) {
		const auto it = std::find_if(pending.counts.begin(), pending.counts.end(), [&](const auto& entry) { return entry.first == kind; });
		return it == pending.counts.end() ? std::int64_t{0} : it->second;
	};
	std::int64_t total = 0;
	std::vector<std::string> counts;
	std::vector<std::string> body;
	for (const auto& kind : kinds()) {
		const auto count = count_of(kind);
		total += count;
		counts.push_back(kind_label(kind) + ": " + std::to_string(count) + " 件");
		std::int64_t shown = 0;
		for (const auto& [item_kind, title] : pending.items) {
			if (item_kind != kind || shown == kItemsPerKind) continue;
			if (shown++ == 0) body.push_back("【" + kind_label(kind) + " (" + std::to_string(count) + " 件)】");
			body.push_back("- " + safe_title(title));
		}
		if (shown > 0 && count > shown) body.push_back("- …ほか " + std::to_string(count - shown) + " 件");
	}
	const auto link = safe_link(control_url);
	const auto assemble = [&](const std::vector<std::string>& lines) {
		auto text = "☀️ 朝の確認 (" + date + ") — 確認待ちの提案 " + std::to_string(total) + " 件\n" + lapilli::text::js_join(counts, " / ");
		for (const auto& line : lines) text += "\n" + line;
		return neutralize(text + "\n" + (link ? "Web で確認・実行・見送り: <" + *link + ">" : "Web の /control から確認・実行・見送りできます。"));
	};
	std::vector<std::string> kept;
	for (const auto& line : body) {
		kept.push_back(line);
		if (js_length(assemble(kept)) <= kMaxLength) continue;
		kept.back() = "…(残りは Web /control で確認してください)";
		if (js_length(assemble(kept)) > kMaxLength) kept.pop_back();
		break;
	}
	return assemble(kept);
}

void MorningDigest::save() {
	ports_.save_sent(*unsaved_);
	unsaved_.reset();
}

std::string MorningDigest::tick(std::int64_t now_ms) {
	if (unsaved_) save();
	const auto now = local_moment(now_ms);
	const auto last = ports_.last_sent();
	const int hour = ports_.hour();
	const bool quiet = ports_.is_quiet(now_ms);
	//DB を読む前に、時刻と控えだけで決まる分を先に済ませる
	if (const auto reason = digest_skip(now, hour, 1, last, quiet)) return *reason;
	const auto pending = digest_items(store_, now_ms, kItemsPerKind);
	std::int64_t total = 0;
	for (const auto& [kind, count] : pending.counts) total += count;
	if (const auto reason = digest_skip(now, hour, total, last, quiet)) return *reason;
	if (!ports_.post(render_digest(pending, now.date, ports_.control_url))) return "post_failed";
	unsaved_ = now.date;
	save();
	if (ports_.log) ports_.log("morning digest sent date=" + now.date + " count=" + std::to_string(total));
	return "sent";
}

} // namespace concordia::proposals
