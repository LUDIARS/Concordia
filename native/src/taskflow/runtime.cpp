// Domain: taskflow
// 棚卸しの動き (TS 版 triage-runtime.ts・confirmation-application.ts・discord/actio-triage.ts の写し)。説明は runtime.hpp。
#include "taskflow/runtime.hpp"

#include "actio/acting_for.hpp"
#include "control_cards/reminder.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::taskflow {

using lapilli::Json;

namespace {

constexpr std::int64_t kJstOffsetMs = 9LL * 60 * 60 * 1000;

Json nullable(const std::optional<std::string>& value) { return value ? Json(*value) : Json(nullptr); }

bool all_digits(const std::string& text) {
	return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::string triage_link(const std::string& date) { return "/v1/admin/taskflow-triage?date=" + date; }

std::string slice(const std::string& text, long long end) { return lapilli::text::js_slice(text, 0, end); }

} // namespace

std::string jst_minute(std::int64_t epoch_ms) { return shared::format_iso_ms(epoch_ms + kJstOffsetMs).substr(0, 16); }

std::string confirmation_checksheet_notice(const std::string& date, const std::optional<std::string>& web_base) {
	const std::string path = "/taskflow/confirmations?date=" + date;
	if (web_base) {
		//TS 版 new URL(path, webBase): path は / で始まるので、web_base の origin (scheme://host[:port]) に付く
		std::string base = *web_base;
		const auto scheme = base.find("://");
		if (scheme != std::string::npos) {
			const auto end = base.find_first_of("/?#", scheme + 3);
			if (end != std::string::npos) base.resize(end);
			for (auto& c : base) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
		}
		return "確認チェックシート <" + base + path + ">";
	}
	return "確認チェックシートは外部から開けません。Cc のローカル Web で `" + path + "` を開いてください。";
}

TriageRuntime::TriageRuntime(TriageRuntimeOptions options) : options_(std::move(options)) {}

TriageRuntime::~TriageRuntime() { stop(); }

void TriageRuntime::warn(const std::string& message) const {
	if (options_.warn) options_.warn(message);
}

bool TriageRuntime::owns_work() const { return !stopped_ && options_.enabled; }

std::vector<actio::Binding> TriageRuntime::head_office_bindings() const {
	auto bindings = options_.bindings();
	std::erase_if(bindings, [](const actio::Binding& binding) { return binding.subsidiary_id.has_value(); });
	return bindings;
}

std::set<std::string> TriageRuntime::active_confirmations() {
	const std::lock_guard lock(active_mutex_);
	return active_;
}

std::optional<std::string> TriageRuntime::run() {
	if (stopped_ || !options_.enabled) return std::nullopt;
	const auto now = options_.now();
	const auto date = jst_minute(now).substr(0, 10);
	const std::lock_guard lock(scan_mutex_);
	if (!scanning_ && options_.repository->reserve(date, now)) {
		if (scan_thread_.joinable()) scan_thread_.join();
		scanning_ = true;
		scan_thread_ = std::thread([this, date, now] {
			try {
				ScanInput input;
				input.date = date;
				input.now_ms = now;
				input.bindings = [this] { return head_office_bindings(); };
				input.list = options_.client.list;
				input.new_id = options_.new_id;
				input.budget = options_.budget;
				const auto result = scan_triage(input);
				options_.repository->save(result.report, result.proposals, result.confirmations);
			} catch (const std::exception&) {
				warn("Actio 棚卸しの保存を確認できませんでした。");
			}
			scanning_ = false;
			//整理案のカードは保存の直後に出す (次の見回りを待たない。TS 版の Discord の質問は 30 秒ごとの見回りで出る)
			try {
				reconcile_cards();
			} catch (const std::exception& error) {
				warn(std::string("棚卸しのカードを出せませんでした: ") + error.what());
			}
		});
	}
	return date;
}

void TriageRuntime::wait_scan() {
	const std::lock_guard lock(scan_mutex_);
	if (scan_thread_.joinable()) scan_thread_.join();
}

std::optional<Json> TriageRuntime::checksheet(const std::optional<std::string>& date) {
	if (!owns_work()) return std::nullopt;
	const auto saved = options_.repository->checksheet_day(date);
	if (!saved) return std::nullopt;
	Json projects = Json::array();
	for (const auto& project : options_.repository->checksheet_projects(saved->date, active_confirmations())) {
		Json row = Json::object();
		row["id"] = project.id;
		row["name"] = project.name;
		row["error"] = nullable(project.error);
		row["total"] = project.total;
		row["unknown"] = project.unknown;
		row["queued"] = project.queued;
		projects.push_back(std::move(row));
	}
	Json out = Json::object();
	out["date"] = saved->date;
	out["discoveryFailed"] = saved->discovery_failed;
	out["ready"] = saved->ready;
	out["status"] = saved->ready ? "ready" : scanning_ ? "scanning" : "interrupted";
	out["pageSize"] = kConfirmationPageSize;
	out["projects"] = std::move(projects);
	return out;
}

std::optional<Json> TriageRuntime::confirmation_page(const std::string& date, std::int64_t project, std::int64_t page) {
	if (!owns_work()) return std::nullopt;
	const auto items = options_.repository->checksheet_page(date, project, page, active_confirmations());
	if (!items) return std::nullopt;
	Json out = Json::array();
	for (const auto& item : *items) {
		Json row = Json::object();
		row["taskId"] = item.task_id;
		row["title"] = item.title;
		row["revision"] = item.revision;
		row["prs"] = item.prs;
		row["outcome"] = nullable(item.outcome);
		row["decisionId"] = nullable(item.decision_id);
		row["action"] = nullable(item.action);
		row["note"] = nullable(item.note);
		row["actor"] = nullable(item.actor);
		row["at"] = item.at ? Json(*item.at) : Json(nullptr);
		out.push_back(std::move(row));
	}
	return out;
}

std::optional<std::int64_t> TriageRuntime::submit_confirmations(const std::string& date, std::int64_t project,
	const std::vector<ConfirmationSelection>& selections, const std::string& actor) {
	if (!owns_work()) return std::nullopt;
	return options_.repository->submit(date, project, selections, actor, options_.now(), options_.new_id);
}

std::optional<Json> TriageRuntime::read(const std::optional<std::string>& date) {
	if (!options_.enabled) return std::nullopt;
	const auto saved = options_.repository->day(date);
	if (!saved) return std::nullopt;
	const bool applying = applying_;
	std::optional<Json> report;
	if (saved->report && !saved->report->empty()) report = lapilli::json::parse(*saved->report);
	Json proposals = Json::array();
	for (const auto& stored : options_.repository->proposals(saved->date)) {
		const bool interrupted = stored.decision == "applying" && !applying;
		std::int64_t cancelled = 0, changed = 0, unknown = 0;
		for (const auto& [task, outcome] : stored.results.items()) {
			(void)task;
			const auto value = outcome.is_string() ? outcome.get<std::string>() : std::string();
			cancelled += value == "cancelled" ? 1 : 0;
			changed += value == "changed" ? 1 : 0;
			unknown += value == "unknown" ? 1 : 0;
		}
		if (interrupted) unknown += static_cast<std::int64_t>(stored.plan.items.size()) - static_cast<std::int64_t>(stored.results.size());
		Json items = Json::array();
		for (const auto& item : stored.plan.items) {
			Json row = Json::object();
			row["task"] = item.task.id;
			row["title"] = item.task.title;
			if (item.keep) row["keep"] = item.keep->id;
			row["reason"] = item.reason;
			const auto found = stored.results.find(item.task.id);
			row["outcome"] = found != stored.results.end() ? *found : Json(nullptr);
			items.push_back(std::move(row));
		}
		Json row = Json::object();
		row["id"] = stored.plan.id;
		row["project"] = stored.plan.project;
		row["label"] = stored.plan.label;
		row["decision"] = stored.decision;
		row["cardClaimed"] = stored.card_claimed;
		row["resultClaimed"] = stored.result_claimed;
		row["interrupted"] = interrupted;
		row["items"] = std::move(items);
		row["cancelled"] = cancelled;
		row["changed"] = changed;
		row["unknown"] = unknown;
		proposals.push_back(std::move(row));
	}
	Json out = Json::object();
	out["date"] = saved->date;
	out["started"] = saved->started;
	out["report"] = report ? *report : Json(nullptr);
	out["delivery"] = saved->delivery == "sending" ? std::string("unconfirmed") : saved->delivery;
	out["status"] = report ? "ready" : scanning_ ? "scanning" : "interrupted";
	out["summary"] = report ? Json(summarize_triage(parse_report(*report))) : Json(nullptr);
	out["proposals"] = std::move(proposals);
	return out;
}

void TriageRuntime::apply(const StoredProposal& stored) {
	auto& repository = *options_.repository;
	if (!stored.actor || !repository.claim_application(stored.plan.id)) return;
	const auto& plan = stored.plan;
	std::vector<actio::Binding> targets;
	try {
		targets = head_office_bindings();
	} catch (const std::exception&) {
		targets.clear();
	}
	std::vector<actio::Binding> matches;
	for (const auto& binding : targets) {
		if (triage_binding_key(binding) == plan.binding_key) matches.push_back(binding);
	}
	const std::optional<actio::Binding> binding = matches.size() == 1 ? std::optional<actio::Binding>(matches.front()) : std::nullopt;
	//TS 版が承認した整理案 (承認者は Discord の利用者 ID) は TS 版と同じ印と指示者で書く。C++ 版の Web の承認者は
	//指示者のヘッダーの契約 (discord / slack) に無いので付けない
	const bool discord_actor = all_digits(*stored.actor);
	const std::string marker = "Concordia 棚卸し " + plan.date + " / " + plan.id + " (" + (discord_actor ? "Discord 承認者 " : "承認者 ")
		+ *stored.actor + ")";
	Json results = stored.results.is_object() ? stored.results : Json::object();
	for (const auto& item : plan.items) {
		if (!owns_work()) return;
		std::string result = "unknown";
		if (binding && repository.claim_write(plan.binding_key, item.task)) {
			try {
				actio::ActingForScope scope(discord_actor ? std::optional<actio::Requester>(actio::Requester{"discord", *stored.actor}) : std::nullopt);
				result = options_.client.cancel(*binding, item, marker);
			} catch (const std::exception&) {
				result = "unknown";
			}
		}
		if (result == "changed") repository.release_unchanged_write(plan.binding_key, item.task);
		results[item.task.id] = result;
		repository.record_results(plan.id, results, false);
	}
	repository.record_results(plan.id, results, true);
}

void TriageRuntime::process_approvals() {
	if (!owns_work()) return;
	std::unique_lock lock(approvals_mutex_, std::try_to_lock);
	if (!lock.owns_lock()) return;
	applying_ = true;
	try {
		for (const auto& proposal : options_.repository->approved()) {
			if (!owns_work()) break;
			apply(proposal);
		}
	} catch (...) {
		applying_ = false;
		throw;
	}
	applying_ = false;
}

void TriageRuntime::reconcile_cards() {
	if (!owns_work() || !options_.cards) return;
	const std::lock_guard cards_lock(cards_mutex_);
	auto& cards = *options_.cards;
	auto& repository = *options_.repository;
	const auto now = options_.now();
	//カードを出すのは最新の日の整理案だけ (TS 版の Discord の質問と同じ)
	if (const auto latest = repository.day(std::nullopt)) {
		for (const auto& stored : repository.proposals(latest->date)) {
			if (stored.decision != "pending" || stored.card_claimed) continue;
			const auto& plan = stored.plan;
			const std::string kind = std::string(kTriageCardSourcePrefix) + plan.date;
			std::vector<std::string> detail;
			for (std::size_t i = 0; i < std::min<std::size_t>(plan.items.size(), 8); ++i) {
				const auto& item = plan.items[i];
				detail.push_back("- actio:" + item.task.id + " " + slice(one_line(item.task.title), 120)
					+ (item.keep ? " (保持 actio:" + item.keep->id + ")" : std::string()));
			}
			control_cards::CardSourceItem source;
			source.source_kind = kind;
			source.source_key = plan.id;
			source.card_kind = control_cards::CardKind::human_judgment;
			source.summary = shared::clip_text(
				"[" + plan.project + "] " + plan.label + " " + std::to_string(plan.items.size()) + " 件を閉じますか？", control_cards::kSummaryMaxChars);
			source.human_action = slice(lapilli::text::js_join(
											{"整理案 " + plan.id + "。固定対象の全件は API で確認できます。", lapilli::text::js_join(detail, "\n"),
												"答え方: このカードへ「" + std::string(kTriageApproveOption) + "」か「" + std::string(kTriageHoldOption)
													+ "」を送る (POST /v1/control/cards/<カード ID>/answer、管理者だけ)。"},
											"\n"),
				2800);
			source.raised_at = now;
			source.project = plan.project;
			source.link = triage_link(plan.date);
			const auto existing = cards.find_by_source(kind, plan.id);
			if (!existing || existing->state == control_cards::CardState::closed) cards.open(options_.new_id(), source, now);
			repository.claim_card(plan.id);
		}
	}
	for (const auto& card : cards.list_open_by_kind_prefix(std::string(kTriageCardSourcePrefix))) {
		const auto stored = repository.proposal(card.source_key);
		if (stored && stored->decision == "pending") continue;
		const std::string reason = !stored ? "resolved_at_source" : stored->decision == "held" ? "triage_held" : "triage_approved";
		cards.close(card.id, reason, now);
	}
}

AnswerOutcome TriageRuntime::answer(const control_cards::ControlCard& card, const std::string& answer, const std::string& actor) {
	if (!options_.enabled) return AnswerOutcome::not_found;
	const auto stored = options_.repository->proposal(card.source_key);
	if (!stored || std::string(kTriageCardSourcePrefix) + stored->plan.date != card.source_kind) return AnswerOutcome::not_found;
	if (card.state != control_cards::CardState::open || stored->decision != "pending") return AnswerOutcome::already_decided;
	std::string decision;
	if (answer == kTriageApproveOption) decision = "approved";
	else if (answer == kTriageHoldOption) decision = "held";
	else return AnswerOutcome::invalid_option;
	if (!options_.repository->decide(stored->plan.id, actor, decision)) return AnswerOutcome::already_decided;
	if (options_.cards) options_.cards->close(card.id, decision == "held" ? "triage_held" : "triage_approved", options_.now());
	return AnswerOutcome::decided;
}

void TriageRuntime::process_confirmations() {
	if (!owns_work()) return;
	std::unique_lock lock(confirmations_mutex_, std::try_to_lock);
	if (!lock.owns_lock()) return;
	auto& repository = *options_.repository;
	const auto jobs = repository.queued();
	if (jobs.empty()) return;
	std::vector<actio::Binding> bindings;
	try {
		bindings = head_office_bindings();
	} catch (const std::exception&) {
		bindings.clear();
	}
	const auto owns = [this] { return owns_work(); };
	for (const auto& job : jobs) {
		if (!owns_work() || !repository.claim(job.id)) continue;
		{
			const std::lock_guard active(active_mutex_);
			active_.insert(job.id);
		}
		std::string result = "unknown";
		std::vector<const actio::Binding*> matching;
		for (const auto& binding : bindings) {
			if (triage_binding_key(binding) == job.binding_key) matching.push_back(&binding);
		}
		if (matching.size() == 1) {
			ConfirmationDecision decision{job.id, job.action, job.note, job.actor, job.at};
			try {
				result = options_.client.record(*matching.front(), TriageTarget{job.task_id, job.title, job.revision}, decision, owns);
			} catch (const std::exception&) {
				result = "unknown";
			}
		}
		try {
			repository.finish(job.id, result);
		} catch (...) {
			const std::lock_guard active(active_mutex_);
			active_.erase(job.id);
			throw;
		}
		const std::lock_guard active(active_mutex_);
		active_.erase(job.id);
	}
}

void TriageRuntime::deliver() {
	if (!owns_work() || !options_.post || !options_.channel_id) return;
	std::unique_lock lock(deliver_mutex_, std::try_to_lock);
	if (!lock.owns_lock()) return;
	const auto channel = options_.channel_id();
	const auto day = read(std::nullopt);
	if (!channel || channel->empty() || !day || !day->at("summary").is_string() || day->at("report").is_null()
		|| day->at("delivery") == "unconfirmed") {
		return;
	}
	const std::string date = day->at("date").get<std::string>();
	std::vector<Json> results;
	for (const auto& proposal : day->at("proposals")) {
		const bool finished = proposal.at("decision") == "finished" || proposal.at("interrupted").get<bool>();
		if (finished && !proposal.at("resultClaimed").get<bool>()) results.push_back(proposal);
	}
	if (day->at("delivery") == "sent" && results.empty()) return;
	auto& repository = *options_.repository;
	if (repository.claim_delivery(date)) {
		const auto summary = summarize_triage(parse_report(day->at("report")), false);
		auto lines = lapilli::text::js_split(summary, "\n");
		if (lines.size() > 3) lines.resize(3);
		const std::string content = slice(lapilli::text::js_join(lines, "\n") + "\n" + confirmation_checksheet_notice(date, options_.web_base)
				+ "\nAPI " + triage_link(date),
			1900);
		if (!options_.post(*channel, control_cards::neutralize_mentions(content))) {
			//TS 版と同じく送れたか分からないものは送り直さない (記録は unconfirmed のまま)
			warn("Actio 棚卸しの知らせを送れたか確かめられませんでした (" + date + ")");
			return;
		}
		repository.sent(date);
	} else {
		const auto current = repository.day(date);
		if (!current || current->delivery != "sent") return;
	}
	for (const auto& result : results) {
		if (!owns_work()) return;
		const std::string id = result.at("id").get<std::string>();
		if (!repository.claim_result_notice(id)) continue;
		const std::string content = "Actio 棚卸し [" + result.at("project").get<std::string>() + "] " + result.at("label").get<std::string>()
			+ "\n整理案 " + id + "\n閉鎖確認 " + std::to_string(result.at("cancelled").get<std::int64_t>()) + " 件 / 変更済み "
			+ std::to_string(result.at("changed").get<std::int64_t>()) + " 件 / 結果不明 " + std::to_string(result.at("unknown").get<std::int64_t>())
			+ " 件";
		if (!options_.post(*channel, control_cards::neutralize_mentions(content))) warn("Actio 棚卸しの結果を送れませんでした (" + id + ")");
	}
}

void TriageRuntime::tick() {
	if (jst_minute(options_.now()).substr(11) >= "08:00") run();
	process_approvals();
	reconcile_cards();
}

void TriageRuntime::start() {
	if (!options_.enabled || scheduler_) return;
	const auto warn_fn = [this](const std::string& message) { warn(message); };
	scheduler_ = std::make_unique<shared::Periodic>("actio-triage", std::chrono::milliseconds(30'000), [this] { tick(); }, warn_fn);
	checksheet_worker_ = std::make_unique<shared::Periodic>("actio-checksheet", std::chrono::milliseconds(3'000), [this] { process_confirmations(); }, warn_fn);
	scheduler_->start();
	checksheet_worker_->start();
	if (options_.post && options_.channel_id) {
		discord_ = std::make_unique<shared::Periodic>("actio-triage-discord", std::chrono::milliseconds(30'000), [this] { deliver(); }, warn_fn);
		discord_->start();
	}
}

void TriageRuntime::stop() {
	stopped_ = true;
	if (scheduler_) scheduler_->stop();
	if (checksheet_worker_) checksheet_worker_->stop();
	if (discord_) discord_->stop();
	wait_scan();
}

} // namespace concordia::taskflow
