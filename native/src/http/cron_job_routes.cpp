// Domain: http-interface
#include "http/cron_job_routes.hpp"

#include "cron/jobs.hpp"
#include "http/admin_guard.hpp"
#include "http/taskflow_routes.hpp"
#include "http/zod_check.hpp"

#include <algorithm>
#include <cmath>

namespace concordia::http {

using lapilli::http::ServerRequest;
using lapilli::http::ServerResponse;
using lapilli::json::Json;
using settings::SettingStore;

namespace {

constexpr const char* kLimitKey = "scheduler.cron_job_agent_fallback_minutes";
std::string agent_key(std::string_view job) { return "scheduler.cron_job_agent." + std::string(job); }

Json job_agent(const settings::ConfigReader& reader, std::string_view job) { return Json{{"agent", cron_job_agent(reader, job).value_or("")}, {"agent_supported", true}}; }

Json job_json(const settings::ConfigReader& reader, const cron::Job& job) {
	Json out{{"name", job.name}, {"cron", job.cron}, {"default_call_name", job.name}, {"call_name", job.name}};
	out.update(job_agent(reader, job.name));
	return out;
}

ServerResponse put_agent(const CronJobRouteDeps& deps, const ServerRequest& request, const std::string& name) {
	const auto* job = cron::find_job(name);
	if (!job) return error_response(404, "unknown cron job: " + name);
	const auto body = zod::read_body(request, 256 * 1024);
	if (!body.is_object() || !body.contains("agent")) return error_response(400, "body.agent (\"\", \"dots\", \"duet\", \"muse\", \"grok\", \"gemini\" or null) required");
	const auto choice = cron::parse_agent(body.at("agent"));
	if (!choice.error.empty()) return error_response(400, choice.error);
	deps.tables->transaction([&](settings::ConfigOps& ops) {
		if (choice.agent) ops.set(SettingStore::Meta, agent_key(name), *choice.agent);
		else ops.remove(SettingStore::Meta, agent_key(name));
	});
	Json out{{"name", name}};
	out.update(job_agent(deps.tables->snapshot(), name));
	return json_response(200, Json{{"job", out}});
}

ServerResponse put_limit(const CronJobRouteDeps& deps, const ServerRequest& request) {
	const auto body = zod::read_body(request, 256 * 1024);
	if (!body.is_object() || !body.contains("minutes") || !body.at("minutes").is_number()) return error_response(400, "body.minutes (integer) required");
	const auto minutes = lapilli::json::js_number_value(body.at("minutes"));
	if (std::floor(minutes) != minutes || minutes < 1 || minutes > static_cast<double>(cron::kMaxLimitMinutes)) return error_response(400, "fallback_minutes must be an integer between 1 and 10080");
	deps.tables->transaction([&](settings::ConfigOps& ops) { ops.set(SettingStore::Meta, kLimitKey, std::to_string(static_cast<std::int64_t>(minutes))); });
	return json_response(200, Json{{"minutes", cron_limit_minutes(deps.tables->snapshot())}});
}

} // namespace

std::optional<std::string> cron_job_agent(const settings::ConfigReader& reader, std::string_view job) {
	const auto stored = reader.get(SettingStore::Meta, agent_key(job));
	return stored ? cron::parse_agent(*stored).agent : std::nullopt;
}

std::int64_t cron_limit_minutes(const settings::ConfigReader& reader) {
	const auto stored = reader.get(SettingStore::Meta, kLimitKey);
	const auto number = stored ? js_number(*stored) : std::nullopt;
	if (!number || !std::isfinite(*number) || *number <= 0) return cron::kDefaultLimitMinutes;
	return static_cast<std::int64_t>(std::clamp(std::floor(*number), 1.0, static_cast<double>(cron::kMaxLimitMinutes)));
}

std::optional<ServerResponse> handle_cron_jobs(const CronJobRouteDeps& deps, const ServerRequest& request, const RequestContext& context) {
	const auto jobs = path_below(request.path, "/v1/admin/cron-jobs");
	const bool limit = request.path == "/v1/admin/cron-jobs-agent-fallback";
	if ((!jobs && !limit) || !deps.tables) return std::nullopt;
	if (auto rejected = admin_rejection(request, context)) return rejected;
	const bool read = is_read(request);
	const bool put = request.method == "PUT";
	if (put && !deps.enabled) return error_response(503, "cron_agents_disabled");
	if (limit) {
		if (read) return json_response(200, Json{{"minutes", cron_limit_minutes(deps.tables->snapshot())}});
		return put ? put_limit(deps, request) : error_response(404, "not_found");
	}
	const auto parts = path_segments(*jobs);
	if (read && parts.empty()) {
		const auto stored = deps.tables->snapshot();
		Json out = Json::array();
		for (const auto& job : cron::jobs()) out.push_back(job_json(stored, job));
		return json_response(200, Json{{"jobs", out}});
	}
	if (put && parts.size() == 2 && parts[1] == "agent") return put_agent(deps, request, parts[0]);
	if (put && parts.size() == 1) return error_response(404, "unknown cron job: " + parts[0]);
	return error_response(404, "not_found");
}

} // namespace concordia::http
