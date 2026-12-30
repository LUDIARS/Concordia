// Domain: taskflow
// 棚卸しと確認の決まりごと (TS 版 triage-policy.ts・triage-actio.ts・confirmation-policy.ts の写し)。説明は policy.hpp。
#include "taskflow/policy.hpp"

#include "actio/failure.hpp"
#include "actio/task_client.hpp"
#include "shared/iso_time.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace concordia::taskflow {

using lapilli::Json;

namespace {

std::optional<std::string> text_or_null(const Json& task, const char* key) {
	const auto found = task.find(key);
	if (found == task.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

//JS の \s の 1 文字 (UTF-8) の長さ。空白でなければ 0
std::size_t js_space_at(std::string_view text, std::size_t at) {
	static const std::vector<std::string_view> spaces{" ", "\t", "\n", "\v", "\f", "\r", " ", " ", " ", " ",
		" ", " ", " ", " ", " ", " ", " ", " ", " ", " ", " ", " ",
		" ", "　", "﻿"};
	for (const auto space : spaces) {
		if (text.substr(at, space.size()) == space) return space.size();
	}
	return 0;
}

bool word_char(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
bool digit(char c) { return c >= '0' && c <= '9'; }

// /^未達受け入れ条件\s*[:：]/u
bool unmet_title(std::string_view title) {
	constexpr std::string_view head = "未達受け入れ条件";
	if (title.substr(0, head.size()) != head) return false;
	std::size_t at = head.size();
	while (const auto n = js_space_at(title, at)) at += n;
	return title.substr(at, 1) == ":" || title.substr(at, 3) == "：";
}

// /https:\/\/github\.com\/[\w.-]+\/[\w.-]+\/pull\/\d+/gu の一致を順に
std::vector<std::string> pull_links(std::string_view body) {
	constexpr std::string_view head = "https://github.com/";
	std::vector<std::string> out;
	std::size_t from = 0;
	while (true) {
		const auto start = body.find(head, from);
		if (start == std::string_view::npos) break;
		std::size_t at = start + head.size();
		const auto run = [&](auto accept) {
			const std::size_t begin = at;
			while (at < body.size() && accept(body[at])) ++at;
			return at > begin;
		};
		const auto name = [](char c) { return word_char(c) || c == '.' || c == '-'; };
		bool matched = run(name) && body.substr(at, 1) == "/" && (++at, run(name)) && body.substr(at, 6) == "/pull/";
		if (matched) {
			at += 6;
			matched = run(digit);
		}
		if (matched) {
			out.emplace_back(body.substr(start, at - start));
			from = at;
		} else {
			from = start + 1;
		}
	}
	return out;
}

// /^\[確認\]\s+([\w./-]+)\s+#(\d+)/u
std::optional<std::string> title_pull(std::string_view title) {
	constexpr std::string_view head = "[確認]";
	if (title.substr(0, head.size()) != head) return std::nullopt;
	std::size_t at = head.size();
	const auto spaces = [&] {
		const std::size_t begin = at;
		while (const auto n = js_space_at(title, at)) at += n;
		return at > begin;
	};
	if (!spaces()) return std::nullopt;
	const std::size_t repo_start = at;
	while (at < title.size() && (word_char(title[at]) || title[at] == '.' || title[at] == '/' || title[at] == '-')) ++at;
	if (at == repo_start) return std::nullopt;
	const std::string repo(title.substr(repo_start, at - repo_start));
	//[\w./-]+ の後の \s+ は空白を含まない run なので、一致の取り直し (後戻り) は要らない
	if (!spaces() || title.substr(at, 1) != "#") return std::nullopt;
	++at;
	const std::size_t number_start = at;
	while (at < title.size() && digit(title[at])) ++at;
	if (at == number_start) return std::nullopt;
	return repo + " #" + std::string(title.substr(number_start, at - number_start));
}

bool leap(int year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

//zod の .datetime() (時差なしの Z だけ、小数秒は任意)
bool zod_datetime(std::string_view text) {
	if (text.size() < 20 || text.back() != 'Z') return false;
	const auto number = [&](std::size_t at, std::size_t n) -> int {
		int value = 0;
		for (std::size_t i = at; i < at + n; ++i) {
			if (!digit(text[i])) return -1;
			value = value * 10 + (text[i] - '0');
		}
		return value;
	};
	if (text[4] != '-' || text[7] != '-' || text[10] != 'T' || text[13] != ':' || text[16] != ':') return false;
	const int year = number(0, 4), month = number(5, 2), day = number(8, 2);
	const int hour = number(11, 2), minute = number(14, 2), second = number(17, 2);
	if (year < 0 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
		return false;
	}
	static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (day > days[month - 1] + (month == 2 && leap(year) ? 1 : 0)) return false;
	const std::string_view rest = text.substr(19, text.size() - 20);
	if (rest.empty()) return true;
	if (rest[0] != '.' || rest.size() < 2) return false;
	return std::all_of(rest.begin() + 1, rest.end(), digit);
}

//zod の .url() (new URL が読めるか) の近似: scheme: があり、http(s)・ws(s)・ftp なら host がある
bool zod_url(std::string_view text) {
	const auto colon = text.find(':');
	if (colon == std::string_view::npos || colon == 0) return false;
	const auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
	if (!alpha(text[0])) return false;
	for (std::size_t i = 1; i < colon; ++i) {
		const char c = text[i];
		if (!alpha(c) && !digit(c) && c != '+' && c != '.' && c != '-') return false;
	}
	const std::string scheme = lapilli::text::ascii_lower(text.substr(0, colon));
	if (scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss" || scheme == "ftp") {
		std::string_view rest = text.substr(colon + 1);
		while (!rest.empty() && (rest[0] == '/' || rest[0] == '\\')) rest.remove_prefix(1);
		const auto end = rest.find_first_of("/\\?#");
		const auto host = rest.substr(0, end);
		const auto at = host.rfind('@');
		const auto bare = at == std::string_view::npos ? host : host.substr(at + 1);
		if (bare.empty() || bare.find(' ') != std::string_view::npos) return false;
	}
	return true;
}

//TS 版 TaskPrEvidence (zod) の 1 件。形が違えば nullopt。参照の文字列 (url か "<repository> #<number>")
std::optional<std::string> pr_reference(const Json& item) {
	if (!item.is_object()) return std::nullopt;
	const auto string = [&](const char* key, bool non_empty) -> std::optional<std::string> {
		const auto found = item.find(key);
		if (found == item.end() || !found->is_string()) return std::nullopt;
		auto value = found->get<std::string>();
		if (non_empty && value.empty()) return std::nullopt;
		return value;
	};
	const auto nullable_string = [&](const char* key) {
		const auto found = item.find(key);
		return found != item.end() && (found->is_null() || found->is_string());
	};
	const auto in = [&](const char* key, std::initializer_list<const char*> values) {
		const auto value = string(key, false);
		if (!value) return false;
		return std::any_of(values.begin(), values.end(), [&](const char* v) { return *value == v; });
	};
	const auto repository = string("repository", true);
	const auto number = item.find("number");
	if (!in("provider", {"revisor", "github"}) || !repository || !string("id", true) || number == item.end() || !number->is_number()) {
		return std::nullopt;
	}
	const double n = lapilli::json::js_number_value(*number);
	if (!(n > 0 && n < 9223372036854775808.0) || std::trunc(n) != n) return std::nullopt;
	const auto url = item.find("url");
	if (url == item.end() || !(url->is_null() || (url->is_string() && zod_url(url->get<std::string>())))) return std::nullopt;
	if (!nullable_string("head_sha") || !nullable_string("reviewed_head_sha") || !in("state", {"draft", "open", "merged", "closed"})
		|| !string("review", false) || !in("reflection", {"unknown", "pending", "verified"})) {
		return std::nullopt;
	}
	const auto observed = string("observed_at", false);
	if (!observed || !zod_datetime(*observed)) return std::nullopt;
	if (url->is_string()) return url->get<std::string>();
	return *repository + " #" + lapilli::json::number_to_js_string(n);
}

} // namespace

const char* category_name(TriageCategory category) {
	switch (category) {
	case TriageCategory::unmet: return "unmet";
	case TriageCategory::review: return "review";
	case TriageCategory::duplicate: return "duplicate";
	case TriageCategory::stale: return "stale";
	case TriageCategory::work: return "work";
	}
	return "work";
}

std::optional<TriageCategory> parse_category(std::string_view name) {
	for (const auto category : kTriageCategories) {
		if (name == category_name(category)) return category;
	}
	return std::nullopt;
}

const char* category_label(TriageCategory category) {
	switch (category) {
	case TriageCategory::unmet: return "自動生成の未達記録";
	case TriageCategory::review: return "人の確認待ち";
	case TriageCategory::duplicate: return "重複";
	case TriageCategory::stale: return "14 日超の放置";
	case TriageCategory::work: return "実作業";
	}
	return "実作業";
}

TriageTarget target_of(const TriageTask& task) { return {task.id, task.title, task.revision}; }

bool is_human_confirmation(std::string_view title) { return title.substr(0, std::string_view("[確認]").size()) == "[確認]"; }

std::vector<TriageEntry> classify_triage_tasks(const std::vector<TriageTask>& tasks, std::int64_t now_ms) {
	std::vector<TriageTask> ordered = tasks;
	std::stable_sort(ordered.begin(), ordered.end(), [](const TriageTask& a, const TriageTask& b) {
		const int by_created = locale_compare(a.created_at, b.created_at);
		return (by_created != 0 ? by_created : locale_compare(a.id, b.id)) < 0;
	});
	std::map<std::string, TriageTask> copies;
	std::vector<TriageEntry> out;
	for (const auto& task : ordered) {
		if (task.source == std::optional<std::string>(actio::kWorkflowSource) && unmet_title(task.title)) {
			out.push_back({task, TriageCategory::unmet, "過去の条件別の自動生成。本文を記録として残して閉じる候補。", std::nullopt});
			continue;
		}
		if (is_human_confirmation(task.title)) {
			const auto reason = task.prs.empty() ? std::string("対応 PR を特定して確認を依頼。")
												 : "対応 PR " + lapilli::text::js_join(task.prs, "、") + " の確認を依頼。";
			out.push_back({task, TriageCategory::review, reason, std::nullopt});
			continue;
		}
		if (!lapilli::text::js_trim(task.body).empty()) {
			const auto key = lapilli::json::stringify(Json::array({nullable(task.team), nullable(task.source), task.title, task.body}));
			if (const auto keep = copies.find(key); keep != copies.end()) {
				out.push_back({task, TriageCategory::duplicate, "同じチーム・発行元・タイトル・本文。actio:" + keep->second.id + " を保持。", keep->second});
				continue;
			}
			copies.emplace(key, task);
		}
		const auto changed = js_date_parse(task.last_changed);
		if (changed && now_ms - *changed > kStaleMs) {
			out.push_back({task, TriageCategory::stale, "最終更新 " + task.last_changed + "。必要性と担当を確認。", std::nullopt});
			continue;
		}
		out.push_back({task, TriageCategory::work, "実作業の候補として保持。", std::nullopt});
	}
	return out;
}

bool may_cancel(const TriageCancellation& proposal, const std::optional<TriageTask>& target, const std::optional<TriageTask>& kept) {
	const auto matches = [](const TriageTarget& expected, const std::optional<TriageTask>& actual) {
		return actual && actual->id == expected.id && actual->status == "open" && !actual->working && actual->revision == expected.revision;
	};
	if (!matches(proposal.task, target) || (proposal.keep && !matches(*proposal.keep, kept))) return false;
	return true;
}

bool is_triage_task_in_scope(const actio::Binding& binding, const Json& task) {
	return text_or_null(task, "projectId") == std::optional<std::string>(binding.project_id)
		&& text_or_null(task, "ownerId") == std::optional<std::string>(binding.owner_id)
		&& actio::task_team_in_scope(binding, text_or_null(task, "teamId"));
}

TriageTask triage_task(const Json& task) {
	//include=description の応答には本文がある。無ければ要約から重複・閉鎖を決めてしまうので止める
	const auto description = task.find("description");
	if (description == task.end()) throw actio::ActioError("Actio triage task description missing");
	const std::string body = description->is_string() ? description->get<std::string>() : std::string();
	const Json& payload = task.at("pluginPayload");
	std::vector<std::string> references;
	if (payload.is_object()) {
		if (const auto prs = payload.find("pull_requests"); prs != payload.end() && !prs->is_null()) {
			if (prs->is_array()) {
				for (const auto& item : *prs) {
					auto reference = pr_reference(item);
					if (!reference) {
						references.clear();
						break;
					}
					references.push_back(std::move(*reference));
				}
			}
		}
	}
	const auto links = pull_links(body);
	const auto title = task.at("title").get<std::string>();
	std::vector<std::string> prs;
	std::set<std::string> seen;
	const auto add = [&](const std::string& value) {
		if (seen.insert(value).second) prs.push_back(value);
	};
	for (const auto& value : references) add(value);
	for (const auto& value : links) add(value);
	if (references.empty() && links.empty()) {
		if (const auto pull = title_pull(title)) add(*pull);
	}
	const auto value = [&](const char* key) {
		const auto found = task.find(key);
		return found == task.end() ? Json(nullptr) : *found;
	};
	const Json identity = Json::array({task.at("id"), task.at("title"), body, value("teamId"), value("source"), value("sourceRef"),
		value("updatedAt"), value("priority"), value("assigneeId"), payload});
	TriageTask out;
	out.id = task.at("id").get<std::string>();
	out.title = title;
	out.body = body;
	out.source = text_or_null(task, "source");
	out.team = text_or_null(task, "teamId");
	out.status = task.at("status").get<std::string>();
	out.created_at = task.at("createdAt").get<std::string>();
	out.last_changed = text_or_null(task, "updatedAt").value_or(out.created_at);
	const auto working = actio::task_session_metadata(payload).working_session_id;
	out.working = working && !working->empty();
	out.revision = lapilli::crypto::sha256_hex(lapilli::json::stringify(identity));
	out.prs = std::move(prs);
	return out;
}

const char* confirmation_action_name(ConfirmationAction action) {
	return action == ConfirmationAction::confirmed ? "confirmed" : "problem";
}

std::optional<ConfirmationPatch> confirmation_patch(const std::optional<TriageTask>& task, const TriageTarget& target,
	const ConfirmationDecision& decision) {
	if (!task || task->id != target.id || task->revision != target.revision || task->status != "open" || task->working
		|| !is_human_confirmation(task->title)) {
		return std::nullopt;
	}
	const bool confirmed = decision.action == ConfirmationAction::confirmed;
	const std::string marker = "Concordia 確認 " + decision.id + " / " + shared::format_iso_ms(decision.at) + " / " + decision.actor + " / "
		+ (confirmed ? "確認済み" : "問題あり");
	std::vector<std::string> parts;
	for (const auto& part : {task->body, marker, decision.note}) {
		if (!part.empty()) parts.push_back(part);
	}
	return ConfirmationPatch{confirmed ? "done" : "open", lapilli::text::js_join(parts, "\n\n")};
}

bool confirmation_readback(const std::optional<TriageTask>& task, const ConfirmationPatch& patch) {
	return task && task->status == patch.status && task->body == patch.description;
}

} // namespace concordia::taskflow
