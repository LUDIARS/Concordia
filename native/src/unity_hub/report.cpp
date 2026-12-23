#include "unity_hub/report.hpp"

#include "http/zod_schema.hpp"
#include "org/store.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::unity_hub {

namespace {

namespace zod = http::zod;
using org::text_of;

constexpr std::size_t kMaxLogs = 8;
constexpr std::size_t kMaxLogBytes = 8 * 1024 * 1024;	//Discord の添付 1 件

bool is_log_name(std::string_view text) {
	return !text.empty() && text.size() <= 100 && std::all_of(text.begin(), text.end(), [](char c) {
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == ' ' || c == '-';
	});
}

//gh は --label を , で分けるので、, と制御文字を含む物は渡さない
bool is_safe_label(const std::string& text) { return std::none_of(text.begin(), text.end(), [](char c) { return (c >= 0 && c < 0x20) || c == ','; }); }

bool is_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

//Buffer.from(text, "base64") と同じく、空白を飛ばし、= で終わり、詰め物が無くてもよい。英数字と +/= と空白のほかがあれば nullopt
std::optional<std::string> decode_base64(const std::string& text) {
	std::string packed;
	bool ended = false;
	for (const char c : text) {
		if (is_space(c)) continue;
		if (c == '=') {
			ended = true;
			continue;
		}
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/')) return std::nullopt;
		if (!ended) packed += c == '+' ? '-' : c == '/' ? '_' : c;
	}
	//1 文字だけ余れば 1 バイトにならない。余りのビットは捨てる
	if (packed.size() % 4 == 1) packed.pop_back();
	constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	if (const auto rest = packed.size() % 4; rest != 0) packed.back() = kAlphabet[kAlphabet.find(packed.back()) & (rest == 2 ? 0x30U : 0x3CU)];
	return lapilli::crypto::base64url_decode(packed);
}

const zod::Type& schema() {
	static const zod::Type type =
		zod::object({{"title", zod::string().trim().min(1).max(256)}, {"body", zod::string().max(60000)}, {"category", zod::string().trim().max(64).optional()},
						{"priority", zod::string().trim().max(32).optional()},
						{"labels", zod::array(zod::string().trim().min(1).max(50), std::nullopt, 10).optional()}, {"repo", zod::string().trim().regex(is_repo_name)},
						{"logs", zod::array(zod::object({{"name", zod::string().regex(is_log_name)}, {"contentBase64", zod::string().max(kMaxReportBytes)}}).strict(),
									 std::nullopt, kMaxLogs)
									 .optional()}})
			.strict();
	return type;
}

//表の 1 マスに入れる形
std::string cell(const std::string& text) {
	std::string out;
	for (std::size_t i = 0; i < text.size(); ++i) {
		if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
		if (text[i] == '|') out += '\\';
		out += text[i] == '\n' ? ' ' : text[i];
	}
	return out;
}

} // namespace

Report check_report(const Json& value, const std::vector<std::string>& allowed_repos) {
	const auto parsed = schema().parse(value);
	if (!parsed.ok()) throw HubError(ErrorCode::invalid_request, first_issue(parsed.issues, "body"));
	const auto& row = *parsed.value;
	Report out{row.at("title").get<std::string>(), row.at("body").get<std::string>(), text_of(row, "category"), text_of(row, "priority"), {},
		row.at("repo").get<std::string>(), {}};
	if (std::none_of(allowed_repos.begin(), allowed_repos.end(),
			[&](const std::string& repo) { return lapilli::text::ascii_iequals(lapilli::text::js_trim(repo), out.repo); })) {
		throw HubError(ErrorCode::forbidden, "repo is not in glabUnityHub.melpomeneRepos");
	}
	if (const auto labels = row.find("labels"); labels != row.end()) {
		for (const auto& label : *labels) {
			auto text = label.get<std::string>();
			if (is_safe_label(text) && std::find(out.labels.begin(), out.labels.end(), text) == out.labels.end()) out.labels.push_back(std::move(text));
		}
	}
	if (const auto logs = row.find("logs"); logs != row.end()) {
		for (const auto& log : *logs) {
			auto name = log.at("name").get<std::string>();
			auto content = decode_base64(log.at("contentBase64").get_ref<const std::string&>());
			if (!content) throw HubError(ErrorCode::invalid_request, "logs." + name + ": contentBase64 is not base64");
			if (content->size() > kMaxLogBytes) throw HubError(ErrorCode::invalid_request, "logs." + name + ": too large");
			out.logs.push_back({std::move(name), std::move(*content)});
		}
	}
	return out;
}

std::string issue_body(const Report& report, const std::string& reporter_name, const std::string& reporter_id, const std::vector<LogLink>& logs) {
	const auto text = lapilli::text::js_trim(report.body);
	std::string out = (text.empty() ? "(本文なし)" : text) + "\n\n---\n\n| 項目 | 値 |\n| --- | --- |\n| 報告者 | " + cell(reporter_name) + " (Unity, Discord " + reporter_id + ") |";
	if (report.category && !report.category->empty()) out += "\n| 分類 | " + cell(*report.category) + " |";
	if (report.priority && !report.priority->empty()) out += "\n| 優先度 | " + cell(*report.priority) + " |";
	out += "\n| 送信元 | GLab-UnityHub (Melpomene) |";
	if (!logs.empty()) out += "\n\n### ログ\n";
	for (const auto& log : logs) out += "\n- [" + log.name + "](" + log.url + ")";
	return out;
}

} // namespace concordia::unity_hub
