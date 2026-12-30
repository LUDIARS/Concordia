// Domain: runtime-orchestration
#include "app/knowledge_runtime.hpp"

#include "knowledge/review_page.hpp"
#include "shared/iso_time.hpp"
#include "shared/redact.hpp"
#include "shared/text.hpp"
#include "slack/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <thread>

namespace concordia::app {

using lapilli::json::Json;
using namespace std::chrono_literals;

namespace {

constexpr const char* kTaskKind = "knowledge-article";
constexpr const char* kTaskProject = "Cc";	//記事のタスクを置くプロジェクト
constexpr std::string_view kReference = "actio:";
constexpr long long kBriefMax = 8000;

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	knowledge::ensure_schema(db);
	knowledge_search::ensure_schema(db);
	return db;
}

std::vector<std::string> all_integers() {
	auto out = knowledge::integer_columns();
	const auto& more = knowledge_search::integer_columns();
	out.insert(out.end(), more.begin(), more.end());
	return out;
}

std::int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string text_at(const Json& value, const char* key) { return value.is_object() ? org::text_of(value, key).value_or("") : ""; }

//記事のタスクを読み書きする相手 (Actio の紐付け)
actio::Binding task_binding(const actio::Runtime& actio, const projects::ProjectCodesRepository* projects) {
	const auto project = projects ? projects->find_by_code(kTaskProject) : std::nullopt;
	if (!project || project->repo_path.empty()) throw std::runtime_error("the project Cc is not registered, so article tasks cannot be created");
	const auto scope = actio::BindingScope::repo_path(project->repo_path);
	std::vector<actio::Binding> matches;
	for (const auto& binding : actio.binding_reader()(scope)) {
		if (actio::matches_scope(binding.project, binding.repo_path, scope) && !binding.subsidiary_id) matches.push_back(binding);
	}
	if (matches.size() != 1) throw std::runtime_error("Actio task project binding missing or ambiguous");
	return matches.front();
}

} // namespace

KnowledgeRuntime::KnowledgeRuntime(KnowledgeRuntimeDeps deps)
	: deps_(std::move(deps)), store_(prepared(deps_.open_db()), all_integers()), clock_{shared::now_ms, shared::random_uuid} {
	if (!active()) return;
	const auto ask = [desk = deps_.desk](const thinking::Work& work) { return desk->ask(work); };
	auto* const delegate = deps_.desk && deps_.desk->delegated() ? deps_.desk : nullptr;
	const auto bot_user = [this] { return slack_bot_user(); };
	intake_ = std::make_unique<http::SlowLane>(1, 256);
	if (deps_.flow) {
		if (deps_.notion_token && !delegate) {
			notion_ = std::make_unique<discussion::NotionReader>(discussion::NotionDeps{*deps_.notion_token, deps_.fetch, steady_ms, [](std::chrono::milliseconds time) { std::this_thread::sleep_for(time); }, &stopping_});
		}
		knowledge::FetchPorts fetch;
		fetch.link = discussion::network_link_ports(&stopping_);
		knowledge::widen_limits(fetch.link);
		fetch.notion = notion_.get();
		fetch.now_iso = [] { return shared::format_iso_ms(shared::now_ms()); };
		auto tasks = task_ports();
		worker_ = std::make_unique<knowledge::Worker>(store_, knowledge::WorkerPorts{std::move(tasks), [fetch](const std::string& url) { return knowledge::fetch_article(url, fetch); }, ask, clock_, delegate});
		if (deps_.discord) {
			discord_ = std::make_unique<knowledge::DiscordIntake>(store_, knowledge::DiscordIntakeDeps{std::make_shared<const teams::Guild>(deps_.discord, deps_.guild_id),
				[allowed = deps_.allowed](const std::string& user) { return allowed(staff::Platform::discord, user, staff::StaffCapability::knowledge_intake); }, deps_.log});
		}
		slack_intake_ = {deps_.slack_scopes, bot_user, [allowed = deps_.allowed](const std::string& user) { return allowed(staff::Platform::slack, user, staff::StaffCapability::knowledge_intake); },
			deps_.slack ? &deps_.slack->api() : nullptr, deps_.log};
		//例外の文に鍵らしい物があれば伏せる
		const auto warn = [log = deps_.log](const std::string& text) { log(shared::redact_secrets(text)); };
		periodics_.push_back(std::make_unique<shared::Periodic>("knowledge flow worker", 2s, [this] { worker_->advance(); }, warn));
		periodics_.push_back(std::make_unique<shared::Periodic>("knowledge flow delivery", 2s, [this] { deliver(); }, warn));
		periodics_.push_back(std::make_unique<shared::Periodic>("knowledge flow Memoria publication", 2s,
			[this] { knowledge::publish_one(store_, shared::now_ms() / 1000, deps_.memoria_url, deps_.fetch); }, warn));
	}
	if (deps_.search) {
		answers_ = std::make_unique<http::SlowLane>(2, 32);
		search_ = std::make_unique<knowledge_search::Service>(store_, knowledge_search::ServicePorts{ask, [](const std::string& text) { return slack::neutralize(text); },
			[this](const std::string& prompt) { return submit_trial(prompt); }, shared::now_ms, deps_.log, delegate != nullptr});
		periodics_.push_back(std::make_unique<shared::Periodic>("knowledge search tagging", 5min, [this] { search_->start_tagging(); }, deps_.log));
		periodics_.push_back(std::make_unique<shared::Periodic>("knowledge search answers", 1s, [this] { search_->advance(); }, deps_.log));
	}
	if (deps_.slack) deps_.slack->receive_events([this](const slack::EventEnvelope& envelope) { on_slack(envelope); });
}

http::KnowledgeRouteDeps KnowledgeRuntime::routes() {
	http::KnowledgeRouteDeps out;
	out.store = &store_;
	out.enabled = deps_.flow;
	out.clock = clock_;
	out.notice = [this] { return deps_.flow ? thinking::unavailable_notice(deps_.desk) : std::string("ナレッジフローは切です (CONCORDIA_KNOWLEDGE_FLOW)。"); };
	return out;
}

std::string KnowledgeRuntime::describe() const {
	std::string out = std::string("knowledge flow ") + (deps_.flow ? "on" : "off") + ", knowledge search " + (deps_.search ? "on" : "off");
	if (deps_.flow) {
		out += std::string(" (articles from") + (discord_ ? " Discord" : "") + (deps_.slack ? " Slack" : "") + (!discord_ && !deps_.slack ? " nowhere: needs the Discord gateway or Slack" : "") + "; review at /v1/knowledge-flow/review" +
			(deps_.desk && deps_.desk->delegated() ? std::string("; Notion articles are read by the workers") : notion_ ? "" : std::string("; Notion articles are held: ") + knowledge::kNotionTokenEnv + " is not set") + "; X posts are held: no key to read them)";
	}
	if (deps_.desk && deps_.desk->delegated()) out += "; the thinking is delegated to Nexus through the workers";
	else if (const auto notice = thinking::unavailable_notice(deps_.desk); !notice.empty()) out += "; AI is unavailable, so articles are held and questions only get the list of documents";
	return out;
}

void KnowledgeRuntime::start() {
	if (search_ && deps_.slack && deps_.desk->delegated()) search_->restore([deps = search_deps()](const Json& where) { return knowledge_search::reopen(deps, where); });
	for (const auto& periodic : periodics_) periodic->start();
}

void KnowledgeRuntime::stop() {
	const bool first = !stopping_.exchange(true);
	if (intake_) intake_->stop();
	if (answers_) answers_->stop();
	for (const auto& periodic : periodics_) periodic->stop();
	if (!first || !search_) return;
	try {
		search_->advance();
	} catch (const std::exception& error) {
		deps_.log(std::string("knowledge search could not be finished: ") + error.what());
	}
}

bool KnowledgeRuntime::on_dispatch(const notify::GatewayDispatch& dispatch) {
	if (!discord_) return false;
	discord_->observe(dispatch.type, dispatch.data);
	if (!discord_->handles(dispatch.type, dispatch.data)) return false;
	const bool queued = intake_->post([this, dispatch] {
		try {
			discord_->handle(dispatch.type, dispatch.data);
		} catch (const std::exception& error) {
			deps_.log("Discord article receipt failed: " + shared::redact_secrets(error.what()));
		}
	});
	if (!queued && !stopping_) deps_.log("Discord article receipt dropped (busy)");
	return true;
}

//Socket Mode の I/O の糸で呼ばれる。列が満ちていれば ack せず、Slack の送り直しに任せる
void KnowledgeRuntime::on_slack(const slack::EventEnvelope& envelope) {
	const bool queued = intake_->post([this, envelope] {
		try {
			on_slack_event(envelope);
		} catch (const std::exception& error) {
			deps_.log("Slack knowledge event failed: " + shared::redact_secrets(error.what()));
		}
	});
	if (!queued && !stopping_) deps_.log("Slack knowledge event deferred (busy)");
}

void KnowledgeRuntime::on_slack_event(const slack::EventEnvelope& envelope) {
	const auto later = [this](std::function<void()> job) {
		const bool queued = answers_->post([this, job = std::move(job)] {
			try {
				job();
			} catch (const std::exception& error) {
				deps_.log(std::string("knowledge search failed: ") + error.what());
			}
		});
		if (!queued && !stopping_) deps_.log("knowledge search request dropped (busy)");
	};
	const auto& payload = envelope.payload;
	if (envelope.type == "interactive") {
		deps_.slack->ack(envelope.envelope_id);
		if (search_ && knowledge_search::is_trial_action(payload)) later([this, payload] { knowledge_search::answer_trial(search_deps(), payload); });
		return;
	}
	const auto event = payload.contains("event") && payload.at("event").is_object() ? payload.at("event") : Json::object();
	const auto type = text_at(event, "type");
	const auto team = text_at(payload, "team_id");
	//受付を記録できなければ投げて、ack しない
	if (deps_.flow && type == "message") knowledge::receive_slack_message(store_, slack_intake_, team, text_at(payload, "event_id"), event);
	if (deps_.flow && knowledge::is_slack_books(event)) knowledge::receive_slack_books(store_, slack_intake_, team, event);
	deps_.slack->ack(envelope.envelope_id);
	if (!search_) return;
	if (type == "message") {
		if (const auto input = knowledge_search::mention_search(team, event, slack_bot_user())) later([this, input] { knowledge_search::answer_mention(search_deps(), *input); });
	} else if (type == "function_executed" && event.contains("function") && text_at(event.at("function"), "callback_id") == knowledge_search::kFunctionId) {
		later([this, event] { knowledge_search::answer_function(search_deps(), event); });
	}
}

void KnowledgeRuntime::deliver() {
	const auto now = shared::now_ms() / 1000;
	if (deps_.discord) {
		knowledge::deliver_one(store_, now, deps_.guild_id,
			[this](const knowledge::Notice& notice) { return knowledge::send_to_discord(*deps_.discord, deps_.guild_id, notice, knowledge::delivery_materials(store_, notice.id)); });
	}
	if (deps_.slack) knowledge::deliver_one(store_, now, std::nullopt, [this](const knowledge::Notice& notice) { return knowledge::send_to_slack(deps_.slack->api(), notice); });
}

knowledge::TaskPorts KnowledgeRuntime::task_ports() const {
	knowledge::TaskPorts out;
	const auto client = std::make_shared<actio::WorkflowClient>(deps_.actio->request(), deps_.log);
	const auto binding = [actio = deps_.actio, projects = deps_.projects] { return task_binding(*actio, projects); };
	const auto id_of = [](const std::string& reference) { return reference.substr(kReference.size()); };
	//この機能が作ったタスクだけを扱う
	const auto read = [client](const actio::Binding& target, const std::string& id) {
		auto task = client->get(target, id);
		if (text_at(task.at("pluginPayload"), "kind") != kTaskKind) throw std::runtime_error("the Actio task is not a knowledge article");
		return task;
	};
	out.ensure = [client, binding](std::int64_t article_id, const std::string& url, const std::string& source) {
		actio::CreateInput input;
		input.source_ref = "knowledge-flow:article:" + std::to_string(article_id);
		input.reuse_existing = true;
		input.title = "記事 #" + std::to_string(article_id);
		input.body = "指定" + source + "チャンネルの公開記事を審査する。対象 " + url;
		input.kind = kTaskKind;
		const auto task = client->create(binding(), input).task;
		return knowledge::ArticleTask{std::string(kReference) + text_at(task, "id"), text_at(task, "status")};
	};
	out.status = [binding, id_of, read](const std::string& reference) { return text_at(read(binding(), id_of(reference)), "status"); };
	out.set_status = [client, binding, id_of, read](const std::string& reference, const std::string& status) {
		const auto target = binding();
		read(target, id_of(reference));
		client->set_status(target, id_of(reference), status);
	};
	return out;
}

std::string KnowledgeRuntime::submit_trial(const std::string& prompt) const {
	if (!deps_.ledger) throw std::runtime_error("連合のタスク台帳がありません");
	if (!deps_.projects || !deps_.projects->find_by_code(deps_.trial_project)) throw std::runtime_error("プロジェクト " + deps_.trial_project + " が登録されていません (CONCORDIA_KNOWLEDGE_TRIAL_PROJECT)");
	federation::SubmitTaskInput input;
	input.project = deps_.trial_project;
	input.provider = "claude";
	input.untrusted_input = true;	//資料には外の記事の文が入る
	//台帳の約束 (依頼文は 8000 字まで) に合わせ、後ろの資料から落とす
	input.brief = lapilli::text::js_length(prompt) <= static_cast<std::size_t>(kBriefMax) ? prompt : lapilli::text::js_slice(prompt, 0, kBriefMax - 10) + "\n（以降は省略）";
	return deps_.ledger->submit(input).task_id;
}

std::optional<std::string> KnowledgeRuntime::slack_bot_user() {
	const std::lock_guard lock(bot_mutex_);
	if (!slack_bot_ && deps_.slack) {
		if (const auto identity = deps_.slack->api().auth_test(); identity && !identity->user_id.empty()) slack_bot_ = identity->user_id;
	}
	return slack_bot_;
}

knowledge_search::SlackDeps KnowledgeRuntime::search_deps() {
	return {search_.get(), &deps_.slack->api(), [allowed = deps_.allowed](const std::string& user) { return allowed(staff::Platform::slack, user, staff::StaffCapability::session_spawn); }, deps_.log};
}

} // namespace concordia::app
