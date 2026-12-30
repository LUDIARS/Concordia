// Domain: service-deployed-notify
// 配備とリリースの知らせの中身 (P7g)。説明は notices.hpp。
#include "deploy/notices.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace concordia::deploy {

using lapilli::json::Json;

namespace {

const std::string kZeroWidthSpace = "\xE2\x80\x8B";

std::string error_text(const std::exception& error) { return error.what(); }

bool is_plain_object(const Json& value) { return value.is_object(); }

//JS の split(/\r?\n/)
std::vector<std::string> split_lines(const std::string& text) {
	std::vector<std::string> out;
	std::size_t start = 0;
	while (true) {
		const auto at = text.find('\n', start);
		std::string piece = text.substr(start, at == std::string::npos ? std::string::npos : at - start);
		if (at != std::string::npos && !piece.empty() && piece.back() == '\r') piece.pop_back();
		out.push_back(std::move(piece));
		if (at == std::string::npos) break;
		start = at + 1;
	}
	return out;
}

std::string join(const std::vector<std::string>& items, std::string_view separator) {
	std::string out;
	for (std::size_t i = 0; i < items.size(); ++i) {
		if (i > 0) out += separator;
		out += items[i];
	}
	return out;
}

//[a, b, ...].filter(Boolean).join("\n")
std::string join_present(const std::vector<std::string>& items) {
	std::vector<std::string> kept;
	for (const auto& item : items) {
		if (!item.empty()) kept.push_back(item);
	}
	return join(kept, "\n");
}

std::string replace_all(std::string text, std::string_view from, std::string_view to) {
	std::size_t at = 0;
	while ((at = text.find(from, at)) != std::string::npos) {
		text.replace(at, from.size(), to);
		at += to.size();
	}
	return text;
}

bool is_word_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; }
bool is_ascii_alpha(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }

std::string unique_key(const NotifyTarget& target) {
	return target.kind + ":" + (target.subsidiary_id ? *target.subsidiary_id + ":" : std::string()) + target.target;
}

std::vector<NotifyTarget> unique_targets(const std::vector<NotifyTarget>& targets) {
	std::set<std::string> seen;
	std::vector<NotifyTarget> out;
	for (const auto& target : targets) {
		if (seen.insert(unique_key(target)).second) out.push_back(target);
	}
	return out;
}

//repo_origin の末尾の名前 (小文字)。無ければ nullopt
std::optional<std::string> origin_repo_name(const std::optional<std::string>& origin) {
	if (!origin || origin->empty()) return std::nullopt;
	std::string text = *origin;
	if (text.size() >= 4 && lapilli::text::ascii_lower(text.substr(text.size() - 4)) == ".git") text.erase(text.size() - 4);
	while (!text.empty() && text.back() == '/') text.pop_back();
	const auto at = text.find_last_of("/:");
	std::string tail = at == std::string::npos ? text : text.substr(at + 1);
	if (tail.empty()) return std::nullopt;
	return lapilli::text::ascii_lower(tail);
}

// ---- zod の形 ----

struct Shape {
	const Json& body;
	bool ok = true;

	//鍵が shape の外にあれば失敗 (.strict())
	void strict(const std::vector<std::string_view>& keys) {
		for (auto it = body.begin(); it != body.end(); ++it) {
			if (std::find(keys.begin(), keys.end(), std::string_view(it.key())) == keys.end()) ok = false;
		}
	}
	const Json* field(const char* name) {
		const auto it = body.find(name);
		if (it == body.end()) {
			ok = false;
			return nullptr;
		}
		return &*it;
	}
	//z.string()[.trim()].min(min).max(max)
	std::string string(const char* name, bool trim, std::size_t min, std::size_t max) {
		const auto* value = field(name);
		if (!value || !value->is_string()) {
			ok = false;
			return {};
		}
		std::string text = value->get<std::string>();
		if (trim) text = lapilli::text::js_trim(text);
		const auto length = lapilli::text::js_length(text);
		if (length < min || length > max) ok = false;
		return text;
	}
};

} // namespace

// ---- 宛先 ----

Json target_json(const NotifyTarget& target) {
	Json out{{"kind", target.kind}, {"target", target.target}};
	if (target.subsidiary_id && !target.subsidiary_id->empty()) out["subsidiaryId"] = *target.subsidiary_id;
	return out;
}

std::vector<NotifyTarget> parse_deploy_notify(const std::string& raw) {
	const auto parsed = lapilli::json::try_parse(raw);
	std::vector<NotifyTarget> out;
	if (!parsed || !parsed->is_array()) return out;
	for (const auto& item : *parsed) {
		if (!item.is_object()) continue;
		const auto kind = item.find("kind");
		const auto target = item.find("target");
		if (kind == item.end() || !kind->is_string() || target == item.end() || !target->is_string()) continue;
		const auto k = kind->get<std::string>();
		if (k != "discord" && k != "slack" && k != "cc-channel") continue;
		out.push_back({k, target->get<std::string>()});
	}
	return out;
}

Json policy_json(const NotificationPolicy& policy) {
	return Json{{"enabled", policy.enabled}, {"hq", policy.hq}, {"subsidiaryScope", policy.subsidiary_scope}, {"subsidiaryIds", policy.subsidiary_ids}};
}

std::optional<NotificationPolicy> parse_notification_policy(const std::optional<std::string>& raw) {
	if (!raw) return std::nullopt;
	const NotificationPolicy disabled;
	const auto parsed = lapilli::json::try_parse(*raw);
	if (!parsed || !parsed->is_object()) return disabled;
	const auto& row = *parsed;
	const auto enabled = row.find("enabled");
	const auto hq = row.find("hq");
	const auto scope = row.find("subsidiary_scope");
	const auto ids = row.find("subsidiary_ids");
	if (enabled == row.end() || !enabled->is_boolean() || hq == row.end() || !hq->is_boolean()) return disabled;
	if (scope == row.end() || !scope->is_string()) return disabled;
	const auto scope_name = scope->get<std::string>();
	if (scope_name != "none" && scope_name != "operating" && scope_name != "all" && scope_name != "selected") return disabled;
	if (ids == row.end() || !ids->is_array()) return disabled;
	for (const auto& id : *ids) {
		if (!id.is_string()) return disabled;
	}
	NotificationPolicy policy;
	policy.enabled = enabled->get<bool>();
	policy.hq = hq->get<bool>();
	policy.subsidiary_scope = scope_name;
	if (scope_name == "selected") {
		std::set<std::string> seen;
		for (const auto& id : *ids) {
			auto trimmed = lapilli::text::js_trim(id.get<std::string>());
			if (trimmed.empty() || !seen.insert(trimmed).second) continue;
			policy.subsidiary_ids.push_back(std::move(trimmed));
		}
	}
	return policy;
}

Json resolution_json(const TargetResolution& resolution) {
	Json targets = Json::array();
	for (const auto& target : resolution.targets) targets.push_back(target_json(target));
	return Json{{"targets", std::move(targets)}, {"hqCount", resolution.hq_count}, {"subsidiaryEligible", resolution.subsidiary_eligible}};
}

bool is_project_in_scope(const std::string& project, const std::vector<std::string>& projects) {
	const auto name = lapilli::text::ascii_lower(lapilli::text::js_trim(project));
	if (name.empty()) return false;
	return std::any_of(projects.begin(), projects.end(), [&](const std::string& p) { return lapilli::text::ascii_lower(lapilli::text::js_trim(p)) == name; });
}

namespace {

//明示の設定でこの子会社へ配るか。無効な子会社にはどの範囲でも配らない (TS 版 isSubsidiaryInPolicyScope)
bool is_in_policy_scope(const NotificationPolicy& policy, const std::string& project, const SubsidiaryCandidate& candidate) {
	if (!policy.enabled || !candidate.enabled) return false;
	if (policy.subsidiary_scope == "operating") return is_project_in_scope(project, candidate.projects);
	if (policy.subsidiary_scope == "selected") {
		return std::find(policy.subsidiary_ids.begin(), policy.subsidiary_ids.end(), candidate.subsidiary_id) != policy.subsidiary_ids.end();
	}
	return policy.subsidiary_scope == "all";
}

//need_bot なら、子会社の Bot が無い子会社のチャンネルは落とす (明示の設定では残して本社の Bot で送る)
void add_subsidiary_target(std::vector<NotifyTarget>& out, const SubsidiaryCandidate& row, bool need_bot) {
	if (row.kind != "subsidiary-channel") {
		out.push_back({row.kind, row.target});
		return;
	}
	const auto target = row.target.empty() ? row.intake_channel_id.value_or("") : row.target;
	if (target.empty() || (need_bot && row.bot_token_enc.value_or("").empty())) return;
	out.push_back({row.kind, target, row.subsidiary_id, row.bot_token_enc});
}

} // namespace

TargetResolution resolve_deployment_targets(const TargetInput& input) {
	TargetResolution out;
	if (input.policy && !input.policy->enabled) return out;
	const auto hq = input.policy && !input.policy->hq ? std::vector<NotifyTarget>{} : input.hq;
	auto all = hq;
	all.insert(all.end(), input.project_targets.begin(), input.project_targets.end());
	out.subsidiary_eligible = input.policy ? input.policy->subsidiary_scope != "none" : input.workflow == "revisor";
	for (const auto& row : input.subsidiaries) {
		if (input.policy) {
			if (is_in_policy_scope(*input.policy, input.project, row)) add_subsidiary_target(all, row, false);
		} else if (out.subsidiary_eligible && row.enabled && is_project_in_scope(input.project, row.projects)) {
			add_subsidiary_target(all, row, true);
		}
	}
	out.targets = unique_targets(all);
	out.hq_count = unique_targets(hq).size();
	return out;
}

std::vector<NotifyTarget> dedupe_targets(const std::vector<NotifyTarget>& targets) { return unique_targets(targets); }

std::optional<std::size_t> match_project_row(const std::vector<ProjectRowLike>& rows, const std::string& service_code) {
	const auto code = lapilli::text::js_trim(service_code);
	if (code.empty()) return std::nullopt;
	for (std::size_t i = 0; i < rows.size(); ++i) {
		if (rows[i].code == code) return i;
	}
	std::vector<std::string> candidates{lapilli::text::ascii_lower(code)};
	const auto dash = candidates.front().find('-');
	const auto base = candidates.front().substr(0, dash);
	if (!base.empty() && base != candidates.front()) candidates.push_back(base);
	for (const auto& candidate : candidates) {
		for (std::size_t i = 0; i < rows.size(); ++i) {
			if (lapilli::text::ascii_lower(rows[i].project) == candidate) return i;
		}
		for (std::size_t i = 0; i < rows.size(); ++i) {
			if (origin_repo_name(rows[i].repo_origin) == std::optional<std::string>(candidate)) return i;
		}
	}
	return std::nullopt;
}

// ---- 本文 ----

std::string compose_deployment_notice(const ServiceDeployedEvent& event, const std::optional<RevisorChanges>& changes, const std::string& resolved) {
	const auto head = "[" + event.code + "] デプロイ反映 " + lapilli::text::js_slice(event.previous_hash, 0, 7) + "→" +
		lapilli::text::js_slice(event.current_hash, 0, 7) + " / " + event.version;
	if (!changes) return head + "\n反映のみ（Revisor の差分情報を取得できませんでした）";
	auto lines = split_lines(lapilli::text::js_trim(changes->notice));
	if (lines.size() > 10) lines.resize(10);
	const auto notice = join(lines, "\n");
	return join_present({head, "merged PR " + std::to_string(changes->pull_requests) + " 本", notice.empty() ? "" : "> " + replace_all(notice, "\n", "\n> "), resolved});
}

std::string compose_release_notice(const ReleasePublishedEvent& event) {
	std::vector<std::string> lines;
	for (auto& line : split_lines(lapilli::text::js_trim(event.notice))) {
		if (!line.empty()) lines.push_back(std::move(line));
		if (lines.size() == 10) break;
	}
	return join_present({"【" + event.repository + " " + event.tag + " リリース】 " + lapilli::text::js_trim(event.title), join(lines, "\n"),
		lapilli::text::js_trim(event.release_url)});
}

std::string neutralize_package_update_text(std::string_view text) {
	std::string out;
	out.reserve(text.size());
	const auto lower = lapilli::text::ascii_lower(text);
	const auto word_at = [&](std::size_t at, std::string_view word) {
		return lower.compare(at, word.size(), word) == 0 && (at + word.size() >= lower.size() || !is_word_char(lower[at + word.size()]));
	};
	for (std::size_t i = 0; i < text.size(); ++i) {
		out += text[i];
		if (text[i] == '@' && (word_at(i + 1, "everyone") || word_at(i + 1, "here"))) {
			out += kZeroWidthSpace;
		} else if (text[i] == '<' && i + 1 < text.size()) {
			const char next = text[i + 1];
			bool hit = next == '@' || next == '#' || next == '&' || next == '!';
			if (!hit && next == ':') {
				std::size_t j = i + 2;
				while (j < text.size() && is_ascii_alpha(text[j])) ++j;
				hit = j > i + 2 && j < text.size() && text[j] == ':';
			}
			if (hit) out += kZeroWidthSpace;
		}
	}
	return out;
}

std::string sanitize_slack_mentions(std::string_view text) {
	std::string out;
	out.reserve(text.size());
	const auto lower = lapilli::text::ascii_lower(text);
	for (std::size_t i = 0; i < text.size();) {
		if (text[i] == '<' && i + 1 < text.size() && text[i + 1] == '!') {
			bool hit = false;
			for (const std::string_view word : {"channel", "here", "everyone"}) {
				if (lower.compare(i + 2, word.size(), word) == 0 && i + 2 + word.size() < text.size() && text[i + 2 + word.size()] == '>') {
					out += "<" + kZeroWidthSpace + "!" + std::string(text.substr(i + 2, word.size())) + ">";
					i += 3 + word.size();
					hit = true;
					break;
				}
			}
			if (hit) continue;
		}
		out += text[i];
		++i;
	}
	return replace_all(out, "<@", "<" + kZeroWidthSpace + "@");
}

std::string compose_project_created_notice(const ProjectCreatedEvent& event) {
	return join_present({"【" + event.repository + " 新規プロジェクト】 " + event.code + " " + event.project, lapilli::text::js_trim(event.repo_url)});
}

// ---- 本文の検査 ----

bool is_zod_datetime(std::string_view text) {
	if (text.size() < 20 || text.back() != 'Z') return false;
	const auto digit = [](char c) { return c >= '0' && c <= '9'; };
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
	if (year < 0 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return false;
	const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (day > days[month - 1] + (month == 2 && leap ? 1 : 0)) return false;
	const auto rest = text.substr(19, text.size() - 20);
	if (rest.empty()) return true;
	if (rest[0] != '.' || rest.size() < 2) return false;
	return std::all_of(rest.begin() + 1, rest.end(), digit);
}

bool is_zod_url(std::string_view text) { return lapilli::url::parse(text).has_value(); }

std::optional<ServiceDeployedEvent> parse_service_deployed(const Json& body) {
	if (!is_plain_object(body)) return std::nullopt;
	Shape shape{body};
	shape.strict({"code", "previousHash", "currentHash", "version", "startedAt", "restartCount"});
	ServiceDeployedEvent event;
	event.code = shape.string("code", true, 1, 32);
	event.previous_hash = shape.string("previousHash", true, 7, 128);
	event.current_hash = shape.string("currentHash", true, 7, 128);
	event.version = shape.string("version", true, 1, 128);
	event.started_at = shape.string("startedAt", false, 0, static_cast<std::size_t>(-1));
	if (!is_zod_datetime(event.started_at)) shape.ok = false;
	const auto* count = shape.field("restartCount");
	if (!count || !count->is_number()) {
		shape.ok = false;
	} else {
		const double value = count->get<double>();
		if (!std::isfinite(value) || std::floor(value) != value || value < 0) shape.ok = false;
		event.restart_count = value;
	}
	if (!shape.ok) return std::nullopt;
	return event;
}

std::optional<ReleasePublishedEvent> parse_release_published(const Json& body) {
	if (!is_plain_object(body)) return std::nullopt;
	Shape shape{body};
	shape.strict({"repository", "kind", "tag", "previousTag", "version", "title", "notice", "releaseUrl", "publishedAt"});
	ReleasePublishedEvent event;
	event.repository = shape.string("repository", true, 1, 512);
	const auto* kind = shape.field("kind");
	if (!kind || !kind->is_string() || (kind->get<std::string>() != "major" && kind->get<std::string>() != "minor")) {
		shape.ok = false;
	} else {
		event.kind = kind->get<std::string>();
	}
	event.tag = shape.string("tag", true, 1, 128);
	const auto* previous = shape.field("previousTag");
	if (previous && !previous->is_null()) event.previous_tag = shape.string("previousTag", true, 1, 128);
	event.version = shape.string("version", true, 1, 128);
	event.title = shape.string("title", true, 1, 512);
	event.notice = shape.string("notice", false, 0, 20000);
	event.release_url = shape.string("releaseUrl", false, 0, 2048);
	if (shape.ok && !is_zod_url(event.release_url)) shape.ok = false;
	event.published_at = shape.string("publishedAt", false, 0, static_cast<std::size_t>(-1));
	if (!is_zod_datetime(event.published_at)) shape.ok = false;
	if (!shape.ok) return std::nullopt;
	return event;
}

std::optional<PackageUpdateEvent> parse_package_updates(const Json& body) {
	if (!is_plain_object(body)) return std::nullopt;
	Shape shape{body};
	shape.strict({"source", "runId", "messages"});
	PackageUpdateEvent event;
	const auto* source = shape.field("source");
	if (!source || !source->is_string() || source->get<std::string>() != "ergo-watch") {
		shape.ok = false;
	} else {
		event.source = "ergo-watch";
	}
	event.run_id = shape.string("runId", false, 1, 128);
	const auto* messages = shape.field("messages");
	if (!messages || !messages->is_array() || messages->size() < 1 || messages->size() > 20) {
		shape.ok = false;
	} else {
		for (const auto& item : *messages) {
			if (!is_plain_object(item)) {
				shape.ok = false;
				break;
			}
			Shape message{item};
			message.strict({"text", "private"});
			PackageUpdateMessage out;
			out.text = message.string("text", false, 1, 1900);
			const auto* flag = message.field("private");
			if (!flag || !flag->is_boolean()) {
				message.ok = false;
			} else {
				out.is_private = flag->get<bool>();
			}
			if (!message.ok) shape.ok = false;
			event.messages.push_back(std::move(out));
		}
	}
	if (!shape.ok) return std::nullopt;
	return event;
}

// ---- 配送 ----

Json delivery_results_json(const std::vector<DeliveryResult>& results) {
	Json out = Json::array();
	for (const auto& result : results) {
		Json item{{"target", target_json(result.target)}};
		if (result.error) item["error"] = *result.error;
		out.push_back(std::move(item));
	}
	return out;
}

std::string target_key(const NotifyTarget& target) { return target.kind + ":" + target.target; }

namespace {

std::vector<std::string> keys_of(const std::vector<NotifyTarget>& targets) {
	std::vector<std::string> out;
	for (const auto& target : targets) out.push_back(target_key(target));
	return out;
}

struct NoticeTurn {
	const NoticeLedger& ledger;
	~NoticeTurn() {
		if (ledger.end) ledger.end();
	}
};

DeliveryOutcome deliver_due(const std::vector<NotifyTarget>& targets, const std::vector<std::string>& due, const NoticeLedger& ledger, const std::string& content,
	const DeliveryPorts& ports) {
	std::vector<NotifyTarget> now;
	for (const auto& target : targets) {
		if (std::find(due.begin(), due.end(), target_key(target)) != due.end()) now.push_back(target);
	}
	auto out = deliver_notice(now, content, ports);
	for (const auto& result : out.delivered) ledger.delivered(target_key(result.target));
	return out;
}

} // namespace

DeliveryOutcome deliver_notice(const std::vector<NotifyTarget>& targets, const std::string& content, const DeliveryPorts& ports) {
	DeliveryOutcome out;
	for (const auto& target : targets) {
		try {
			if (target.kind == "discord") {
				if (!ports.discord) throw std::runtime_error("delivery failed");
				ports.discord(target.target, content);
			} else if (target.kind == "slack") {
				if (!ports.slack) throw std::runtime_error("delivery failed");
				ports.slack(target.target, content);
			} else if (target.kind == "subsidiary-channel") {
				if (!ports.subsidiary_channel) throw std::runtime_error("delivery failed");
				ports.subsidiary_channel(target.target, target.bot_token_enc, content);
			} else {
				if (!ports.cc_channel) throw std::runtime_error("delivery failed");
				ports.cc_channel(content);
			}
			out.delivered.push_back({target, std::nullopt});
		} catch (const std::exception& error) {
			out.failed.push_back({target, error_text(error)});
		} catch (...) {
			out.failed.push_back({target, std::string("delivery failed")});
		}
	}
	return out;
}

Json deployment_outcome_json(const DeploymentOutcome& outcome) {
	return Json{{"duplicate", outcome.duplicate}, {"delivered", delivery_results_json(outcome.results.delivered)},
		{"failed", delivery_results_json(outcome.results.failed)}, {"fallback", outcome.fallback}};
}

DeploymentOutcome handle_service_deployment(const ServiceDeployedEvent& event, const NoticeLedger& ledger,
	const DeploymentLookup& lookup, const DeliveryPorts& ports) {
	DeploymentOutcome out;
	const auto project = lookup.find_project(event.code);
	//登録の無いサービスでも本社には「反映のみ」で知らせる
	const auto targets = project ? project->targets : lookup.hq_targets ? lookup.hq_targets() : std::vector<NotifyTarget>{};
	const auto due = ledger.begin(keys_of(targets));
	if (!due) {
		out.duplicate = true;
		return out;
	}
	const NoticeTurn turn{ledger};
	if (!project) {
		out.results = deliver_due(targets, *due, ledger, compose_deployment_notice(event, std::nullopt), ports);
		out.fallback = true;
		return out;
	}
	std::optional<RevisorChanges> changes;
	if (project->repo_origin && !project->repo_origin->empty() && lookup.changes) {
		try {
			changes = lookup.changes(*project->repo_origin, event.previous_hash, event.current_hash);
		} catch (const std::exception&) {
			changes.reset();
		}
	}
	std::string resolved;
	if (changes && lookup.resolved_reports) {
		try {
			resolved = lookup.resolved_reports(project->code, event, changes->numbers);
		} catch (const std::exception&) {
			resolved.clear();
		}
	}
	out.results = deliver_due(targets, *due, ledger, compose_deployment_notice(event, changes, resolved), ports);
	out.fallback = !changes.has_value();
	return out;
}

// ---- リリース ----

Json release_outcome_json(const ReleaseOutcome& outcome) {
	return Json{{"duplicate", outcome.duplicate}, {"unconfigured", outcome.unconfigured}, {"delivered", delivery_results_json(outcome.results.delivered)},
		{"failed", delivery_results_json(outcome.results.failed)}};
}

ReleaseOutcome handle_release_published(const ReleasePublishedEvent& event, const NoticeLedger& ledger,
	const std::function<std::vector<NotifyTarget>(const std::string& repository)>& targets, const DeliveryPorts& ports) {
	ReleaseOutcome out;
	const auto resolved = targets(event.repository);
	const auto due = ledger.begin(keys_of(resolved));
	if (!due) {
		out.duplicate = true;
		return out;
	}
	const NoticeTurn turn{ledger};
	if (resolved.empty()) {
		out.unconfigured = true;
		return out;
	}
	out.results = deliver_due(resolved, *due, ledger, compose_release_notice(event), ports);
	return out;
}

std::vector<NotifyTarget> release_targets(const std::optional<ReleaseProject>& project, const std::vector<NotifyTarget>& hq,
	const SubsidiaryCandidates& subsidiaries) {
	if (!project) return dedupe_targets(hq);
	const auto policy = parse_notification_policy(project->release_notification);
	return resolve_deployment_targets({project->project, hq, {}, project->revisor_workflow, subsidiaries ? subsidiaries(policy.has_value()) : std::vector<SubsidiaryCandidate>{}, policy})
		.targets;
}

std::vector<NotifyTarget> deploy_targets(const std::string& project, const std::string& deploy_notify, const std::optional<std::string>& deploy_notification,
	const std::optional<std::string>& revisor_workflow, const std::vector<NotifyTarget>& hq, const SubsidiaryCandidates& subsidiaries) {
	const auto policy = parse_notification_policy(deploy_notification);
	return resolve_deployment_targets({project, hq, parse_deploy_notify(deploy_notify), revisor_workflow,
		subsidiaries ? subsidiaries(policy.has_value()) : std::vector<SubsidiaryCandidate>{}, policy}).targets;
}

// ---- パッケージ更新 ----

Json package_outcome_json(const PackageUpdateOutcome& outcome) {
	Json failed = Json::array();
	for (const auto& failure : outcome.failed) failed.push_back(Json{{"index", failure.index}, {"error", failure.error}});
	return Json{{"delivered", outcome.delivered}, {"failed", std::move(failed)}, {"duplicate", outcome.duplicate}};
}

PackageUpdateOutcome handle_package_updates(const PackageUpdateEvent& event, const PackageUpdateLedgerPorts& ledger,
	const std::function<void(const std::string& content)>& post) {
	PackageUpdateOutcome out;
	std::size_t claimed = 0;
	for (std::size_t index = 0; index < event.messages.size(); ++index) {
		if (!ledger.claim(event.run_id, index)) continue;
		++claimed;
		try {
			post(neutralize_package_update_text(event.messages[index].text));
			++out.delivered;
		} catch (const std::exception& error) {
			ledger.release(event.run_id, index);
			out.failed.push_back({index, error_text(error)});
		} catch (...) {
			ledger.release(event.run_id, index);
			out.failed.push_back({index, "delivery failed"});
		}
	}
	out.duplicate = claimed == 0;
	return out;
}

// ---- 新規プロジェクト ----

Json project_notice_outcome_json(const ProjectNoticeOutcome& outcome) {
	return Json{{"skipped", outcome.skipped}, {"unconfigured", outcome.unconfigured}, {"delivered", outcome.delivered},
		{"failed", outcome.failed ? Json(*outcome.failed) : Json(nullptr)}};
}

ProjectNoticeOutcome handle_project_pushed(const std::function<std::optional<ProjectCreatedEvent>()>& claim, bool channel_configured,
	const std::function<void(const std::string& content)>& post) {
	ProjectNoticeOutcome out;
	const auto event = claim();
	if (!event) {
		out.skipped = true;
		return out;
	}
	if (!channel_configured) {
		out.unconfigured = true;
		return out;
	}
	try {
		post(compose_project_created_notice(*event));
		out.delivered = true;
	} catch (const std::exception& error) {
		out.failed = error_text(error);
	} catch (...) {
		out.failed = "project created notification delivery failed";
	}
	return out;
}

// ---- Cc 自身の配備 ----

std::optional<ServiceDeployedEvent> self_deployment_event(const std::optional<std::string>& current_hash, const std::optional<std::string>& previous_hash,
	const std::string& version, const std::string& started_at) {
	const auto current = lapilli::text::js_trim(current_hash.value_or(""));
	const auto previous = lapilli::text::js_trim(previous_hash.value_or(""));
	if (lapilli::text::js_length(current) < 7 || lapilli::text::js_length(previous) < 7) return std::nullopt;
	//長さの違う短い hash どうしでも同じ版とみなす
	if (current.rfind(previous, 0) == 0 || previous.rfind(current, 0) == 0) return std::nullopt;
	ServiceDeployedEvent event;
	event.code = kSelfServiceCode;
	event.previous_hash = previous;
	event.current_hash = current;
	event.version = version;
	event.started_at = started_at;
	event.restart_count = 0;
	return event;
}

std::optional<std::string> compose_confirm_result_notice(const std::string& action, const std::string& service, const std::string& principal,
	const std::string& message) {
	std::string head;
	if (action == "ok") {
		head = "【動作確認 OK】";
	} else if (action == "ng") {
		head = "【動作確認 NG】";
	} else {
		return std::nullopt;
	}
	auto text = head + service + " (" + principal + ")";
	const auto body = lapilli::text::js_trim(message);
	if (!body.empty()) text += "\n" + body;
	return neutralize_package_update_text(text);
}

} // namespace concordia::deploy
