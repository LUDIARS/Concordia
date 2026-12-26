// Domain: governance
// gh による PR の取り込みと状態の同期 (TS 版 full-sync.ts・reconcile.ts の写し)。説明は sync.hpp。
#include "pr/sync.hpp"

#include "pr/normalize.hpp"
#include "taskflow/collation.hpp"

#include <lapilli/js_math.hpp>
#include <lapilli/text.hpp>

#include <algorithm>
#include <cmath>

namespace concordia::pr {

using lapilli::json::Json;

namespace {

constexpr std::chrono::milliseconds kSearchTimeout{30000};
constexpr std::size_t kSearchMaxBuffer = 16u << 20;
constexpr std::chrono::milliseconds kListTimeout{15000};
constexpr std::size_t kListMaxBuffer = 8u << 20;
constexpr const char* kGhFields =
	"number,title,url,state,headRefName,headRefOid,baseRefName,additions,deletions,changedFiles,reviewDecision,statusCheckRollup,"
	"mergedAt,closedAt,isDraft,isCrossRepository";

bool read_flag(const EnvReader& env, const char* name) {
	const auto value = env(name);
	if (!value || *value == "0") return false;
	if (*value == "1") return true;
	throw PrSyncConfigError(std::string(name) + " must be 1 or 0");
}

//TS 版の Number(env ?? fallback) || fallback。数として読めない値は C++ 版では起動しない
double read_number(const EnvReader& env, const char* name, double fallback) {
	const auto value = env(name);
	if (!value) return fallback;
	const double n = lapilli::js_math::js_to_number(*value);
	if (std::isnan(n)) throw PrSyncConfigError(std::string(name) + " must be a number");
	return n == 0 ? fallback : n;
}

std::optional<std::string> text_field(const Json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end() || !found->is_string()) return std::nullopt;
	return found->get<std::string>();
}

std::optional<std::int64_t> int_field(const Json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end()) return std::nullopt;
	if (found->is_number_integer()) return found->get<std::int64_t>();
	if (found->is_number_float()) {
		const double v = found->get<double>();
		if (lapilli::js_math::js_is_safe_integer(v)) return static_cast<std::int64_t>(v);
	}
	return std::nullopt;
}

//JS の真偽 (if (x))
bool truthy(const Json& value) {
	if (value.is_null()) return false;
	if (value.is_boolean()) return value.get<bool>();
	if (value.is_number()) {
		const double v = value.get<double>();
		return v != 0 && !std::isnan(v);
	}
	if (value.is_string()) return !value.get<std::string>().empty();
	return true;
}

std::string upper(std::optional<std::string> text) { return lapilli::text::ascii_upper(text.value_or("")); }

//TS 版 isoToSec (読めなければ null)
std::optional<std::int64_t> iso_to_sec(const std::optional<std::string>& text) {
	if (!text || text->empty()) return std::nullopt;
	const auto ms = taskflow::js_date_parse(*text);
	if (!ms) return std::nullopt;
	return static_cast<std::int64_t>(std::floor(static_cast<double>(*ms) / 1000.0));
}

std::string map_state(const Json& gh) {
	const auto state = upper(text_field(gh, "state"));
	if (state == "MERGED") return "merged";
	if (state == "CLOSED") return "closed";
	const auto draft = gh.find("isDraft");
	if (draft != gh.end() && truthy(*draft)) return "draft";
	return "open";
}

std::string map_ci(const Json& gh) {
	const auto checks = gh.find("statusCheckRollup");
	if (checks == gh.end() || !checks->is_array() || checks->empty()) return "unknown";
	bool pending = false;
	for (const auto& check : *checks) {
		const Json empty = Json::object();
		const Json& c = check.is_object() ? check : empty;
		const auto conclusion = upper(text_field(c, "conclusion"));
		const auto status = upper(text_field(c, "status"));
		const auto state = upper(text_field(c, "state"));
		if (conclusion == "FAILURE" || conclusion == "TIMED_OUT" || conclusion == "CANCELLED" || state == "FAILURE" || state == "ERROR") {
			return "failure";
		}
		if (status != "COMPLETED" && state != "SUCCESS" && conclusion.empty()) pending = true;
	}
	return pending ? "pending" : "success";
}

std::optional<std::string> map_review(const Json& gh) {
	const auto decision = upper(text_field(gh, "reviewDecision"));
	if (decision == "APPROVED") return std::string("approved");
	if (decision == "CHANGES_REQUESTED") return std::string("changes_requested");
	if (decision == "REVIEW_REQUIRED") return std::string("needs_review");
	return std::nullopt;	//分からなければ今の値を上書きしない
}

//`gh.x ?? null` (文字列でなければ null)
std::optional<std::optional<std::string>> text_or_null(const Json& gh, const char* key) {
	return std::optional<std::string>(text_field(gh, key));
}

std::optional<std::optional<std::int64_t>> int_or_null(const Json& gh, const char* key) {
	return std::optional<std::int64_t>(int_field(gh, key));
}

} // namespace

FullSyncConfig read_full_sync_config(const EnvReader& env) {
	FullSyncConfig config;
	config.enabled = read_flag(env, "CONCORDIA_PR_FULL_SYNC_ENABLED");
	if (const auto owner = env("CONCORDIA_PR_SYNC_OWNER")) config.owner = lapilli::text::js_trim(*owner);
	config.minutes = std::max(2.0, read_number(env, "CONCORDIA_PR_FULL_SYNC_MIN", 15));
	if (!std::isfinite(config.minutes)) throw PrSyncConfigError("CONCORDIA_PR_FULL_SYNC_MIN must be a finite number");
	config.limit = lapilli::js_math::js_max(1.0, lapilli::js_math::js_min(1000.0, read_number(env, "CONCORDIA_PR_FULL_SYNC_LIMIT", 300)));
	return config;
}

ReconcileConfig read_reconcile_config(const EnvReader& env) {
	ReconcileConfig config;
	config.enabled = read_flag(env, "CONCORDIA_PR_RECONCILE_ENABLED");
	config.minutes = std::max(2.0, read_number(env, "CONCORDIA_PR_RECONCILE_MIN", 10));
	if (!std::isfinite(config.minutes)) throw PrSyncConfigError("CONCORDIA_PR_RECONCILE_MIN must be a finite number");
	return config;
}

std::vector<SearchedPr> parse_search_prs(std::string_view stdout_text) {
	std::vector<SearchedPr> out;
	const auto parsed = lapilli::json::try_parse(stdout_text);
	if (!parsed || !parsed->is_array()) return out;
	for (const auto& raw : *parsed) {
		if (!raw.is_object()) continue;
		const auto repository = raw.find("repository");
		if (repository == raw.end() || !repository->is_object()) continue;
		//nameWithOwner ?? name (null と無いは次へ)
		std::optional<std::string> origin;
		const auto with_owner = repository->find("nameWithOwner");
		const Json* chosen = nullptr;
		if (with_owner != repository->end() && !with_owner->is_null()) chosen = &*with_owner;
		else if (const auto name = repository->find("name"); name != repository->end() && !name->is_null()) chosen = &*name;
		if (chosen && chosen->is_string()) origin = chosen->get<std::string>();
		const auto number = raw.find("number");
		if (!origin || origin->empty() || !is_owner_repo(*origin) || number == raw.end() || !number->is_number()) continue;
		SearchedPr pr;
		pr.repo_origin = *origin;
		pr.number = number->get<double>();
		pr.title = text_field(raw, "title").value_or("");
		pr.url = text_field(raw, "url");
		const auto draft = raw.find("isDraft");
		pr.is_draft = draft != raw.end() && draft->is_boolean() && draft->get<bool>();
		out.push_back(std::move(pr));
	}
	return out;
}

Json searched_json(const SearchedPr& pr) {
	Json out = Json::object();
	out["repo_origin"] = pr.repo_origin;
	if (lapilli::js_math::js_is_safe_integer(pr.number)) out["number"] = static_cast<std::int64_t>(pr.number);
	else out["number"] = pr.number;
	out["title"] = pr.title;
	out["url"] = pr.url ? Json(*pr.url) : Json(nullptr);
	out["isDraft"] = pr.is_draft;
	return out;
}

std::vector<std::string> full_sync_args(const FullSyncConfig& config) {
	return {"search", "prs", "--owner", config.owner, "--state", "open", "--limit", lapilli::json::number_to_js_string(config.limit),
		"--json", "number,title,url,repository,isDraft"};
}

FullSyncResult run_full_sync(PrRecordsRepository& repo, const GhRun& run, const FullSyncConfig& config, const Warn& warn,
	const std::function<void()>& changed) {
	if (!config.enabled || config.owner.empty()) return {};
	std::string out;
	try {
		out = run(full_sync_args(config), kSearchTimeout, kSearchMaxBuffer);
	} catch (const std::exception& error) {
		if (warn) warn("pr full-sync: gh search prs failed for owner=" + config.owner + ": " + error.what());
		return {};
	}
	const auto prs = parse_search_prs(out);
	FullSyncResult result;
	result.found = static_cast<std::int64_t>(prs.size());
	for (const auto& pr : prs) {
		//GitHub の PR の番号は整数。整数でない値は入れない (C++ 版の追加)
		if (!lapilli::js_math::js_is_safe_integer(pr.number)) continue;
		const auto number = static_cast<std::int64_t>(pr.number);
		if (repo.find_by_key(pr.repo_origin, number)) continue;
		UpsertInput input;
		input.repo_origin = pr.repo_origin;
		input.number = number;
		input.title = pr.title;
		input.url = pr.url ? pr.url : pr_url_for(pr.repo_origin, number);
		repo.upsert_from_stat(input);
		++result.inserted;
	}
	if (result.inserted > 0 && changed) changed();
	return result;
}

std::vector<std::string> reconcile_args(const std::string& origin) {
	return {"pr", "list", "--repo", origin, "--state", "all", "--limit", "100", "--json", kGhFields};
}

FetchPrsForOrigin gh_fetch_prs(GhRun run) {
	return [run = std::move(run)](const std::string& origin) {
		const auto out = run(reconcile_args(origin), kListTimeout, kListMaxBuffer);
		auto parsed = lapilli::json::parse(out);
		return parsed.is_array() ? parsed : Json::array();
	};
}

ReconcileResult run_reconcile(PrRecordsRepository& repo, const FetchPrsForOrigin& fetch, const ReconcileConfig& config, const Warn& warn,
	const std::function<void()>& changed, const std::function<void(const DevelopMerge&)>& on_develop_merge) {
	ReconcileResult result;
	if (!config.enabled) return result;
	std::vector<std::string> origins;
	for (const auto& origin : repo.distinct_active_origins()) {
		if (is_owner_repo(origin) && std::find(origins.begin(), origins.end(), origin) == origins.end()) origins.push_back(origin);
	}
	for (const auto& origin : origins) {
		Json list;
		try {
			list = fetch(origin);
		} catch (const std::exception& error) {
			if (warn) warn("pr reconcile: gh pr list failed for " + origin + ": " + error.what());
			continue;
		}
		if (!list.is_array()) continue;
		for (const auto& gh : list) {
			if (!gh.is_object()) continue;
			const auto number = int_field(gh, "number");
			if (!number) continue;
			++result.scanned;
			const auto title = text_field(gh, "title");
			const auto url = text_field(gh, "url");
			auto existing = repo.find_by_key(origin, *number);
			if (!existing) {
				UpsertInput input;
				input.repo_origin = origin;
				input.number = *number;
				input.title = title.value_or("");
				input.url = url ? url : pr_url_for(origin, *number);
				input.head_branch = text_field(gh, "headRefName");
				input.base_branch = text_field(gh, "baseRefName");
				repo.upsert_from_stat(input);
				existing = repo.find_by_key(origin, *number);
			}
			ReconcileInput update;
			update.repo_origin = origin;
			update.number = *number;
			update.title = title;
			//url は無ければ触らず、null なら NULL にする (TS 版の gh.url をそのまま渡すのと同じ)
			if (const auto found = gh.find("url"); found != gh.end()) {
				update.url = found->is_string() ? std::optional<std::string>(found->get<std::string>()) : std::optional<std::string>();
			}
			update.head_branch = text_or_null(gh, "headRefName");
			update.head_sha = text_or_null(gh, "headRefOid");
			update.base_branch = text_or_null(gh, "baseRefName");
			update.state = map_state(gh);
			update.ci_status = map_ci(gh);
			update.review_state = map_review(gh);
			update.additions = int_or_null(gh, "additions");
			update.deletions = int_or_null(gh, "deletions");
			update.changed_files = int_or_null(gh, "changedFiles");
			update.merged_at = std::optional<std::int64_t>(iso_to_sec(text_field(gh, "mergedAt")));
			update.closed_at = std::optional<std::int64_t>(iso_to_sec(text_field(gh, "closedAt")));
			if (repo.reconcile(update)) ++result.updated;
			//develop に入った変更は確認待ちに積む。受け手が冪等なので毎回渡す (再起動を跨いでも取りこぼさない)
			if (update.state == "merged" && text_field(gh, "baseRefName") == std::optional<std::string>("develop") && on_develop_merge) {
				DevelopMerge merge;
				merge.repo_origin = origin;
				merge.number = *number;
				merge.title = title ? *title : (existing ? existing->title : std::string());
				merge.url = url ? url : (existing && existing->url ? existing->url : pr_url_for(origin, *number));
				try {
					on_develop_merge(merge);
				} catch (const std::exception& error) {
					if (warn) warn(std::string("develop merge intake failed: ") + error.what());
				}
			}
		}
	}
	if (result.updated > 0 && changed) changed();
	return result;
}

} // namespace concordia::pr
