// Domain: nexus-intake
#include "nexus/usage_view.hpp"

#include "shared/iso_time.hpp"
#include "taskflow/collation.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace concordia::nexus {

using lapilli::json::Json;

namespace {

constexpr std::int64_t kReportFreshMs = 2LL * 60 * 60 * 1000;	//Nexus は使った分が無くても 1 時間に 1 度は送る約束。1 回の抜けまで許す
constexpr double kMicroUsd = 1'000'000;

struct Site {
	std::string site_id;
	std::optional<std::string> name;
	std::optional<std::int64_t> last_report_ms;
	std::optional<UsageSum> sum;
	const char* state = "unreported";
};

//数。割り切れる値は整数の形で出す
Json usd(const std::optional<std::int64_t>& micro) {
	if (!micro) return nullptr;
	if (*micro % 1'000'000 == 0) return *micro / 1'000'000;
	return static_cast<double>(*micro) / kMicroUsd;
}

//どの仕事も使用量が分からなければ、トークン数は 0 ではなく null
Json sum_json(const UsageSum& sum) {
	const bool known = sum.runs == 0 || sum.unknown_runs < sum.runs;
	const auto tokens = [&](const std::optional<std::int64_t>& value) { return known && value ? Json(*value) : Json(nullptr); };
	return Json{{"runs", sum.runs}, {"unknownRuns", sum.unknown_runs}, {"inputTokens", tokens(sum.input_tokens)}, {"outputTokens", tokens(sum.output_tokens)},
		{"cacheReadTokens", tokens(sum.cache_read_tokens)}, {"cacheCreationTokens", tokens(sum.cache_creation_tokens)}, {"costUsd", usd(sum.cost_micro_usd)}};
}

bool visible(const UsageViewDeps& deps, const hub::Viewer& viewer, const std::string& site_id) { return hub::can_see(viewer, owner_for(deps.owners, site_id)); }

std::vector<UsageRow> visible_rows(const UsageViewDeps& deps, const hub::Viewer& viewer, std::int64_t from_ms, std::int64_t until_ms) {
	auto rows = deps.store->rows(from_ms, until_ms);
	std::erase_if(rows, [&](const UsageRow& row) { return !visible(deps, viewer, row.site_id); });
	return rows;
}

//見せてよい有効な拠点と、行のある拠点 (拠点 ID の順)
std::vector<Site> sites_of(const UsageViewDeps& deps, const hub::Viewer& viewer, const std::vector<UsageRow>& rows, std::int64_t now) {
	std::map<std::string, Site> sites;
	if (deps.sites) {
		for (const auto& site : deps.sites()) {
			if (visible(deps, viewer, site.site_id)) sites[site.site_id].name = site.name;
		}
	}
	for (const auto& row : rows) {
		auto& sum = sites[row.site_id].sum;
		if (!sum) sum = UsageSum{};
		*sum += row.sum;
	}
	const auto reports = deps.store->last_reports();
	std::vector<Site> out;
	for (auto& [id, site] : sites) {
		site.site_id = id;
		if (const auto it = reports.find(id); it != reports.end()) site.last_report_ms = it->second;
		if (site.last_report_ms) site.state = now - *site.last_report_ms <= kReportFreshMs ? "reported" : "stale";
		else if (site.sum) site.state = "tasks_only";
		out.push_back(std::move(site));
	}
	return out;
}

//拠点の合計。報告が続いているのに行が無ければ 0、そうでなければ不明
Json site_total(const Site& site) {
	if (site.sum) return sum_json(*site.sum);
	return std::string_view(site.state) == "reported" ? sum_json({}) : Json(nullptr);
}

bool any_reported(const std::vector<Site>& sites) {
	return std::any_of(sites.begin(), sites.end(), [](const Site& site) { return std::string_view(site.state) == "reported"; });
}

Json org_report(const UsageViewDeps& deps, const hub::Viewer& viewer, std::int64_t from_day, std::int64_t to_day, std::int64_t now, std::string label) {
	const auto rows = visible_rows(deps, viewer, jst_day_start_ms(from_day), now + 1000);
	std::optional<std::int64_t> total;	//分かる行が 1 つも無ければ不明
	Json subsidiaries = Json::array();
	for (const auto& site : sites_of(deps, viewer, rows, now)) {
		const auto sum = site_total(site);
		const Json tokens = sum.is_null() || sum.at("inputTokens").is_null() ? Json(nullptr) : Json(site.sum.value_or(UsageSum{}).tokens());
		if (!tokens.is_null()) total = total.value_or(0) + tokens.get<std::int64_t>();
		subsidiaries.push_back(Json{{"id", site.site_id}, {"name", site.name.value_or(site.site_id)}, {"tokens", tokens}, {"source", "nexus"}, {"state", site.state}});
	}
	const auto self = viewer.is_admin ? deps.store->self_usage(from_day, to_day) : std::nullopt;
	if (self) total = total.value_or(0) + self->tokens();
	return Json{{"headOffice", Json{{"id", nullptr}, {"name", "本社"}, {"tokens", self ? Json(self->tokens()) : Json(nullptr)}, {"source", "cc_ai"}}},
		{"subsidiaries", std::move(subsidiaries)}, {"totalTokens", total ? Json(*total) : Json(nullptr)}, {"label", std::move(label)}};
}

struct Bucket {
	std::set<std::pair<std::string, std::string>> sessions;
	std::int64_t spent = 0;
};
using Buckets = std::map<std::int64_t, Bucket>;

Json points_json(const Buckets& buckets) {
	Json out = Json::array();
	for (const auto& [ts, bucket] : buckets) {
		//コンテキストの占有は集めていない。画面の欄を保つために 0 を入れる
		out.push_back(Json{{"ts", ts}, {"sessions", bucket.sessions.size()}, {"contextTokens", 0}, {"spentTokens", bucket.spent}});
	}
	return out;
}

} // namespace

Json usage_summary_json(const UsageViewDeps& deps, const hub::Viewer& viewer, const UsageQuery& query) {
	const auto now = deps.now_ms();
	const auto rows = visible_rows(deps, viewer, jst_day_start_ms(query.from_day), jst_day_start_ms(query.to_day + 1));
	UsageSum total;
	std::map<std::int64_t, UsageSum> periods;
	std::map<std::pair<bool, std::string>, UsageSum> projects;	//プロジェクトの無い仕事は最後
	std::map<std::string, UsageSum> contracts;
	std::map<std::string, UsageSum> providers;
	for (const auto& row : rows) {
		total += row.sum;
		periods[query.weekly ? jst_week_start(row.day) : row.day] += row.sum;
		projects[{!row.project_key, row.project_key.value_or("")}] += row.sum;
		contracts[row.contract] += row.sum;
		providers[row.provider] += row.sum;
	}
	const auto with = [](const char* key, Json value, const UsageSum& sum) {
		Json out{{key, std::move(value)}};
		out.update(sum_json(sum));
		return out;
	};
	const auto found = sites_of(deps, viewer, rows, now);
	Json sites = Json::array();
	for (const auto& site : found) {
		sites.push_back(Json{{"site_id", site.site_id}, {"name", org::or_null(site.name)}, {"state", site.state},
			{"lastReportedAt", site.last_report_ms ? Json(shared::format_iso_ms(*site.last_report_ms)) : Json(nullptr)}, {"total", site_total(site)}});
	}
	Json by_period = Json::array(), by_project = Json::array(), by_contract = Json::array(), by_provider = Json::array();
	for (const auto& [day, sum] : periods) by_period.push_back(with("from", jst_date(day), sum));
	for (const auto& [key, sum] : projects) by_project.push_back(with("projectKey", key.first ? Json(nullptr) : Json(key.second), sum));
	for (const auto& [key, sum] : contracts) by_contract.push_back(with("contract", key, sum));
	for (const auto& [key, sum] : providers) by_provider.push_back(with("provider", key, sum));
	const auto self = viewer.is_admin ? deps.store->self_usage(query.from_day, query.to_day) : std::nullopt;
	return Json{{"schemaVersion", 1}, {"from", jst_date(query.from_day)}, {"to", jst_date(query.to_day)}, {"unit", query.weekly ? "week" : "day"}, {"timeZone", "Asia/Tokyo"},
		{"total", total.runs > 0 || any_reported(found) ? sum_json(total) : Json(nullptr)}, {"sites", std::move(sites)}, {"periods", std::move(by_period)}, {"projects", std::move(by_project)}, {"contracts", std::move(by_contract)},
		{"providers", std::move(by_provider)}, {"ccAi", self ? sum_json(*self) : Json(nullptr)}};
}

Json cost_overview_json(const UsageViewDeps& deps, const hub::Viewer& viewer) {
	const auto now = deps.now_ms();
	const auto today = jst_day(now);
	const auto week = today - 6;	//今日を含む 7 日
	Json channels = Json::array();
	auto running = deps.store->running(now - kStaleAfterMs);
	std::stable_sort(running.begin(), running.end(), [](const UsagePoint& a, const UsagePoint& b) { return a.tokens > b.tokens; });
	for (const auto& run : running) {
		if (!visible(deps, viewer, run.site_id)) continue;
		channels.push_back(Json{{"sessionId", run.run_id}, {"channelId", nullptr}, {"provider", run.provider}, {"contextTokens", nullptr}, {"costTokens", run.tokens}});
	}
	return Json{{"windows", Json{{"daily", org_report(deps, viewer, today, today, now, jst_date(today))},
								{"weekly", org_report(deps, viewer, week, today, now, jst_date(week) + "〜" + jst_date(today))}}},
		{"channels", std::move(channels)}};
}

Json cost_timeseries_json(const UsageViewDeps& deps, const hub::Viewer& viewer, std::int64_t since_sec, std::int64_t bucket_sec) {
	//ミリ秒に直して溢れない所で止める (どちらも画面の問い合わせの値)
	since_sec = std::min<std::int64_t>(since_sec, 9'000'000'000'000);
	const auto later = [](const std::string& a, const std::string& b) { return taskflow::locale_compare(a, b) < 0; };
	Buckets all;
	std::map<std::string, Buckets, decltype(later)> providers(later);
	for (const auto& point : deps.store->points(since_sec * 1000)) {
		if (!visible(deps, viewer, point.site_id)) continue;
		const auto ts = point.used_at / 1000 / bucket_sec * bucket_sec;
		for (auto* bucket : {&all[ts], &providers[point.provider][ts]}) {
			bucket->sessions.emplace(point.site_id, point.run_id);
			bucket->spent += point.tokens;
		}
	}
	Json by_provider = Json::object();
	Json provider_points = Json::array();
	for (const auto& [provider, buckets] : providers) {
		auto points = points_json(buckets);
		for (auto point : points) {
			point["provider"] = provider;
			provider_points.push_back(std::move(point));
		}
		by_provider[provider] = std::move(points);
	}
	return Json{{"bucketSec", bucket_sec}, {"points", points_json(all)}, {"providers", std::move(by_provider)}, {"providerPoints", std::move(provider_points)}};
}

} // namespace concordia::nexus
