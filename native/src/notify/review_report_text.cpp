// Domain: chat-platforms
// 審査レポートの文の部品 (P7j)。説明は review_report_text.hpp。
#include "notify/review_report_text.hpp"

#include "desk/policy.hpp"
#include "shared/iso_time.hpp"

#include <cmath>
#include <functional>
#include <map>
#include <stdexcept>
#include <utility>

namespace concordia::notify {

namespace {

std::string label_of(const std::map<std::string, std::string>& labels, const std::string& key, const std::string& fallback) {
	const auto found = labels.find(key);
	return found == labels.end() ? fallback : found->second;
}

//UTF-8 → UTF-16 (入力は正しい UTF-8 とする)
std::u16string to_u16(std::string_view text) {
	std::u16string out;
	out.reserve(text.size());
	for (std::size_t i = 0; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		char32_t cp = 0;
		std::size_t n = 1;
		if (c < 0x80) cp = c;
		else if ((c >> 5) == 0x6) { cp = c & 0x1f; n = 2; }
		else if ((c >> 4) == 0xe) { cp = c & 0x0f; n = 3; }
		else { cp = c & 0x07; n = 4; }
		for (std::size_t k = 1; k < n && i + k < text.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3f);
		i += n;
		if (cp >= 0x10000) {
			cp -= 0x10000;
			out.push_back(static_cast<char16_t>(0xd800 + (cp >> 10)));
			out.push_back(static_cast<char16_t>(0xdc00 + (cp & 0x3ff)));
		} else {
			out.push_back(static_cast<char16_t>(cp));
		}
	}
	return out;
}

void put_utf8(std::string& out, char32_t cp) {
	if (cp < 0x80) out.push_back(static_cast<char>(cp));
	else if (cp < 0x800) {
		out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
		out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
	} else if (cp < 0x10000) {
		out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
		out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
		out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
	} else {
		out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
		out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
		out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
		out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
	}
}

std::string from_u16(std::u16string_view text) {
	std::string out;
	out.reserve(text.size());
	for (std::size_t i = 0; i < text.size(); ++i) {
		char32_t cp = text[i];
		if (cp >= 0xd800 && cp <= 0xdbff && i + 1 < text.size() && text[i + 1] >= 0xdc00 && text[i + 1] <= 0xdfff) {
			cp = 0x10000 + ((cp - 0xd800) << 10) + (text[i + 1] - 0xdc00);
			++i;
		} else if (cp >= 0xd800 && cp <= 0xdfff) {
			cp = 0xfffd;	//孤立したサロゲート (切り方の上では出ない)
		}
		put_utf8(out, cp);
	}
	return out;
}

std::int64_t days_from_civil(std::int64_t y, unsigned m, unsigned d) {
	y -= m <= 2 ? 1 : 0;
	const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
	const auto yoe = static_cast<unsigned>(y - era * 400);
	const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

bool digits(std::string_view text, std::size_t at, std::size_t count, int& out) {
	if (at + count > text.size()) return false;
	out = 0;
	for (std::size_t i = 0; i < count; ++i) {
		const char c = text[at + i];
		if (c < '0' || c > '9') return false;
		out = out * 10 + (c - '0');
	}
	return true;
}

//Date.parse の ISO の形 (説明は hpp)
std::optional<std::int64_t> parse_report_ms(std::string_view s) {
	int y = 0, mo = 0, d = 0;
	if (s.size() < 10 || !digits(s, 0, 4, y) || s[4] != '-' || !digits(s, 5, 2, mo) || s[7] != '-' || !digits(s, 8, 2, d)) return std::nullopt;
	if (mo < 1 || mo > 12 || d < 1 || d > 31) return std::nullopt;
	std::int64_t ms = days_from_civil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d)) * 86400000;
	if (s.size() == 10) return ms;
	int h = 0, mi = 0, sec = 0;
	if (s.size() < 16 || s[10] != 'T' || !digits(s, 11, 2, h) || s[13] != ':' || !digits(s, 14, 2, mi)) return std::nullopt;
	std::size_t at = 16;
	std::int64_t frac = 0;
	if (at < s.size() && s[at] == ':') {
		if (!digits(s, at + 1, 2, sec)) return std::nullopt;
		at += 3;
		if (at < s.size() && s[at] == '.') {
			++at;
			std::size_t count = 0;
			std::int64_t scale = 100;
			while (at < s.size() && s[at] >= '0' && s[at] <= '9') {
				if (count < 3) frac += (s[at] - '0') * scale;
				scale /= 10;
				++count;
				++at;
			}
			if (count == 0) return std::nullopt;
		}
	}
	if (h > 24 || mi > 59 || sec > 59 || (h == 24 && (mi != 0 || sec != 0 || frac != 0))) return std::nullopt;
	ms += (static_cast<std::int64_t>(h) * 3600 + mi * 60 + sec) * 1000 + frac;
	if (at == s.size()) return ms;
	if (s[at] == 'Z' && at + 1 == s.size()) return ms;
	if ((s[at] == '+' || s[at] == '-') && s.size() == at + 6 && s[at + 3] == ':') {
		int oh = 0, om = 0;
		if (!digits(s, at + 1, 2, oh) || !digits(s, at + 4, 2, om) || oh > 23 || om > 59) return std::nullopt;
		const std::int64_t offset = (static_cast<std::int64_t>(oh) * 60 + om) * 60000;
		return s[at] == '+' ? ms - offset : ms + offset;
	}
	return std::nullopt;
}

bool starts_with(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }

//JS の正規表現の行の終わり (\n \r U+2028 U+2029) か
bool line_terminator_at(std::string_view text, std::size_t at) {
	if (at >= text.size()) return false;
	if (text[at] == '\n' || text[at] == '\r') return true;
	return text.substr(at, 3) == "\xE2\x80\xA8" || text.substr(at, 3) == "\xE2\x80\xA9";
}

bool line_start(std::string_view text, std::size_t at) {
	if (at == 0) return true;
	if (text[at - 1] == '\n' || text[at - 1] == '\r') return true;
	return at >= 3 && (text.substr(at - 3, 3) == "\xE2\x80\xA8" || text.substr(at - 3, 3) == "\xE2\x80\xA9");
}

constexpr std::string_view kMaskPrefix = "[redacted: ";

} // namespace

std::string js_number(double value) { return lapilli::json::number_to_js_string(value); }

std::string check_result_label(const std::string& status) {
	static const std::map<std::string, std::string> labels = {{"passed", "通過"}, {"failed", "失敗"}, {"skipped", "スキップ"}, {"running", "実行中"}};
	return label_of(labels, status, "結果不明 (" + status + ")");
}

std::string report_entry_status_label(const std::string& status) {
	static const std::map<std::string, std::string> labels = {
		{"running", "開始"}, {"passed", "完了"}, {"skipped", "スキップ"}, {"failed", "失敗"}, {"action_required", "要対応"}};
	return label_of(labels, status, "状態不明 (" + status + ")");
}

std::string review_stage_label(const std::string& stage) {
	static const std::map<std::string, std::string> labels = {{"anatomia", "Anatomia 解析"}, {"tests", "登録テスト"},
		{"security", "セキュリティスキャン"}, {"review", "モデルレビュー"}, {"leakage", "流出スキャン"}};
	return label_of(labels, stage, stage);
}

std::string security_status_label(const std::string& status) {
	static const std::map<std::string, std::string> labels = {{"passed", "通過"}, {"failed", "失敗"}, {"skipped", "スキップ"}};
	return label_of(labels, status, status);
}

std::string format_report_time(std::string_view iso) {
	const auto ms = parse_report_ms(iso);
	if (!ms) return "日時不明";
	const auto jst = shared::format_iso_ms(*ms + 9 * 60 * 60 * 1000);
	return jst.substr(0, 10) + " " + jst.substr(11, 8) + " (日本時間)";
}

std::optional<std::string> format_duration(const std::optional<double>& duration_ms) {
	if (!duration_ms || !std::isfinite(*duration_ms) || *duration_ms < 0) return std::nullopt;
	return js_number(std::floor(*duration_ms / 1000 + 0.5)) + " 秒";
}

std::size_t utf16_length(std::string_view text) { return to_u16(text).size(); }

std::vector<std::string> split_review_text(std::string_view text, std::size_t limit) {
	if (limit < 2) throw std::invalid_argument("Review text limit must be at least 2");
	const auto units = to_u16(text);
	std::vector<std::string> out;
	for (std::size_t start = 0; start < units.size();) {
		std::size_t end = std::min(start + limit, units.size());
		const auto last = units[end - 1];
		if (end < units.size() && last >= 0xd800 && last <= 0xdbff) --end;
		out.push_back(from_u16(std::u16string_view(units).substr(start, end - start)));
		start = end;
	}
	if (out.empty()) out.emplace_back();
	return out;
}

EntryContent read_entry_content(std::string_view content) {
	EntryContent out;
	const auto trimmed = desk::js_trim_all(content);
	if (starts_with(trimmed, kMaskPrefix) && trimmed.size() > kMaskPrefix.size() && trimmed.back() == ']') {
		const auto inner = std::string_view(trimmed).substr(kMaskPrefix.size(), trimmed.size() - kMaskPrefix.size() - 1);
		if (inner.find(']') == std::string_view::npos && inner.find('\n') == std::string_view::npos) {
			out.kind = EntryContentKind::masked;
			out.rules = std::string(inner);
			return out;
		}
	}
	if (trimmed == "null") {
		out.kind = EntryContentKind::structured;
		out.value = nullptr;
		return out;
	}
	if (!trimmed.empty() && (trimmed.front() == '[' || trimmed.front() == '{')) {
		if (auto parsed = lapilli::json::try_parse(trimmed)) {
			out.kind = EntryContentKind::structured;
			out.value = std::move(*parsed);
			return out;
		}
		//一部の行だけ伏せられた構造化データも含め、JSON の断片を文章として出さない
		out.kind = trimmed.find("[redacted:") != std::string::npos ? EntryContentKind::masked : EntryContentKind::unreadable;
		return out;
	}
	out.kind = EntryContentKind::text;
	out.text = humanize_masked_lines(content);
	return out;
}

std::string humanize_masked_lines(std::string_view text) {
	static constexpr std::string_view replacement = "（秘匿値を含む可能性がある行を Revisor がマスクしました）";
	std::string out;
	std::size_t at = 0;
	while (at < text.size()) {
		if (line_start(text, at) && starts_with(text.substr(at), kMaskPrefix)) {
			//[^\]\n]* は最初の ] か \n で止まる。そこが ] で、その後が行の終わりなら当たり
			const auto stop = text.find_first_of("]\n", at + kMaskPrefix.size());
			if (stop != std::string_view::npos && text[stop] == ']' && (stop + 1 == text.size() || line_terminator_at(text, stop + 1))) {
				out += replacement;
				at = stop + 1;
				continue;
			}
		}
		out.push_back(text[at]);
		++at;
	}
	return out;
}

std::string masked_content_notice(std::string_view rules) {
	const auto trimmed = desk::js_trim_all(rules);
	const std::string detected = trimmed.empty() ? "" : "（検出規則: " + trimmed + "）";
	return "秘匿値を含む可能性があるため、Revisor がこの記録の内容をマスクしました。" + detected;
}

const lapilli::Json* as_fields(const lapilli::Json* value) { return value && value->is_object() ? value : nullptr; }

std::optional<std::string> text_of(const lapilli::Json* value) {
	if (!value || !value->is_string()) return std::nullopt;
	auto text = value->get<std::string>();
	if (desk::js_trim_all(text).empty()) return std::nullopt;
	return text;
}

std::optional<double> number_of(const lapilli::Json* value) {
	if (!value || !value->is_number()) return std::nullopt;
	const auto number = value->get<double>();
	if (!std::isfinite(number)) return std::nullopt;
	return number;
}

const lapilli::Json* field(const lapilli::Json* fields, std::string_view key) {
	if (!fields || !fields->is_object()) return nullptr;
	const auto found = fields->find(std::string(key));
	return found == fields->end() ? nullptr : &*found;
}

std::vector<const lapilli::Json*> list_of(const lapilli::Json* value) {
	std::vector<const lapilli::Json*> out;
	if (value && value->is_array()) {
		for (const auto& item : *value) out.push_back(&item);
	}
	return out;
}

std::vector<std::string> strings_of(const lapilli::Json* value) {
	std::vector<std::string> out;
	for (const auto* item : list_of(value)) {
		if (item->is_string() && !desk::js_trim_all(item->get<std::string>()).empty()) out.push_back(item->get<std::string>());
	}
	return out;
}

bool has_field(const lapilli::Json* fields, std::string_view key) { return field(fields, key) != nullptr; }

std::string join_lines(const std::vector<std::string>& lines, std::string_view separator) {
	std::string out;
	for (std::size_t i = 0; i < lines.size(); ++i) {
		if (i > 0) out += separator;
		out += lines[i];
	}
	return out;
}

std::string section(std::string_view title, const std::vector<std::string>& lines) {
	std::vector<std::string> all{"■ " + std::string(title)};
	all.insert(all.end(), lines.begin(), lines.end());
	return join_lines(all, "\n");
}

std::vector<std::string> bullet_lines(const std::vector<std::string>& items, std::string_view empty_message) {
	if (items.empty()) return {std::string(empty_message)};
	std::vector<std::string> out;
	for (const auto& item : items) out.push_back("- " + item);
	return out;
}

std::vector<std::string> quote_lines(std::string_view text) {
	std::vector<std::string> out;
	std::size_t start = 0;
	while (true) {
		const auto newline = text.find('\n', start);
		auto line = text.substr(start, newline == std::string_view::npos ? std::string_view::npos : newline - start);
		if (newline != std::string_view::npos && !line.empty() && line.back() == '\r') line.remove_suffix(1);
		out.push_back("> " + std::string(line));
		if (newline == std::string_view::npos) break;
		start = newline + 1;
	}
	return out;
}

ReportCheck report_check_from_result(const pr::CheckResult& check) {
	return ReportCheck{check.name, check.status, check.exit_code, check.duration_ms, check.reason, check.output};
}

std::optional<ReportCheck> report_check_of(const lapilli::Json* value) {
	const auto* fields = as_fields(value);
	if (!fields) return std::nullopt;
	ReportCheck check;
	check.name = text_of(field(fields, "name"));
	check.status = text_of(field(fields, "status")).value_or("unknown");
	check.exit_code = number_of(field(fields, "exitCode"));
	check.duration_ms = number_of(field(fields, "durationMs"));
	check.reason = text_of(field(fields, "reason"));
	const auto* output = as_fields(field(fields, "output"));
	const auto* text = field(output, "text");
	if (output && text && text->is_string()) {
		const auto* truncated = field(output, "truncated");
		check.output = pr::TestOutput{text->get<std::string>(), truncated && truncated->is_boolean() && truncated->get<bool>()};
	}
	return check;
}

std::optional<std::vector<ReportCheck>> report_checks_of(const lapilli::Json* value) {
	if (!value || !value->is_array()) return std::nullopt;
	std::vector<ReportCheck> out;
	for (const auto& item : *value) {
		if (auto check = report_check_of(&item)) out.push_back(std::move(*check));
	}
	return out;
}

std::string check_summary(const std::vector<ReportCheck>& checks) {
	std::size_t skipped = 0;
	std::size_t passed = 0;
	for (const auto& check : checks) {
		if (check.status == "skipped") ++skipped;
		if (check.status == "passed") ++passed;
	}
	const std::string excluded = skipped > 0 ? "（スキップ " + std::to_string(skipped) + " 件は含めない）" : "";
	return std::to_string(passed) + " 件通過 / 実行 " + std::to_string(checks.size() - skipped) + " 件" + excluded;
}

namespace {

std::vector<std::string> check_lines(const ReportCheck& check) {
	std::vector<std::string> facts{check_result_label(check.status)};
	if (check.status != "skipped") {
		facts.push_back("exit code " + (check.exit_code ? js_number(*check.exit_code) : std::string("未取得")));
		if (const auto duration = format_duration(check.duration_ms)) facts.push_back("所要 " + *duration);
	}
	std::vector<std::string> lines{"- " + check.name.value_or("名称未取得") + " — " + join_lines(facts, " · ")};
	if (check.reason && !check.reason->empty()) {
		lines.push_back(std::string("  ") + (check.status == "skipped" ? "スキップ理由" : "備考") + ": " + *check.reason);
	}
	if (check.output) {
		lines.push_back(std::string("  出力") + (check.output->truncated ? " (末尾のみ・秘匿値はマスク済み)" : " (秘匿値はマスク済み)") + ":");
		for (auto& line : quote_lines(check.output->text)) lines.push_back(std::move(line));
	}
	return lines;
}

} // namespace

std::vector<std::string> check_sections(const std::vector<ReportCheck>& checks) {
	if (checks.empty()) return {"登録チェックの結果はありません。"};
	using Match = std::function<bool(const ReportCheck&)>;
	const std::pair<const char*, Match> groups[] = {
		{"通過したチェック", [](const ReportCheck& c) { return c.status == "passed"; }},
		{"失敗したチェック", [](const ReportCheck& c) { return c.status == "failed"; }},
		{"スキップしたチェック", [](const ReportCheck& c) { return c.status == "skipped"; }},
		{"結果を判別できないチェック", [](const ReportCheck& c) { return c.status != "passed" && c.status != "failed" && c.status != "skipped"; }},
	};
	std::vector<std::string> lines;
	for (const auto& [title, matches] : groups) {
		std::vector<const ReportCheck*> members;
		for (const auto& check : checks) {
			if (matches(check)) members.push_back(&check);
		}
		if (members.empty()) continue;
		lines.push_back(std::string(title) + ":");
		for (const auto* member : members) {
			for (auto& line : check_lines(*member)) lines.push_back(std::move(line));
		}
	}
	return lines;
}

} // namespace concordia::notify
