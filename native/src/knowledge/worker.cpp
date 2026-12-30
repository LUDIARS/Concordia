// Domain: knowledge-flow
#include "knowledge/worker.hpp"

#include "discussion/notion_reads.hpp"
#include "shared/iso_time.hpp"
#include "shared/unicode.hpp"

#include <lapilli/text.hpp>

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

namespace concordia::knowledge {

namespace {

constexpr std::int64_t kRetrySec = 30;
//1 段の時間の上限 (TS 版 STAGE_TIMEOUT_MS)
constexpr int kStageTimeoutMs = 15 * 60'000;
constexpr std::size_t kMaxPrior = 8;
constexpr std::int64_t kCheckSec = 60;	//委託した答えを待つ間に、タスクの状態を見直す間隔

//段の失敗。hold ならやり直さずに保留にする
struct StageFailed {
	std::string reason;
	bool hold = false;
};
//Cc を止めている。失敗には数えない
struct Stopping {};
//頼んだ答えがまだ来ていない。次の advance で続ける
struct Waiting {};

std::string text_at(const Json& row, const char* key) { return org::text_of(row, key).value_or(""); }

//記事と同じ本文・同じ URL と、URL の重なりを除いた資料
std::vector<Page> independent_sources(const Page& article, const std::vector<Research>& findings) {
	std::vector<Page> out;
	std::set<std::string> seen;
	for (const auto& finding : findings) {
		for (const auto& source : finding.sources) {
			if (source.hash != article.hash && source.url != article.url && seen.insert(source.url).second) out.push_back(source);
		}
	}
	return out;
}

} // namespace

void Worker::advance() {
	seed_jobs(store_, ports_.clock);
	send_status();
	auto job = std::exchange(waiting_, std::nullopt);
	if (!job) {
		job = next_job();
		if (!job || !runnable(*job)) return;
		shown_.clear();
		check_at_ = now_sec() + kCheckSec;
	} else if (!still_wanted(*job)) {
		return;
	}
	try {
		process(*job);
	} catch (const Stopping&) {
	} catch (const Waiting&) {
		waiting_ = std::move(job);
	}
}

//Actio へまだ送っていない状態の変更を 1 件送る
void Worker::send_status() {
	const auto row = store_.read([&](org::Tx& tx) {
		return tx.first("SELECT article_id,task_ref,sync_status FROM knowledge_flow_jobs WHERE sync_status IS NOT NULL AND task_ref IS NOT NULL AND retry_after<=? ORDER BY retry_after,article_id LIMIT 1", {now_sec()});
	});
	if (!row) return;
	const auto& id = row->at("article_id");
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_jobs SET retry_after=? WHERE article_id=?", {now_sec() + kRetrySec, id}); });
	ports_.tasks.set_status(text_at(*row, "task_ref"), text_at(*row, "sync_status"));
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_jobs SET sync_status=NULL WHERE article_id=? AND sync_status=?", {id, row->at("sync_status")}); });
}

std::optional<Worker::Job> Worker::next_job() {
	return store_.write([&](org::Tx& tx) -> std::optional<Job> {
		const auto row = tx.first("SELECT a.id,a.url,j.task_ref,j.attempts,j.generation FROM knowledge_flow_articles a JOIN knowledge_flow_jobs j ON a.id=j.article_id "
								  "WHERE a.state='open' AND j.sync_status IS NULL AND j.retry_after<=? ORDER BY j.retry_after,a.id LIMIT 1", {now_sec()});
		if (!row) return std::nullopt;
		tx.exec("UPDATE knowledge_flow_jobs SET retry_after=? WHERE article_id=?", {now_sec() + kRetrySec, row->at("id")});
		return Job{row->at("id").get<std::int64_t>(), text_at(*row, "url"), text_at(*row, "task_ref"), row->at("attempts").is_null() ? 0 : row->at("attempts").get<std::int64_t>(), row->at("generation").get<std::int64_t>()};
	});
}

//タスクの状態を見て、進めてよいか
bool Worker::runnable(Job& job) {
	if (job.task_ref.empty()) {
		const bool discord = store_.read([&](org::Tx& tx) { return tx.first("SELECT article_id FROM knowledge_flow_receipts WHERE article_id=? AND duplicate=0 AND channel LIKE 'discord:%'", {job.id}); }).has_value();
		job.task_ref = ports_.tasks.ensure(job.id, job.url, discord ? "Discord" : "Slack").reference;
		store_.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_jobs SET task_ref=? WHERE article_id=?", {job.task_ref, job.id}); });
	}
	const auto status = ports_.tasks.status(job.task_ref);
	if (job.attempts >= kMaxAttempts) {
		//保留中。人がタスクを open に戻したら数え直す
		if (status == "open") store_.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_jobs SET attempts=0,error=NULL WHERE article_id=?", {job.id}); });
		return false;
	}
	if (status == "open") {
		ports_.tasks.set_status(job.task_ref, "delegated");
		return true;
	}
	return status == "delegated" || status == "in_progress";
}

//長く待つ間に、人がタスクを止めていないか
bool Worker::still_wanted(const Job& job) {
	if (!ports_.delegate || now_sec() < check_at_) return true;
	check_at_ = now_sec() + kCheckSec;
	const auto status = ports_.tasks.status(job.task_ref);
	if (status == "delegated" || status == "in_progress") return true;
	ports_.delegate->cancel(asked_.first, asked_.second);
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_jobs SET error=NULL WHERE article_id=?", {job.id}); });
	return false;
}

void Worker::show_waiting(const Job& job, const std::string& step) {
	if (!ports_.delegate) return;
	const auto text = step + " · " + ports_.delegate->waiting_notice(asked_.first, asked_.second);
	if (text == shown_) return;
	store_.write([&](org::Tx& tx) { return tx.exec("UPDATE knowledge_flow_jobs SET error=? WHERE article_id=?", {text, job.id}); });
	shown_ = text;
}

//済んでいればその結果、まだなら run の結果を残して返す
template <class Run>
Json Worker::stage(const Job& job, const std::string& name, Run&& run) {
	if (auto saved = store_.read([&](org::Tx& tx) { return stage_result(tx, job.id, job.generation, name); })) return std::move(*saved);
	Json result = run();
	store_.write([&](org::Tx& tx) {
		save_stage(tx, job.id, job.generation, name, result, ports_.clock.now_ms());
		return true;
	});
	return result;
}

thinking::Reply Worker::ask(const Job& job, const std::string& stage, thinking::Work work) {
	work.key = std::to_string(job.id) + ":" + std::to_string(job.generation) + ":" + stage + ":" + std::to_string(job.attempts);
	work.timeout_ms = kStageTimeoutMs;
	asked_ = {work.feature, work.key};
	auto reply = ports_.ask(work);
	if (!reply) throw Waiting{};
	if (reply->ok()) return std::move(*reply);
	if (reply->reason == "stopping") throw Stopping{};
	//受ける環境がまだ無いだけなら、つながるまで待つ
	if (ports_.delegate && reply->closed()) throw Waiting{};
	throw StageFailed{reply->notice(), reply->blocked()};
}

Page Worker::read_notion(const Job& job, const std::string& page_id) {
	thinking::ReadWork work;
	work.feature = "knowledge-fetch";
	work.key = std::to_string(job.id) + ":" + std::to_string(job.generation) + ":fetch:" + std::to_string(job.attempts);
	work.kind = discussion::kReadPage;
	work.params = discussion::page_params(page_id);
	asked_ = {work.feature, work.key};
	const auto reply = ports_.delegate->read(work);
	if (!reply || reply->closed()) throw Waiting{};
	if (reply->outcome == thinking::Outcome::Unavailable) throw StageFailed{"環境のワーカーが Notion を読めません (連携トークンを確かめてください)", true};
	if (reply->reason == "not_shared") throw StageFailed{"Notion のページを読めません (連携に共有されていないか、URL が違います)"};
	const auto pages = reply->ok() && reply->json ? discussion::parse_pages(*reply->json) : std::nullopt;
	if (!pages || pages->size() != 1 || pages->front().page_id != page_id) throw StageFailed{"Notion のページを読めませんでした"};
	if (pages->front().text.empty()) throw StageFailed{"Notion のページに本文がありません"};
	return titled_page(job.url, pages->front().title, pages->front().text, shared::format_iso_ms(ports_.clock.now_ms()));
}

void Worker::process(const Job& job) {
	const auto now = [&] { return shared::format_iso_ms(ports_.clock.now_ms()); };
	std::string step = "本文の取得（記事 URL・公開範囲を確認）";
	try {
		const auto article = read_page_json(stage(job, "fetch", [&] {
			if (const auto page_id = ports_.delegate ? notion_page_of(job.url) : std::nullopt) return page_json(read_notion(job, *page_id));
			auto fetched = ports_.fetch(job.url);
			if (!fetched.page) throw StageFailed{fetched.reason, fetched.unavailable};
			return page_json(*fetched.page);
		}));
		const bool duplicate = store_.write([&](org::Tx& tx) {
			const auto same = tx.first("SELECT article_id FROM knowledge_flow_jobs WHERE body_hash=? AND article_id<>? ORDER BY article_id LIMIT 1", {article.hash, job.id});
			if (!same) return false;
			tx.exec("UPDATE knowledge_flow_articles SET state='done' WHERE id=?", {job.id});
			tx.exec("UPDATE knowledge_flow_jobs SET sync_status='done',page=? WHERE article_id=?", {lapilli::json::stringify(page_json(article)), job.id});
			clear_stages(tx, job.id);
			notify_article(tx, ports_.clock, job.id, "本文重複 · 元の記事 #" + std::to_string(same->at("article_id").get<std::int64_t>()));
			return true;
		});
		if (duplicate) return;

		std::vector<Research> findings;
		for (std::size_t direction = 0; direction < std::size(kResearchDirections); ++direction) {
			step = std::string("裏付けの検索「") + kResearchDirections[direction] + "」";
			const auto name = "research-" + std::to_string(direction);
			findings.push_back(read_research_json(stage(job, name, [&] {
				const auto reply = ask(job, name, research_request(article, kResearchDirections[direction]));
				const auto found = parse_research(reply.json.value_or(Json()), reply.pages, now());
				if (!found) throw StageFailed{"AI の答えの形が違います"};
				return research_json(*found);
			})));
		}
		const auto evidence = independent_sources(article, findings);
		const auto prior = prior_adoptions(job.id, article);
		Json sources = Json::array();
		for (const auto& page : evidence) sources.push_back(page_json(page));
		Json notes = Json::array();
		Json unavailable = Json::array();
		for (const auto& finding : findings) {
			notes.push_back(finding.notes);
			for (const auto& url : finding.unavailable) {
				if (std::find(unavailable.begin(), unavailable.end(), Json(url)) == unavailable.end()) unavailable.push_back(url);
			}
		}
		step = "評価";
		const auto evaluation = stage(job, "evaluation", [&] {
			const auto reply = ask(job, "evaluation", evaluation_request(Json{{"article", page_json(article)}, {"sources", sources}, {"unavailable", unavailable}, {"previous", prior.items}, {"research", notes}}));
			auto parsed = parse_evaluation(reply.json.value_or(Json()));
			if (!parsed) throw StageFailed{"AI の答えの形が違います"};
			return std::move(*parsed);
		});
		const Json report{{"evaluation", verify_evaluation(evaluation, article, evidence)}, {"evidence", sources}, {"unavailable", unavailable}};
		store_.write([&](org::Tx& tx) {
			tx.exec("UPDATE knowledge_flow_jobs SET body_hash=?,page=?,report=?,error=NULL WHERE article_id=?", {article.hash, lapilli::json::stringify(page_json(article)), lapilli::json::stringify(report), job.id});
			tx.exec("UPDATE knowledge_flow_articles SET state='review' WHERE id=?", {job.id});
			clear_stages(tx, job.id);
			notify_article(tx, ports_.clock, job.id, render_report(job.id, article.title, report) + "\n原記事 " + article.url + "\n過去の採用記事 " + std::to_string(prior.total) + " 件中 " + std::to_string(prior.items.size()) + " 件を比較");
			return true;
		});
	} catch (const Waiting&) {
		show_waiting(job, step);
		throw;
	} catch (const StageFailed& failure) {
		fail(job, step + " · " + failure.reason, failure.hold);
	} catch (const std::exception&) {
		//例外の文は宛先などを含みうるので残さない
		fail(job, step + " · 内部の失敗", false);
	}
}

void Worker::fail(const Job& job, const std::string& why, bool hold) {
	auto reason = why;
	if (reason.ends_with("。")) reason.erase(reason.size() - std::string_view("。").size());
	const bool held = hold || job.attempts + 1 >= kMaxAttempts;
	store_.write([&](org::Tx& tx) {
		tx.exec("UPDATE knowledge_flow_jobs SET attempts=?,error=?,sync_status=? WHERE article_id=?", {held ? kMaxAttempts : job.attempts + 1, reason, held ? Json("blocked") : Json(nullptr), job.id});
		if (held) notify_article(tx, ports_.clock, job.id, "記事 #" + std::to_string(job.id) + " " + job.url + " · " + reason + "。保留にしました。理由を確認し、記事レビューの画面から再分析してください。");
		return true;
	});
}

//同じチャンネルで採用した記事のうち、語の重なりが多い物
Worker::Prior Worker::prior_adoptions(std::int64_t id, const Page& article) {
	const auto related = store_.read([&](org::Tx& tx) {
		return tx.query("SELECT DISTINCT d.article_id,d.document FROM knowledge_flow_decisions d JOIN knowledge_flow_receipts r ON r.article_id=d.article_id "
						"JOIN knowledge_flow_receipts current ON current.team=r.team AND current.channel=r.channel AND current.duplicate=0 "
						"WHERE current.article_id=? AND d.action IN ('adopt','skill') ORDER BY d.article_id DESC", {id});
	});
	const auto terms = comparison_terms(article.title + " " + lapilli::text::js_slice(article.text, 0, 1000));
	std::vector<std::pair<std::size_t, const Json*>> ranked;
	for (const auto& item : related) {
		const auto document = shared::unicode_lower(text_at(item, "document"));
		const auto score = static_cast<std::size_t>(std::count_if(terms.begin(), terms.end(), [&](const std::string& term) { return document.find(term) != std::string::npos; }));
		if (score > 0) ranked.emplace_back(score, &item);
	}
	std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
	Prior out;
	out.total = related.size();
	for (std::size_t i = 0; i < ranked.size() && i < kMaxPrior; ++i) out.items.push_back(*ranked[i].second);
	return out;
}

} // namespace concordia::knowledge
