// Domain: runtime-orchestration
#include "app/auto_loop_runtime.hpp"

#include "auto_loop/brief.hpp"

#include <stdexcept>

namespace concordia::app {

namespace {

constexpr std::chrono::milliseconds kTickEvery{20'000};
constexpr std::chrono::milliseconds kReportEvery{30'000};
constexpr const char* kLimitKey = "auto_loop.max_concurrency";
constexpr const char* kReportChannelKey = "houkoku_channel_id";

std::unique_ptr<auto_loop::Store> open_store(const AutoLoopRuntimeDeps& deps) {
	auto db = deps.open_db();
	auto_loop::ensure_schema(db);
	return std::make_unique<auto_loop::Store>(std::move(db), deps.clock);
}

} // namespace

AutoLoopRuntime::AutoLoopRuntime(AutoLoopRuntimeDeps deps)
	: deps_(std::move(deps)), store_(open_store(deps_)),
	  source_(deps_.actio_request, deps_.actio_bindings, deps_.projects, [this] { return store_->claimed(); }, deps_.log) {
	auto_loop::StatusPorts status;
	status.projects = [projects = deps_.projects] {
		std::vector<auto_loop::ProjectName> out;
		for (const auto& row : projects->list()) out.push_back({row.code, row.project});
		return out;
	};
	status.list_tasks = [this] { return source_.list_all(); };
	status.list_categories = [this] { return source_.categories(); };
	status.configured_limit = [this] { return configured_limit(); };
	status.effective = [this] { return effective(); };
	status.post = [this](std::function<void()> job) { return lane_.post(std::move(job)); };
	status.now = deps_.clock.now_ms;
	status.log = deps_.log;
	status_ = std::make_unique<auto_loop::Status>(*store_, std::move(status));
	if (!deps_.enabled) return;
	if (!deps_.ledger || !deps_.cards) throw std::runtime_error("the auto loop needs the federation task ledger and the control cards");
	loop_ = std::make_unique<auto_loop::Loop>(*store_, ports());
	tick_ = std::make_unique<shared::Periodic>("auto loop", kTickEvery, [this] { run_once(); }, deps_.log, true);
	if (!deps_.discord || !deps_.config) return;
	auto_loop::Reporter::Deps reporter;
	reporter.rest = deps_.discord;
	reporter.channel_id = [config = deps_.config] { return config->snapshot().get(settings::SettingStore::Discord, kReportChannelKey); };
	reporter.log = deps_.log;
	reporter_ = std::make_unique<auto_loop::Reporter>(*store_, std::move(reporter));
	reports_ = std::make_unique<shared::Periodic>("auto loop reports", kReportEvery, [this] { reporter_->deliver(); }, deps_.log, true);
}

auto_loop::Ports AutoLoopRuntime::ports() {
	auto_loop::Ports out;
	out.linked_projects = [this] { return source_.linked_projects(); };
	out.list = [this](const std::string& project) { return source_.list(project); };
	out.read = [this](const std::string& project, const std::string& reference) { return source_.read(project, reference); };
	out.inspect = [ai = deps_.ai](const std::string& title, const std::string& body) { return auto_loop::inspect(ai, title, body); };
	out.taker = [ledger = deps_.ledger](const std::string& project) { return auto_loop::taker(ledger->runners(), project); };
	out.submit = [this](const auto_loop::TaskDetail& task, const std::string& provider, const std::optional<federation::TaskApproval>& approval) { return submit(task, provider, approval); };
	out.run_state = [ledger = deps_.ledger](const std::string& task_id) -> std::optional<auto_loop::RunState> {
		const auto task = ledger->get(task_id);
		return task ? std::optional(auto_loop::run_state(*task, ledger->runners())) : std::nullopt;
	};
	out.withdraw = [ledger = deps_.ledger](const std::string& task_id) { return ledger->withdraw(task_id); };
	out.configured_limit = [this] { return configured_limit(); };
	out.cards = deps_.cards;
	out.card_link = deps_.card_link;
	out.card_owner = deps_.card_owner;
	out.log = deps_.log;
	return out;
}

std::string AutoLoopRuntime::submit(const auto_loop::TaskDetail& task, const std::string& provider, const std::optional<federation::TaskApproval>& approval) const {
	const auto project = deps_.projects->find_by_code(task.project);
	if (!project) throw std::runtime_error("project " + task.project + " is not registered");
	federation::SubmitTaskInput input;
	input.project = project->code;
	input.provider = provider;
	input.brief = auto_loop::brief({project->code, project->project, project->repo_origin, task.reference, task.title, task.body, approval});
	input.approval = approval;
	return deps_.ledger->submit(input).task_id;
}

int AutoLoopRuntime::configured_limit() const {
	return auto_loop::configured_limit(deps_.config ? deps_.config->snapshot().get(settings::SettingStore::Meta, kLimitKey) : std::nullopt);
}

auto_loop::EffectiveState AutoLoopRuntime::effective() const {
	return auto_loop::effective_state({deps_.enabled, running_.load(), deps_.ledger && auto_loop::any_taker(deps_.ledger->runners())});
}

http::AutoLoopRouteDeps AutoLoopRuntime::routes() {
	http::AutoLoopRouteDeps out;
	out.enabled = deps_.enabled;
	out.store = store_.get();
	out.status = status_.get();
	out.loop = loop_.get();
	out.projects = deps_.projects;
	out.cards = deps_.cards;
	out.answered = [this] {
		if (tick_) tick_->trigger();
	};
	return out;
}

notify::SlashCommand AutoLoopRuntime::command(std::function<bool(const std::string& user_id)> allowed) {
	auto_loop::CommandDeps out;
	out.store = store_.get();
	out.projects = deps_.projects;
	out.list_categories = [this] { return source_.categories(); };
	out.effective = [this] { return effective().running; };
	out.allowed = std::move(allowed);
	return auto_loop::command(std::move(out));
}

std::string AutoLoopRuntime::describe() const {
	const auto unavailable = deps_.ai ? deps_.ai->unavailable() : std::optional<std::string>("disabled");
	return std::string("auto loop on (projects and categories stay off until someone turns them on; work goes to the federation task ledger") +
		   (unavailable ? "; AI calls are off, so every task waits for a judgment card)" : ")");
}

void AutoLoopRuntime::run_once() {
	if (loop_) loop_->tick([this] { return !halted_.load(); });
}

void AutoLoopRuntime::start() {
	if (!tick_) return;
	running_ = true;
	tick_->start();
	if (reports_) reports_->start();
}

void AutoLoopRuntime::stop() {
	halt();
	running_ = false;
	if (tick_) tick_->stop();
	if (reports_) reports_->stop();
	lane_.stop();
}

} // namespace concordia::app
