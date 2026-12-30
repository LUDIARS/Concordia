// Domain: runtime-orchestration
#include "app/desk_runtime.hpp"

#include "actio/task_client.hpp"
#include "desk/cards.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"
#include "staff/authorization.hpp"
#include "staff/owner_principal.hpp"

#include <lapilli/json.hpp>

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace concordia::app {

DeskRuntime::DeskRuntime(DeskRuntimeDeps deps) {
	try {
		auto db = deps.open_db();
		desk::ensure_desk_schema(db);
		repo_ = std::make_unique<desk::DeskRepository>(std::move(db));
	} catch (const std::exception& error) {
		throw std::runtime_error(std::string("desk: ") + error.what());
	}
	const auto warn = [](const std::string& message) { std::cerr << "concordia: " << message << "\n"; };
	const std::function<std::string(const std::string&)> web_url = [web_base = deps.web_base](const std::string& path) { return web_base + path; };
	auto* codes_repo = deps.projects;
	const std::function<std::vector<desk::DeskProject>()> desk_projects = [codes_repo, seed = std::move(deps.muse_projects)] {
		std::vector<desk::DeskProject> out;
		if (!codes_repo) return seed;
		for (const auto& row : codes_repo->list()) out.push_back(desk::DeskProject{row.code, row.project, row.repo_path});
		return out.empty() ? seed : out;
	};
	federation::TaskLedger* ledger = deps.ledger;
	const bool desk_enabled = deps.enabled;
	desk::DeskServicePorts service_ports;
	service_ports.now = shared::now_ms;
	service_ports.id = shared::random_uuid;
	service_ports.is_enabled = [desk_enabled] { return desk_enabled; };
	service_ports.projects = desk_projects;
	service_ports.lease_holder = [ledger](const std::string& task_id) -> std::optional<std::string> {
		if (!ledger) return std::nullopt;
		const auto task = ledger->get(task_id);
		if (!task || task->state != federation::AssignmentState::Leased) return std::nullopt;
		return task->runner_id;
	};
	service_ = std::make_unique<desk::DeskService>(*repo_, std::move(service_ports));
	if (desk_enabled) {
		lane_ = std::make_unique<http::SlowLane>(1, 64);
		//Discord の窓口: 依頼窓口のチャンネル (discord_config の chores_channel_id、TS 版と同じ) の投稿を受ける。
		//  Gateway (CONCORDIA_DISCORD_GATEWAY=1) とギルドが要る。チャンネルは作らない
		if (deps.guild_id) {
			try {
				auto config_db = deps.open_db();
				notify::ensure_discord_config_schema(config_db);
				config_ = std::make_unique<notify::DiscordConfigRepository>(std::move(config_db));
			} catch (const std::exception& error) {
				throw std::runtime_error(std::string("database: ") + error.what());
			}
			const auto channel = config_->get("chores_channel_id");
			if (!channel || !notify::is_snowflake(*channel)) {
				std::cerr << "concordia: desk discord is off (discord_config chores_channel_id is not set)\n";
			} else {
				auto* rest = deps.rest;
				const auto authority = staff::bind_input_authority(staff::read_owner_principal(*deps.env));
				desk::DeskDiscordPorts ports;
				ports.service = service_.get();
				ports.config = config_.get();
				ports.guild_id = *deps.guild_id;
				ports.channel_id = *channel;
				//TS 版と同じくセッション操作の権限 (持ち主だけ)
				ports.allowed = [authority](const std::string& user_id) {
					return staff::decide_staff_capability(authority, staff::Platform::discord, user_id, staff::StaffCapability::session_control).allowed;
				};
				ports.send = [rest, warn](const std::string& channel_id, const std::string& content, const std::optional<std::string>& mention) {
					const auto sent = rest->send_message(channel_id, content, mention);
					if (!sent.ok) warn("desk notice to discord failed: " + sent.error);
					return sent.ok;
				};
				ports.reply = [rest, warn](const std::string& channel_id, const std::string& message_id, const std::string& content) {
					const auto sent = rest->call("POST", "/channels/" + channel_id + "/messages",
						lapilli::Json{{"content", content}, {"message_reference", {{"message_id", message_id}, {"fail_if_not_exists", false}}},
							{"allowed_mentions", {{"parse", lapilli::Json::array()}, {"replied_user", false}}}});
					if (!sent.ok) warn("desk reply to discord failed: " + sent.error);
					return sent.ok;
				};
				ports.start_thread = [rest, warn](const std::string& channel_id, const std::string& message_id,
										 const std::string& name) -> std::optional<std::string> {
					const auto made = rest->call("POST", "/channels/" + channel_id + "/messages/" + message_id + "/threads",
						lapilli::Json{{"name", name}, {"auto_archive_duration", 10080}});
					if (!made.ok || !made.body || !made.body->is_object() || !made.body->contains("id") || !made.body->at("id").is_string()) {
						warn("desk thread was not created: " + made.error);
						return std::nullopt;
					}
					return made.body->at("id").get<std::string>();
				};
				ports.web_url = web_url;
				ports.log = warn;
				discord_ = std::make_unique<desk::DeskDiscord>(std::move(ports));
			}
		}
		//依頼が変わったとき: 確認の要る依頼のカードを開け閉めし、依頼スレッドへ知らせる (窓口の列で順に)
		auto* lane_ptr = lane_.get();
		auto* repo_ptr = repo_.get();
		auto* cards_ptr = deps.cards;
		auto* discord_ptr = discord_.get();
		auto* service_ptr = service_.get();
		changed_ = [lane_ptr, repo_ptr, cards_ptr, discord_ptr, service_ptr, web_url, warn](const desk::DeskRequest& request) {
			const bool queued = lane_ptr->post([repo_ptr, cards_ptr, discord_ptr, service_ptr, web_url, id = request.id] {
				if (cards_ptr) {
					for (const auto& change : desk::sync_desk_cards(*cards_ptr, *repo_ptr, web_url, shared::random_uuid, shared::now_ms())) {
						if (discord_ptr) discord_ptr->on_card(change.kind, change.card);
					}
				}
				if (discord_ptr) {
					if (const auto fresh = service_ptr->get(id)) discord_ptr->on_request(*fresh);
				}
			});
			if (!queued) warn("desk change notice dropped (busy) request=" + request.id);
		};
		desk::DeskRouterPorts router_ports;
		router_ports.now = shared::now_ms;
		router_ports.projects = desk_projects;
		auto* actio_rt = deps.actio;
		//TS 版 ActioTaskStore.binding と同じく、repo_path に合う子会社なしの紐付けが 1 つだけのとき
		const auto desk_binding = [actio_rt](const std::string& repo_path) {
			const auto scope = actio::BindingScope::repo_path(repo_path);
			std::vector<actio::Binding> matches;
			for (const auto& binding : actio_rt->binding_reader()(scope)) {
				if (actio::matches_scope(binding.project, binding.repo_path, scope) && !binding.subsidiary_id) matches.push_back(binding);
			}
			if (matches.size() != 1) throw std::runtime_error("Actio task project binding missing or ambiguous");
			return matches.front();
		};
		router_ports.create_task = [actio_rt, desk_binding, warn](const desk::DeskRequest& request, const desk::DeskProject& project) {
			actio::WorkflowClient client(actio_rt->request(), warn);
			actio::CreateInput input;
			input.source_ref = "desk:" + request.id;
			input.title = desk::desk_task_title(request.body);
			input.body = request.body;
			input.kind = "実装";
			const auto created = client.create(desk_binding(project.repo_path), input);
			if (!created.task.is_object() || !created.task.contains("id") || !created.task.at("id").is_string()) {
				throw std::runtime_error("Actio task create answered without an id");
			}
			return "actio:" + created.task.at("id").get<std::string>();
		};
		router_ports.task_status = [actio_rt, desk_binding, warn](const desk::DeskProject& project, const std::string& reference) {
			if (reference.rfind("actio:", 0) != 0) throw std::runtime_error("desk task reference is not an Actio reference");
			actio::WorkflowClient client(actio_rt->request(), warn);
			const auto task = client.get(desk_binding(project.repo_path), reference.substr(6));
			const auto status = task.is_object() && task.contains("status") && task.at("status").is_string() ? task.at("status").get<std::string>() : "";
			return actio::workflow_status(status);
		};
		if (ledger) {
			router_ports.ledger_submit = [ledger](const desk::LedgerSubmission& submission) {
				federation::SubmitTaskInput input;
				input.project = submission.project;
				input.provider = submission.provider;
				input.untrusted_input = submission.untrusted_input;
				input.brief = submission.brief;
				return ledger->submit(input).task_id;
			};
			router_ports.ledger_get = [ledger](const std::string& task_id) -> std::optional<desk::LedgerSnapshot> {
				const auto task = ledger->get(task_id);
				if (!task) return std::nullopt;
				using S = desk::LedgerSnapshot::State;
				desk::LedgerSnapshot snapshot;
				switch (task->state) {
				case federation::AssignmentState::Queued: snapshot.state = S::queued; break;
				case federation::AssignmentState::Leased: snapshot.state = S::leased; break;
				case federation::AssignmentState::Done: snapshot.state = S::done; break;
				case federation::AssignmentState::Failed: snapshot.state = S::failed; break;
				case federation::AssignmentState::NeedsHuman: snapshot.state = task->result_unknown ? S::result_unknown : S::needs_human; break;
				case federation::AssignmentState::Rejected: snapshot.state = S::rejected; break;
				}
				snapshot.runner_id = task->runner_id;
				snapshot.summary = task->result ? task->result->summary : (task->verdict ? task->verdict->reason : std::string());
				return snapshot;
			};
		}
		if (deps.muse) {
			//配信先を指令キューへ差し替える。Actio の口 (create_task 等) はこのモードでは呼ばない
			router_ports.delivery = desk::DeskDelivery::muse;
			auto* instructions = deps.muse;
			router_ports.muse_submit = [instructions](const desk::DeskRequest& request, const desk::DeskProject& project) {
				agent_instructions::RegisterInput input;
				input.agent = "muse";
				input.type = "run_task";
				input.title = desk::desk_task_title(request.body);
				input.body = desk::desk_muse_brief(request, project);
				input.params = lapilli::Json{{"dedupe_key", "desk:" + request.id},
					{"desk_request_id", request.id}, {"project", project.code}};
				//retry-launch の後の再投入。failed の指令は終端なので、旧指令 ID を付けた
				//dedupe_key で新しい指令を積む。何度失敗しても辿れるよう failed の間は伸ばす
				for (int attempt = 0; attempt < 100; ++attempt) {
					const auto once = instructions->register_once(input);
					if (!once.duplicate || once.existing_status != "failed") return once.id;
					input.params["dedupe_key"] =
						input.params["dedupe_key"].get<std::string>() + ":" + once.id;
				}
				throw std::runtime_error("desk muse submit: too many failed instructions for " + request.id);
			};
			router_ports.muse_get = [instructions](const std::string& instruction_id) -> std::optional<desk::MuseSnapshot> {
				const auto row = instructions->find(instruction_id);
				if (!row) return std::nullopt;
				desk::MuseSnapshot snapshot;
				using S = desk::MuseSnapshot::State;
				if (row->status == "acked") snapshot.state = S::acked;
				else if (row->status == "done") snapshot.state = S::done;
				else if (row->status == "failed") snapshot.state = S::failed;
				else snapshot.state = S::pending;
				snapshot.summary = row->result_summary.value_or("");
				return snapshot;
			};
		}
		router_ports.on_change = changed_;
		router_ports.log = warn;
		router_ = std::make_unique<desk::DeskRouter>(*repo_, std::move(router_ports));
		auto* router_ptr = router_.get();
		tick_ = std::make_unique<shared::Periodic>("desk routing", std::chrono::milliseconds(desk::kDeskTickMs), [router_ptr] { router_ptr->tick(); },
			warn, true);
		//起動のときに確認の要る依頼のカードを揃える
		if (cards_ptr) {
			for (const auto& change : desk::sync_desk_cards(*cards_ptr, *repo_ptr, web_url, shared::random_uuid, shared::now_ms())) {
				if (discord_ptr) discord_ptr->on_card(change.kind, change.card);
			}
		}
		if (deps.muse) std::cerr << "concordia: desk on (local Muse queue)\n";
		else std::cerr << "concordia: desk on (/v1/desk/requests; Actio then the federation task ledger" << (ledger ? "" : " (no ledger: stops at Actio)")
				  << (discord_ ? "; discord desk channel" : "") << ")\n";
	}
}

void DeskRuntime::changed(const desk::DeskRequest& request) {
	if (changed_) changed_(request);
	if (tick_) tick_->trigger();
}

void DeskRuntime::start() {
	if (tick_) tick_->start();
}

void DeskRuntime::stop() {
	if (tick_) tick_->stop();
	if (lane_) lane_->stop();
}

} // namespace concordia::app
