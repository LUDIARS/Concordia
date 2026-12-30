// Domain: conflux-integration
// Revisor のマージの観測と、Conflux へのフック・マージ後の再試遊の受付 (P7e)。説明は merge_return.hpp。
#include "conflux/merge_return.hpp"

#include "shared/iso_time.hpp"
#include "shared/repo_origin.hpp"

#include <lapilli/http/client.hpp>
#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <algorithm>
#include <chrono>
#include <regex>

namespace concordia::conflux {

using lapilli::json::Json;
using lapilli::sqlite::Database;
using lapilli::sqlite::Statement;

namespace {

std::int64_t system_now_ms() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

//JavaScript の文字列の長さ (UTF-16 の単位)
std::size_t js_length(const std::string& text) {
	std::size_t out = 0;
	for (std::size_t i = 0; i < text.size();) {
		const auto c = static_cast<unsigned char>(text[i]);
		std::size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
		out += len == 4 ? 2 : 1;
		i += len;
	}
	return out;
}

bool text_ok(const Json& value, std::size_t max = 256) {
	return value.is_string() && js_length(value.get<std::string>()) >= 1 && js_length(value.get<std::string>()) <= max;
}

std::string lower(const std::string& text) { return lapilli::text::ascii_lower(text); }

const std::vector<std::string> kHookColumns = {"key", "path", "payload", "attempts", "next_attempt", "delivered_at", "last_failure_at",
	"last_failure_reason"};
const std::vector<std::string> kReturnColumns = {"id", "project_code", "merge_commit_sha", "branch", "observation_key", "status", "reason",
	"build_key", "instruction_id", "observed_at"};
const std::vector<std::string> kReturnProjectColumns = {"project_code", "enabled_at"};

void verify(const char* table, const std::vector<std::string>& required, const std::vector<std::string>& columns) {
	std::string missing;
	for (const auto& name : required) {
		if (std::find(columns.begin(), columns.end(), name) == columns.end()) missing += (missing.empty() ? "" : ", ") + name;
	}
	if (!missing.empty()) throw ConfluxSchemaError(std::string(table) + " lacks columns: " + missing + " (apply the TS migrations first)");
}

MergeReturnRecord read_record(const Statement& s) {
	MergeReturnRecord row;
	row.project_code = s.column_text(1);
	row.merge_commit_sha = s.column_text(2);
	row.branch = s.column_text(3);
	row.observation_key = s.column_text(4);
	row.status = s.column_text(5);
	row.reason = s.column_optional<std::string>(6);
	row.build_key = s.column_optional<std::string>(7);
	row.instruction_id = s.column_optional<std::string>(8);
	row.observed_at = s.column_int64(9);
	return row;
}

constexpr const char* kSelectReturn = "SELECT id, project_code, merge_commit_sha, branch, observation_key, status, reason, build_key, "
									  "instruction_id, observed_at FROM merge_playtest_returns";

std::optional<MergeReturnRecord> find_in(Database& db, const std::string& key) {
	auto statement = db.prepare(std::string(kSelectReturn) + " WHERE observation_key = ?");
	statement.bind_all(key);
	return statement.first(read_record);
}

} // namespace

ConfluxConfig read_conflux_config(const std::function<std::optional<std::string>(const char*)>& env) {
	const auto value = [&env](const char* key) -> std::string { return env ? lapilli::text::js_trim(env(key).value_or("")) : std::string(); };
	ConfluxConfig config;
	if (const auto raw = value("CONCORDIA_CONFLUX_INTEGRATIONS"); !raw.empty()) {
		const auto invalid = [] { return ConfluxConfigError("Invalid CONCORDIA_CONFLUX_INTEGRATIONS"); };
		const auto parsed = lapilli::json::try_parse(raw);
		if (!parsed || !parsed->is_array() || parsed->size() > 100) throw invalid();
		static const std::regex repository(R"(^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$)");
		static const std::regex commit(R"(^[a-f0-9]{7,40}$)");
		for (const auto& item : *parsed) {
			if (!item.is_object()) throw invalid();
			const auto field = [&item](const char* key) { return item.contains(key) ? item[key] : Json(nullptr); };
			if (!text_ok(field("prId")) || !text_ok(field("projectCode")) || !text_ok(field("decisionId")) || !field("repository").is_string() ||
				!field("commit").is_string()) {
				throw invalid();
			}
			IntegrationBinding binding{field("prId").get<std::string>(), field("projectCode").get<std::string>(),
				field("repository").get<std::string>(), field("decisionId").get<std::string>(), field("commit").get<std::string>()};
			if (!std::regex_match(binding.repository, repository) || !std::regex_match(binding.commit, commit)) throw invalid();
			config.integrations.push_back(std::move(binding));
		}
	}
	if (const auto raw = value("CONCORDIA_MERGE_PLAYTEST_RETURN"); !raw.empty()) {
		const auto invalid = [] { return ConfluxConfigError("Invalid CONCORDIA_MERGE_PLAYTEST_RETURN"); };
		const auto parsed = lapilli::json::try_parse(raw);
		if (!parsed || !parsed->is_object()) throw invalid();
		static const std::regex code(R"(^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$)");
		for (auto it = parsed->begin(); it != parsed->end(); ++it) {
			if (!std::regex_match(it.key(), code) || !it.value().is_object()) throw invalid();
			const auto& entry = it.value();
			for (auto field = entry.begin(); field != entry.end(); ++field) {
				if (field.key() != "platforms" && field.key() != "agent" && field.key() != "build") throw invalid();	//strict
			}
			MergeReturnSettings settings;
			if (!entry.contains("platforms") || !entry["platforms"].is_array() || entry["platforms"].empty() || entry["platforms"].size() > 32) {
				throw invalid();
			}
			for (const auto& platform : entry["platforms"]) {
				if (!text_ok(platform, 100)) throw invalid();
				settings.platforms.push_back(platform.get<std::string>());
			}
			if (entry.contains("agent")) {
				const auto& agent = entry["agent"];
				if (!agent.is_string()) throw invalid();
				const auto name = agent.get<std::string>();
				if (name != "muse" && name != "dots" && name != "ingenium") throw invalid();
				settings.agent = name;
			}
			if (entry.contains("build")) {
				if (!entry["build"].is_boolean()) throw invalid();
				settings.build = entry["build"].get<bool>();
			}
			config.merge_returns[it.key()] = std::move(settings);
		}
		//C++ 版は指令の橋 (Muse・Dots への指令) を持たない。受けても指令を出せないので起動を止める
		for (const auto& [project, settings] : config.merge_returns) {
			if (settings.agent != "ingenium") {
				throw ConfluxConfigError("CONCORDIA_MERGE_PLAYTEST_RETURN." + project + ".agent \"" + settings.agent +
					"\" is not supported by the C++ edition (only \"ingenium\")");
			}
		}
	}
	const auto base = value("CONFLUX_URL");
	const auto token = value("CONFLUX_HOOK_TOKEN");
	if (!base.empty()) {
		const auto url = lapilli::url::parse(base);
		if (!url) throw ConfluxConfigError("Invalid CONFLUX_URL");
		const bool local = url->hostname == "127.0.0.1" || url->hostname == "localhost" || url->hostname == "[::1]";
		if ((url->protocol != "https:" && url->protocol != "http:") || !url->username.empty() || !url->password.empty() || !url->search.empty() ||
			!url->hash.empty() || (url->protocol == "http:" && !local)) {
			throw ConfluxConfigError("Invalid CONFLUX_URL");
		}
		if (!token.empty()) {
			auto href = url->href();
			while (!href.empty() && href.back() == '/') href.pop_back();
			config.hook = ConfluxHook{href, token};
		}
	}
	return config;
}

std::string decide_merge_return(bool duplicate, bool enabled, bool breaker_open) {
	if (duplicate) return "duplicate";
	if (!enabled) return "disabled";
	if (breaker_open) return "breaker_open";
	return "queued";
}

std::string merge_return_key(const MergeReturnTarget& target) {
	return "merge-return:" + target.project_code + ":" + target.merge_commit_sha;
}

bool is_merge_commit(const std::optional<std::string>& sha) {
	static const std::regex pattern(R"(^[0-9a-f]{40}$)");
	return sha && std::regex_match(*sha, pattern);
}

std::string merge_observation_key(const std::string& project_code, const std::string& pr_id, const std::string& sha) {
	return Json::array({project_code, pr_id, sha}).dump();
}

std::optional<Json> integration_event(const IntegrationBinding& binding, const IntegrationPr& pr) {
	if (pr.status != "merged" || lower(pr.repository) != lower(binding.repository) || pr.head_sha.rfind(binding.commit, 0) != 0) {
		return std::nullopt;
	}
	return Json{{"source", "revisor"}, {"outcome", "integrated"}, {"projectCode", binding.project_code}, {"decisionId", binding.decision_id},
		{"commit", binding.commit}, {"ref", pr.id}};
}

void ensure_conflux_schema(Database& db) {
	const auto hook = db.table_columns("conflux_hook_outbox");
	if (hook.empty()) {
		//移行 152 の表と索引 → 153 の列と索引 (同じ順に当てて、sqlite_master に残る文を TS 版と揃える)
		db.exec(R"SQL(CREATE TABLE conflux_hook_outbox (
        key TEXT PRIMARY KEY,
        path TEXT NOT NULL,
        payload TEXT NOT NULL,
        attempts INTEGER NOT NULL DEFAULT 0,
        next_attempt INTEGER NOT NULL DEFAULT 0,
        delivered_at INTEGER
      ))SQL");
		db.exec("CREATE INDEX conflux_hook_pending ON conflux_hook_outbox(delivered_at, next_attempt)");
		db.exec("ALTER TABLE conflux_hook_outbox ADD COLUMN last_failure_at INTEGER");
		db.exec("ALTER TABLE conflux_hook_outbox ADD COLUMN last_failure_reason TEXT");
		db.exec("CREATE INDEX conflux_hook_last_failure ON conflux_hook_outbox(last_failure_at DESC)");
	} else {
		verify("conflux_hook_outbox", kHookColumns, hook);
	}
	const auto returns = db.table_columns("merge_playtest_returns");
	if (returns.empty()) {
		db.exec(R"SQL(CREATE TABLE merge_playtest_returns (
        id INTEGER PRIMARY KEY,
        project_code TEXT NOT NULL,
        merge_commit_sha TEXT NOT NULL,
        branch TEXT NOT NULL,
        observation_key TEXT NOT NULL UNIQUE,
        status TEXT NOT NULL CHECK (status IN ('queued', 'disabled', 'duplicate', 'breaker_open', 'build_rejected')),
        reason TEXT,
        build_key TEXT,
        instruction_id TEXT,
        observed_at INTEGER NOT NULL
      ))SQL");
		db.exec(R"SQL(CREATE UNIQUE INDEX merge_playtest_return_queued
        ON merge_playtest_returns(project_code, merge_commit_sha) WHERE status = 'queued')SQL");
	} else {
		verify("merge_playtest_returns", kReturnColumns, returns);
	}
	const auto projects = db.table_columns("merge_playtest_return_projects");
	if (projects.empty()) {
		db.exec(R"SQL(CREATE TABLE merge_playtest_return_projects (
        project_code TEXT PRIMARY KEY,
        enabled_at INTEGER NOT NULL
      ))SQL");
	} else {
		verify("merge_playtest_return_projects", kReturnProjectColumns, projects);
	}
}

BreakerState read_breaker(Database& db, std::int64_t now_ms) {
	const auto columns = db.table_columns("autonomous_loop_breaker");
	if (columns.empty()) return {};
	const bool has_cooldown = std::find(columns.begin(), columns.end(), "cooldown_ms") != columns.end();
	auto statement = db.prepare(std::string("SELECT opened_at, reason, ") + (has_cooldown ? "cooldown_ms" : "NULL") +
		" FROM autonomous_loop_breaker WHERE id = 1");
	const auto row = statement.first([](const Statement& s) {
		return std::tuple(s.column_optional<std::int64_t>(0), s.column_optional<std::string>(1), s.column_optional<std::int64_t>(2));
	});
	if (!row) return {};
	const auto& [opened_at, reason, cooldown] = *row;
	if (!opened_at) return {};
	//冷却が過ぎていれば TS 版の readCurrent は閉じる。C++ 版は書かずに CLOSED と読む
	if (cooldown && now_ms - *opened_at >= *cooldown) return {};
	return {true, reason};
}

MergeReturnStore::MergeReturnStore(Database db) : db_(std::move(db)) {}

std::optional<MergeReturnRecord> MergeReturnStore::find(const std::string& observation_key) {
	const std::lock_guard lock(mutex_);
	return find_in(db_, observation_key);
}

std::map<std::string, std::int64_t> MergeReturnStore::sync_enabled_projects(const std::vector<std::string>& codes, std::int64_t now) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	std::map<std::string, std::int64_t> enabled;
	db_.prepare("SELECT project_code, enabled_at FROM merge_playtest_return_projects").for_each([&enabled](const Statement& s) {
		enabled[s.column_text(0)] = s.column_int64(1);
	});
	const std::set<std::string> desired(codes.begin(), codes.end());
	for (auto it = enabled.begin(); it != enabled.end();) {
		if (desired.count(it->first)) {
			++it;
			continue;
		}
		auto remove = db_.prepare("DELETE FROM merge_playtest_return_projects WHERE project_code = ?");
		remove.bind_all(it->first);
		remove.run();
		it = enabled.erase(it);
	}
	for (const auto& code : desired) {
		if (enabled.count(code)) continue;
		auto insert = db_.prepare("INSERT INTO merge_playtest_return_projects (project_code, enabled_at) VALUES (?, ?)");
		insert.bind_all(code, now);
		insert.run();
		enabled[code] = now;
	}
	tx.commit();
	return enabled;
}

std::optional<MergeReturnRecord> MergeReturnStore::observe(const std::string& observation_key, const MergeReturnTarget& target,
	const std::optional<MergeReturnSettings>& settings, std::int64_t now) {
	const std::lock_guard lock(mutex_);
	lapilli::sqlite::Transaction tx(db_);
	if (find_in(db_, observation_key)) return std::nullopt;
	auto queued = db_.prepare("SELECT 1 FROM merge_playtest_returns WHERE project_code = ? AND merge_commit_sha = ? AND status = 'queued'");
	queued.bind_all(target.project_code, target.merge_commit_sha);
	const bool already_queued = queued.first([](const Statement&) { return true; }).has_value();
	const auto breaker = !already_queued && settings ? read_breaker(db_, now) : BreakerState{};
	const auto decision = decide_merge_return(already_queued, settings.has_value(), breaker.open);
	MergeReturnRecord record;
	record.project_code = target.project_code;
	record.merge_commit_sha = target.merge_commit_sha;
	record.branch = target.branch;
	record.observation_key = observation_key;
	record.observed_at = now;
	record.status = decision;
	if (decision == "breaker_open") record.reason = breaker.reason;
	if (decision == "queued" && settings && settings->build) {
		//Conflux のビルドの走り手は C++ 版に無い (TS 版の buildForMerge の canBuild が偽のときと同じ記録)
		record.status = "build_rejected";
		record.reason = target.branch.empty() || target.branch.size() > 200 || !is_merge_commit(target.merge_commit_sha) ? "invalid_build_target"
																												  : "build_not_enabled";
	}
	//ingenium は指令を出さない (再試遊は Gen5 の送り手が受付の記録を見てローカルで起こす)。build_key は agent のビルドなので空
	auto insert = db_.prepare(R"SQL(INSERT INTO merge_playtest_returns
      (project_code, merge_commit_sha, branch, observation_key, status, reason, build_key, instruction_id, observed_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?))SQL");
	insert.bind_all(record.project_code, record.merge_commit_sha, record.branch, record.observation_key, record.status, record.reason,
		record.build_key, record.instruction_id, record.observed_at);
	insert.run();
	tx.commit();
	return record;
}

std::vector<MergeReturnRecord> MergeReturnStore::recent() {
	const std::lock_guard lock(mutex_);
	std::vector<MergeReturnRecord> out;
	db_.prepare(std::string(kSelectReturn) + " ORDER BY id DESC LIMIT 100").for_each([&out](const Statement& s) { out.push_back(read_record(s)); });
	return out;
}

void MergeReturnStore::enqueue_hook(const std::string& key, const std::string& path, const Json& payload) {
	const std::lock_guard lock(mutex_);
	auto insert = db_.prepare("INSERT INTO conflux_hook_outbox (key, path, payload) VALUES (?, ?, ?) ON CONFLICT(key) DO NOTHING");
	insert.bind_all(key, path, payload.dump());
	insert.run();
}

bool MergeReturnStore::has_hook(const std::string& key) {
	const std::lock_guard lock(mutex_);
	auto statement = db_.prepare("SELECT 1 FROM conflux_hook_outbox WHERE key = ?");
	statement.bind_all(key);
	return statement.first([](const Statement&) { return true; }).has_value();
}

std::vector<PendingHook> MergeReturnStore::pending_hooks(std::int64_t now) {
	const std::lock_guard lock(mutex_);
	std::vector<PendingHook> out;
	auto statement = db_.prepare(R"SQL(SELECT key, path, payload, attempts FROM conflux_hook_outbox
      WHERE delivered_at IS NULL AND next_attempt <= ? ORDER BY rowid LIMIT 20)SQL");
	statement.bind_all(now);
	statement.for_each([&out](const Statement& s) { out.push_back({s.column_text(0), s.column_text(1), s.column_text(2), s.column_int64(3)}); });
	return out;
}

void MergeReturnStore::finish_hook(const std::string& key, std::int64_t now, std::optional<std::int64_t> retry_ms, const std::string& reason) {
	const std::lock_guard lock(mutex_);
	if (!retry_ms) {
		auto update = db_.prepare("UPDATE conflux_hook_outbox SET delivered_at = ? WHERE key = ?");
		update.bind_all(now, key);
		update.run();
		return;
	}
	auto update = db_.prepare(R"SQL(UPDATE conflux_hook_outbox
        SET attempts = attempts + 1, next_attempt = ?, last_failure_at = ?, last_failure_reason = ? WHERE key = ?)SQL");
	update.bind_all(now + *retry_ms, now, reason, key);
	update.run();
}

MergeObserver::MergeObserver(MergeObserverDeps deps) : deps_(std::move(deps)) {
	if (!deps_.now) deps_.now = system_now_ms;
}

bool MergeObserver::is_old(const pr::LocalPr& pr, const std::string& project) const {
	const auto since = deps_.enabled_at.find(project);
	if (since == deps_.enabled_at.end()) return false;
	const auto at = shared::parse_iso_ms(pr.updated_at);
	return !(at && *at >= since->second);
}

bool MergeObserver::can_discover() const { return !deps_.enabled_at.empty(); }

bool MergeObserver::observe(const pr::LocalPr& pr) {
	const auto project = deps_.find_project_by_repo_origin ? deps_.find_project_by_repo_origin(pr.repository) : std::nullopt;
	if (!project) return true;
	if (is_old(pr, project->code)) return true;
	if (pr.status != "merged" || !is_merge_commit(pr.merge_commit_sha) || pr.base_ref.empty()) return false;
	const auto key = merge_observation_key(project->code, pr.id, *pr.merge_commit_sha);
	const auto record = deps_.store->observe(key, {project->code, *pr.merge_commit_sha, pr.base_ref},
		deps_.settings ? deps_.settings(project->code) : std::nullopt, deps_.now());
	if (record) {
		if (deps_.report) {
			deps_.report("Revisor merge return observed: " + project->code + " " + record->status +
				(record->status == "breaker_open" && record->reason ? " (" + *record->reason + ")" : ""));
		}
		//保存が確定した後に知らせる。購読側の失敗で受付を失敗させない
		if (deps_.on_recorded) {
			try {
				deps_.on_recorded(*record);
			} catch (const std::exception&) {
			}
		}
	}
	return true;
}

void MergeObserver::discover(const std::atomic<bool>& stopping) {
	if (!can_discover()) return;
	std::int64_t enabled_from = deps_.enabled_at.begin()->second;
	for (const auto& [code, at] : deps_.enabled_at) enabled_from = std::min(enabled_from, at);
	std::map<std::string, ObserverProject> projects;
	for (const auto& project : deps_.list_projects ? deps_.list_projects() : std::vector<ObserverProject>{}) {
		if (!project.repo_origin || project.repo_origin->empty() || !deps_.enabled_at.count(project.code)) continue;
		projects[lower(shared::normalize_repo_origin(*project.repo_origin))] = project;
	}
	for (const auto& summary : deps_.list_merges(enabled_from)) {
		if (stopping) return;
		const auto project = projects.find(lower(summary.repository));
		if (project == projects.end() || is_old(summary, project->second.code) || !is_merge_commit(summary.merge_commit_sha)) continue;
		if (deps_.store->find(merge_observation_key(project->second.code, summary.id, *summary.merge_commit_sha))) continue;
		try {
			const auto detail = deps_.pull_request(summary.id);
			if (stopping) return;
			if (!detail || detail->id != summary.id || detail->merge_commit_sha != summary.merge_commit_sha ||
				lower(detail->repository) != lower(summary.repository) || !observe(*detail)) {
				if (deps_.report) deps_.report("Revisor merge return could not confirm PR " + summary.id);
			}
		} catch (const std::exception&) {
			if (deps_.report) deps_.report("Revisor merge return could not process PR " + summary.id);
		}
	}
}

std::int64_t hook_retry_ms(std::int64_t attempts) {
	const auto exponent = std::min<std::int64_t>(attempts, 6);
	return std::min<std::int64_t>(60000LL << std::max<std::int64_t>(exponent, 0), 3600000);
}

ConfluxWorker::ConfluxWorker(ConfluxWorkerDeps deps) : deps_(std::move(deps)) {
	if (!deps_.now) deps_.now = system_now_ms;
}

void ConfluxWorker::poll_now() { next_check_ = 0; }

void ConfluxWorker::tick() {
	poll_merges();
	if (stopping_ || !deps_.hook) return;
	deliver();
}

void ConfluxWorker::check_binding(const IntegrationBinding& binding) {
	const auto key = "integration:" + binding.pr_id + ":" + binding.decision_id;
	const bool notify = deps_.hook.has_value() && !deps_.store->has_hook(key);
	const bool observe = deps_.observer != nullptr && !observed_.count(key);
	if (!notify && !observe) return;
	try {
		const auto detail = deps_.pull_request(binding.pr_id);
		if (stopping_ || !detail || detail->id != binding.pr_id) return;
		const auto payload = integration_event(binding, {detail->id, detail->status, detail->repository, detail->head_sha});
		if (!payload) return;
		if (notify) deps_.store->enqueue_hook(key, "/api/hooks/integration", *payload);
		if (observe && deps_.observer->observe(*detail)) observed_.insert(key);
	} catch (const std::exception&) {
		if (deps_.warn) deps_.warn("Revisor merge observation unavailable");
	}
}

void ConfluxWorker::poll_merges() {
	if (deps_.now() < next_check_) return;
	next_check_ = deps_.now() + kMergePollIntervalMs;
	for (const auto& binding : deps_.integrations) {
		if (stopping_) return;
		check_binding(binding);
	}
	if (stopping_ || !deps_.observer || !deps_.observer->can_discover()) return;
	try {
		deps_.observer->discover(stopping_);
	} catch (const std::exception&) {
		if (!stopping_ && deps_.warn) deps_.warn("Revisor merge list unavailable");
	}
}

void ConfluxWorker::deliver() {
	const auto& hook = *deps_.hook;
	for (const auto& item : deps_.store->pending_hooks(deps_.now())) {
		if (stopping_) break;
		bool delivered = false;
		std::string reason = "transport_error";
		try {
			lapilli::http::ClientRequest request;
			request.method = "POST";
			request.url = hook.base + item.path;
			request.redirect = lapilli::http::RedirectMode::error;
			request.timeout = std::chrono::milliseconds(kHookTimeoutMs);
			request.connect_timeout = std::chrono::milliseconds(kHookTimeoutMs);
			request.user_agent = "concordia";
			lapilli::http::set_header(request.headers, "content-type", "application/json; charset=utf-8");
			lapilli::http::set_header(request.headers, "authorization", "Bearer " + hook.token);
			request.body = item.payload;
			const auto response = deps_.fetch ? deps_.fetch(request) : lapilli::http::fetch(request);
			delivered = response.ok();
			if (!delivered) reason = "HTTP " + std::to_string(response.status);
		} catch (const std::exception&) {
			//届かなかった。元の知らせを残して間を置いて送り直す
		}
		if (!delivered && deps_.warn) deps_.warn("Conflux hook delivery failed; event retained");
		deps_.store->finish_hook(item.key, deps_.now(), delivered ? std::nullopt : std::optional<std::int64_t>(hook_retry_ms(item.attempts)), reason);
	}
}

} // namespace concordia::conflux
