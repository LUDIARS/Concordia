// Domain: runtime-orchestration
#include "app/discussion_runtime.hpp"

#include "discussion/link_reader.hpp"
#include "discussion/local_search.hpp"
#include "discussion/notion_reads.hpp"
#include "knowledge/article.hpp"
#include "shared/iso_time.hpp"
#include "shared/text.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <thread>

namespace concordia::app {

using lapilli::json::Json;
using namespace std::chrono_literals;

namespace {

constexpr const char* kFeature = "discussion";
constexpr int kAnswerTimeoutMs = 45'000;
constexpr int kEvaluationTimeoutMs = 90'000;
constexpr std::int64_t kAnswerWaitMs = 30 * 60'000;	//これより遅い返事は出さない
constexpr int kNotionTimeoutMs = 2 * 60'000;
constexpr std::int64_t kNotionWaitMs = 10 * 60'000;	//読む環境を待つ長さ。過ぎたら手元の資料だけで答える
constexpr int kHistoryAttempts = 3;

lapilli::sqlite::Database prepared(lapilli::sqlite::Database db) {
	discussion::ensure_discussion_schema(db);
	return db;
}

std::int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

} // namespace

DiscussionRuntime::DiscussionRuntime(DiscussionRuntimeDeps deps)
	: deps_(std::move(deps)), store_(prepared(deps_.open_db()), deps_.guild ? deps_.guild->id() : std::string()) {
	if (!deps_.guild) return;
	collector_ = std::make_unique<discussion::PostCollector>(store_, deps_.guild);
	attachments_ = {deps_.guild, deps_.fetch, {}, &stopping_, deps_.log, shared::random_uuid};
	if (!active()) return;
	const auto owns = [this](const std::string& team_id) { return store_.owns_team(team_id); };
	if (deps_.facilitate) {
		notices_ = std::make_unique<discussion::NoticeDelivery>(store_, deps_.guild, owns, shared::now_ms, &stopping_);
		discussion::FacilitatorPorts ports;
		ports.owns_team = owns;
		ports.history_ready = [this](const std::string& team_id) { return history_ready(team_id); };
		ports.run = [this](const std::string& key, const std::string& prompt, const std::vector<thinking::Image>& images) {
			thinking::Work work;
			work.key = key;
			work.prompt = prompt;
			work.images = images;
			work.schema = discussion::decision_schema();
			work.timeout_ms = kEvaluationTimeoutMs;
			return run(std::move(work));
		};
		ports.evidence.read_link = [links = discussion::network_link_ports(&stopping_)](const std::string& target) { return discussion::read_link(target, links); };
		ports.evidence.read_images = [this](const discussion::Scope& scope, const std::string& post_id, const std::vector<std::string>& ids) {
			return discussion::read_images(attachments_, scope, post_id, ids);
		};
		ports.evidence.cached_link = [this](const auto& team, const auto& post, const auto& target) { return store_.cached_link(team, post, target); };
		ports.evidence.save_link = [this](const auto& team, const auto& post, const auto& target, const auto& value) { return store_.save_link(team, post, target, value); };
		ports.deliver = [this](const discussion::Delivery& job) { return notices_->deliver(job); };
		ports.warn = deps_.log;
		ports.now = shared::now_ms;
		ports.delegated = delegated();
		facilitator_ = std::make_unique<discussion::Facilitator>(store_, std::move(ports));
		tick_ = std::make_unique<shared::Periodic>("team discussion", 3s, [this] { facilitator_->tick(); }, deps_.log);
	}
	if (deps_.reply) {
		if (deps_.notion_token && !delegated()) {
			notion_ = std::make_unique<discussion::NotionReader>(discussion::NotionDeps{*deps_.notion_token, deps_.fetch, steady_ms, [this](std::chrono::milliseconds time) { pause(time); }, &stopping_});
		}
		drafts_ = std::make_unique<http::SlowLane>(4, 1000);
		discussion::AnswererPorts ports;
		ports.sources_for_team = [this](const std::string& team_id) { return discussion::sources_for_team(deps_.config(discussion::kNotionPagesKey), team_id); };
		ports.read_notion = [this](const auto& request) { return read_notion(request); };
		ports.read_local = [this](const auto& sources, const auto& question) { return discussion::read_local_material(store_.raw(), question, sources); };
		ports.run = [this](const std::string& key, const std::string& prompt, const std::optional<Json>& schema) {
			thinking::Work work;
			work.key = key;
			work.prompt = prompt;
			work.schema = schema;
			work.timeout_ms = kAnswerTimeoutMs;
			work.wait_ms = kAnswerWaitMs;
			return run(std::move(work));
		};
		ports.owns_team = owns;
		ports.warn = deps_.log;
		ports.now = shared::now_ms;
		ports.post = [this](std::function<void()> job) { return drafts_->post(std::move(job)); };
		ports.wake = [this] {
			const std::lock_guard lock(mutex_);
			work_waiting_ = true;
			wake_.notify_all();
		};
		if (delegated()) {
			ports.give_up_ms = kAnswerWaitMs;
			ports.cancel = [this](const std::string& key) { deps_.desk->cancel(kFeature, key); };
			//投稿を受け始める前に、前の起動で終わらなかった返事を受け直せるようにする。受け直すのは過去の投稿を読んだとき
			store_.resume_answers(shared::now_ms() - kAnswerWaitMs);
		}
		answerer_ = std::make_unique<discussion::Answerer>(store_, std::move(ports));
	}
	intake_ = std::make_unique<http::SlowLane>(1, 1000);
	history_ = std::make_unique<http::SlowLane>(1, 1);
}

http::DiscussionRouteDeps DiscussionRuntime::routes() { return {&store_, deps_.guild ? &attachments_ : nullptr}; }

std::string DiscussionRuntime::describe() const {
	std::string out = std::string("team discussion: summary ") + (deps_.facilitate ? "on" : "off") + ", reply " + (deps_.reply ? "on" : "off");
	if (delegated()) return out + "; reading, summaries and replies are delegated to Nexus and the workers";
	if (deps_.reply && !notion_) out += std::string(" (without Notion: ") + discussion::kNotionTokenEnv + " is not set)";
	if (const auto reason = deps_.desk ? deps_.desk->unavailable() : std::optional<std::string>("no desk")) out += "; AI is unavailable (" + *reason + "), so nothing is written to Discord";
	return out;
}

void DiscussionRuntime::start() {
	if (tick_) tick_->start();
	if (answerer_ && !sender_.joinable()) sender_ = std::thread([this] { send_loop(); });
}

void DiscussionRuntime::stop() {
	{
		const std::lock_guard lock(mutex_);
		stopping_ = true;
		wake_.notify_all();
	}
	if (facilitator_) facilitator_->stop();
	if (answerer_) answerer_->stop();
	if (history_) history_->stop();
	if (intake_) intake_->stop();
	if (drafts_) drafts_->stop();
	if (sender_.joinable()) sender_.join();
	if (tick_) tick_->stop();
}

bool DiscussionRuntime::pause(std::chrono::milliseconds time) {
	std::unique_lock lock(mutex_);
	return !wake_.wait_for(lock, time, [this] { return stopping_.load(); });
}

void DiscussionRuntime::send_loop() {
	while (true) {
		const auto next = answerer_->pump();
		std::unique_lock lock(mutex_);
		const auto woken = [this] { return stopping_ || work_waiting_; };
		if (next) wake_.wait_for(lock, *next, woken);
		else wake_.wait(lock, woken);
		if (stopping_) return;
		work_waiting_ = false;
	}
}

bool DiscussionRuntime::history_ready(const std::string& team_id) {
	const std::lock_guard lock(mutex_);
	return recovering_ && !recovering_->contains(team_id);
}

std::optional<discussion::RunResult> DiscussionRuntime::run(thinking::Work work) {
	work.feature = kFeature;
	work.role = "sonnet";
	const auto reply = deps_.desk->ask(work);
	if (!reply) return std::nullopt;
	//受ける環境が無い間は待つ。続けて見に行くので、記録は 1 度だけ
	if (delegated() && reply->closed()) {
		if (!closed_.exchange(true)) deps_.log("team discussion: 考える仕事を受ける環境がつながるのを待っています");
		return std::nullopt;
	}
	closed_ = false;
	//頼めないときは頼む口が記録を残さないので、ここで残す
	if (reply->outcome == thinking::Outcome::NoKey || reply->outcome == thinking::Outcome::Unavailable || (delegated() && !reply->ok())) deps_.log("team discussion: " + reply->notice());
	return discussion::RunResult{reply->ok(), reply->text};
}

std::optional<std::vector<discussion::Material>> DiscussionRuntime::read_notion(const discussion::MaterialRequest& request) {
	if (delegated()) return read_by_worker(request);
	if (notion_) {
		try {
			return notion_->read(request.sources, request.post.text, request.still_eligible);
		} catch (const discussion::NotionError& error) {
			deps_.log(std::string("team discussion: ") + error.what());
			throw;
		}
	}
	return without_notion(request, std::string(discussion::kNotionTokenEnv) + " がありません");
}

std::optional<std::vector<discussion::Material>> DiscussionRuntime::read_by_worker(const discussion::MaterialRequest& request) {
	thinking::ReadWork work;
	work.feature = kFeature;
	work.key = "notion:" + request.post.id;
	work.kind = discussion::kReadMaterial;
	work.params = discussion::material_params(request.sources, request.post.text);
	work.timeout_ms = kNotionTimeoutMs;
	work.wait_ms = kNotionWaitMs;
	const auto reply = deps_.desk->read(work);
	if (!reply || (reply->closed() && request.waited_ms < kNotionWaitMs)) return std::nullopt;
	if (reply->ok()) {
		if (auto pages = reply->json ? discussion::parse_pages(*reply->json) : std::nullopt) return pages;
	} else if (reply->outcome == thinking::Outcome::Unavailable || reply->reason == "expired") {
		return without_notion(request, "読める環境がありません");
	}
	deps_.log("team discussion: 環境のワーカーが Notion を読めませんでした" + (reply->reason.empty() ? std::string() : " (" + reply->reason + ")"));
	throw discussion::NotionError("the worker could not read Notion");
}

std::vector<discussion::Material> DiscussionRuntime::without_notion(const discussion::MaterialRequest& request, const std::string& why) {
	deps_.log("team discussion: Notion を使えません (" + why + ")");
	//手元の資料も指定されていなければ、根拠になる物が何も無いので返事をしない
	if (request.sources.local_notion_root_page_ids.empty() && !request.sources.include_knowledge_flow) throw discussion::NotionError("no material to answer from");
	return {};
}

void DiscussionRuntime::observe(const std::string& event, const Json& data) {
	if (!active() || stopping_) return;
	collector_->places().observe(event, data);
	const bool live = event == "MESSAGE_CREATE";
	if (!live && event != "MESSAGE_UPDATE") return;
	const auto guild_id = data.is_object() ? org::text_of(data, "guild_id") : std::nullopt;
	if (guild_id != deps_.guild->id()) return;
	const bool queued = intake_->post([this, data, live] {
		try {
			on_message(data, live);
		} catch (const std::exception&) {
			deps_.log("team discussion message store failed for message " + org::text_of(data, "id").value_or("?"));
		}
	});
	if (!queued && !stopping_) deps_.log("team discussion message dropped (busy)");
}

void DiscussionRuntime::on_message(const Json& data, bool live) {
	if (stopping_) return;
	auto post = discussion::parse_post(data);
	if (!live && (!post || !data.contains("content") || !data.contains("attachments"))) {
		//書き換えの知らせは一部だけのことがあるので、投稿を読み直す
		const auto id = org::text_of(data, "id");
		const auto channel = org::text_of(data, "channel_id");
		if (!id || !channel) return;
		const auto place = collector_->places().find(*channel);
		if (!place) return;
		const auto parent = place->parent_id.value_or("");
		const auto channels = store_.raw().read([&](org::Tx& tx) { return tx.first("SELECT channel_id FROM team_surfaces WHERE channel_id IN (?,?)", {*channel, parent}); });
		if (!channels) return;
		post = discussion::parse_post(deps_.guild->message(*channel, *id));
	}
	if (!post || !post->human || knowledge::is_watch_command(post->content)) return;
	const auto team = collector_->collect(*post);
	if (!team || !live || post->edited_at) return;
	try {
		receive(*post, *team);
	} catch (const std::exception&) {
		deps_.log("team discussion Notion reply admission failed for message " + post->id);
	}
}

void DiscussionRuntime::receive(const discussion::Post& post, const std::string& team_id) {
	if (!answerer_) return;
	answerer_->receive({post.id, post.channel_id, team_id, post.content, post.mentions_bot}, discussion::answer_delivery(*deps_.guild, *collector_, post, team_id, stopping_));
}

void DiscussionRuntime::connected() {
	if (!active()) return;
	{
		const std::lock_guard lock(mutex_);
		if (history_started_ || stopping_) return;
		history_started_ = true;
	}
	history_->post([this] {
		try {
			recover_history();
		} catch (const std::exception&) {
			deps_.log("team discussion history could not be started");
		}
	});
}

void DiscussionRuntime::recover_history() {
	auto teams = store_.teams();
	{
		const std::lock_guard lock(mutex_);
		recovering_ = std::set<std::string>(teams.begin(), teams.end());
	}
	//REST の回数の制限などで読めなかったチームは、間をおいて読み直す。読めるまで判定しない
	for (int attempt = 0; attempt < kHistoryAttempts && !teams.empty(); ++attempt) {
		if (attempt > 0 && !pause(1min)) return;
		std::erase_if(teams, [this](const std::string& team_id) {
			if (stopping_) return true;
			try {
				recover_team(team_id);
				return true;
			} catch (const std::exception&) {
				deps_.log("team discussion history incomplete team=" + team_id);
				return false;
			}
		});
	}
}

void DiscussionRuntime::recover_team(const std::string& team_id) {
	auto posts = collector_->read_history(team_id, shared::now_ms(), [this] { return stopping_.load(); });
	if (stopping_) return;
	{
		const std::lock_guard lock(mutex_);
		recovering_->erase(team_id);
	}
	if (!answerer_ || !store_.owns_team(team_id)) return;
	try {
		if (!discussion::sources_for_team(deps_.config(discussion::kNotionPagesKey), team_id)) return;
		const auto now = shared::now_ms();
		std::erase_if(posts, [now](const discussion::Post& post) { return !discussion::is_recent_post(post.created_at, now); });
		std::stable_sort(posts.begin(), posts.end(), [](const auto& a, const auto& b) { return a.created_at < b.created_at; });
		for (const auto& post : posts) receive(post, team_id);
	} catch (const std::exception&) {
		deps_.log("team discussion reply recovery failed team=" + team_id);
	}
}

} // namespace concordia::app
