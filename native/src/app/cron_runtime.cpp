// Domain: runtime-orchestration
#include "app/cron_runtime.hpp"

#include "admin/admin_settings.hpp"
#include "cron/schedule.hpp"
#include "cron/sources.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

namespace concordia::app {

using lapilli::json::Json;

namespace {

constexpr int kMaxTries = 3;	//材料集めをやり直す回数
constexpr std::int64_t kRetryAfterMs = 5 * 60'000;

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	cron::ensure_schema(db);
	return db;
}

} // namespace

CronRuntime::CronRuntime(CronRuntimeDeps deps)
	: deps_(std::move(deps)), store_(prepared(deps_.open_db()), cron::integer_columns()), instructions_(store_, deps_.now, deps_.random), checked_(deps_.now()) {
	if (!deps_.sources.last_summary) deps_.sources.last_summary = [this](const std::string& job) { return instructions_.last_done_summary(job); };
	if (!deps_.sources.mail_sweep) deps_.sources.mail_sweep = [this](const std::string& key) { return instructions_.mail_sweep(key, deps_.sweep_mail); };
	if (!deps_.sources.kaizen_facts) {
		deps_.sources.kaizen_facts = [this](const cron::KaizenDay& day) { return store_.read([&](org::Tx& tx) { return cron::kaizen_facts(tx, day); }); };
	}
}

http::InstructionRouteDeps CronRuntime::instruction_routes() {
	http::InstructionRouteDeps out;
	out.instructions = &instructions_;
	out.public_host = deps_.env ? lapilli::text::ascii_lower(lapilli::text::js_trim(deps_.env->get("CONCORDIA_INSTRUCTIONS_PUBLIC_HOST").value_or(""))) : std::string();
	out.token = [config = deps_.config]() -> std::optional<std::string> {
		return config ? config->snapshot().get(settings::SettingStore::Meta, "agent_instructions.intake_token") : std::nullopt;
	};
	out.token_for_agent = [config = deps_.config](const std::string& agent) -> std::optional<std::string> {
		return config ? config->snapshot().get(settings::SettingStore::Meta, "agent_instructions.intake_token." + agent) : std::nullopt;
	};
	out.require_bound = [config = deps_.config]() {
		if (!config) return false;
		const auto raw = config->snapshot().get(settings::SettingStore::Meta, "agent_instructions.require_bound_token");
		return raw && (*raw == "1" || *raw == "true");
	};
	out.log = deps_.log;
	return out;
}

lapilli::http::Handler CronRuntime::wrap(lapilli::http::Handler next) {
	if (!deps_.enabled) return next;
	return [routes = instruction_routes(), next = std::move(next)](lapilli::http::ServerRequest&& request, lapilli::http::Responder responder) {
		if (auto response = http::handle_instructions(routes, request)) responder.send(std::move(*response));
		else next(std::move(request), std::move(responder));
	};
}

void CronRuntime::start() {
	if (!deps_.enabled || tick_) return;
	using namespace std::chrono_literals;
	checked_ = deps_.now();
	tick_ = std::make_unique<shared::Periodic>("cron agents", 1min, [this] { tick(); }, deps_.log);
	tick_->start();
}
void CronRuntime::stop() {
	if (tick_) tick_->stop();
}

bool CronRuntime::workflow_on() const {
	return !deps_.config || !deps_.env || admin::AdminSettings(deps_.config->snapshot(), *deps_.env).workflow("daily").enabled;
}

void CronRuntime::tick() {
	if (!deps_.enabled) return;
	const auto now = deps_.now();
	if (!workflow_on()) {
		checked_ = now;	//切っていた間の予定は、入れ直しても出さない
		return;
	}
	//知らせが 1 つ届かなくても、ほかの段は進める
	std::vector<std::string> waiting;
	waiting.swap(notices_);
	for (const auto& text : waiting) post(text);
	collect(now);
	fire(now);
	redeliver();
	settle();
	instructions_.purge();
}

void CronRuntime::collect(std::int64_t now) {
	for (const auto& job : cron::jobs()) {
		if (const auto at = cron::last_fire(cron::parse_schedule(job.cron), checked_, now)) fires_.push_back({&job, *at, 0, now});
	}
	checked_ = now;
}

void CronRuntime::fire(std::int64_t now) {
	auto due = std::move(fires_);
	fires_.clear();
	for (auto& item : due) {
		const auto agent = deps_.config ? http::cron_job_agent(deps_.config->snapshot(), item.job->name) : std::nullopt;
		if (!agent) continue;	//宛先が無いジョブは動かない
		if (item.next > now) {
			fires_.push_back(item);
			continue;
		}
		const std::string name(item.job->name);
		try {
			const auto params = cron::build_params(*item.job, item.at, deps_.sources);
			if (!params) {
				deps_.log("cron " + name + ": another caller holds this firing");
				continue;
			}
			const auto made = instructions_.register_once({*agent, std::string(item.job->title), std::string(item.job->body), *params, name});
			deps_.log("cron " + name + ": instruction " + made.id + (made.created ? " registered for " : " already exists for ") + *agent);
		} catch (const std::exception& error) {
			++item.tries;
			deps_.log("cron " + name + ": could not prepare the instruction (" + std::to_string(item.tries) + "/" + std::to_string(kMaxTries) + "): " + error.what());
			if (item.tries >= kMaxTries) {
				post(cron::prepare_failure_post(item.job->title, name, item.tries));
				continue;
			}
			item.next = now + kRetryAfterMs * item.tries;
			fires_.push_back(item);
		}
	}
}

void CronRuntime::redeliver() {
	const auto limit = deps_.config ? http::cron_limit_minutes(deps_.config->snapshot()) : cron::kDefaultLimitMinutes;
	const auto done = instructions_.redeliver(limit);
	if (done.resent > 0) deps_.log("cron: resent " + std::to_string(done.resent) + " instruction(s)");
	for (const auto& closed : done.closed) deps_.log("cron: gave up on " + closed.row.at("id").get<std::string>() + " after " + std::to_string(closed.sends) + " sends");
}

std::string CronRuntime::report(const cron::Job* job, const Json& row) {
	const auto detail = row.at("result_detail").is_string() ? lapilli::json::try_parse(row.at("result_detail").get<std::string>()).value_or(Json(nullptr)) : Json(nullptr);
	if (detail.is_object() && detail.value("closed_by", Json()) == Json("concordia")) return cron::give_up_post(row, static_cast<int>(row.at("sends").get<std::int64_t>()));
	const auto status = row.at("status").get<std::string>();
	if (status == "done" && job && job->proposals) {
		cron::ProposalPorts ports;
		ports.propose = [&](const cron::ProposalPlan::Fix& fix) {
			if (!deps_.propose) throw std::runtime_error("launch proposals are off");
			proposals::Draft draft;
			draft.kind = "kaizen-fix";
			draft.source_key = fix.key;
			draft.project = fix.project;
			draft.title = fix.title;
			draft.body = fix.body;
			draft.origin_ref = row.at("id").get<std::string>();
			draft.issuer = row.at("agent").get<std::string>();
			deps_.propose(draft);
		};
		ports.card = [&](const std::string& key, const std::string& project, const std::string& summary) { open_card(key, project, summary); };
		return cron::apply_proposals(*job, row, deps_.sources.project_codes(), ports);
	}
	return cron::result_post(job ? job->kind : "報告", {row.at("title").get<std::string>(), row.at("agent").get<std::string>(), status, org::text_of(row, "result_summary").value_or(""), detail, row.at("id").get<std::string>()});
}

void CronRuntime::settle() {
	for (const auto& row : instructions_.unsettled()) {
		const auto id = row.at("id").get<std::string>();
		try {
			const auto text = report(cron::find_job(row.at("job").get<std::string>()), row);
			if (!deps_.post) deps_.log("cron: " + text);
			else if (!deps_.post(text)) return;	//管制に届かない。次の回でこの指令からやり直す (提案とカードは鍵が同じなので増えない)
			instructions_.settle(id);
		} catch (const std::exception& error) {
			deps_.log("cron: result of " + id + " was not applied: " + error.what());	//次の回でやり直す
		}
	}
}

bool CronRuntime::post(const std::string& text) {
	if (!deps_.post) {
		deps_.log("cron: " + text);
		return true;
	}
	if (deps_.post(text)) return true;
	if (notices_.size() < 50) notices_.push_back(text);
	return false;
}

void CronRuntime::open_card(const std::string& key, const std::string& project, const std::string& summary) {
	if (!deps_.cards) throw std::runtime_error("control cards are not available");
	if (deps_.cards->find_by_source("kaizen-proposal", key)) return;
	control_cards::CardSourceItem item;
	item.source_kind = "kaizen-proposal";
	item.source_key = key;
	item.summary = shared::clip_text(summary, 300);
	item.raised_at = deps_.now();
	item.project = project;
	deps_.cards->open(shared::random_uuid(), item, deps_.now());
}

} // namespace concordia::app
