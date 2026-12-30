// Domain: knowledge-search
#include "knowledge_search/service.hpp"

#include "shared/iso_time.hpp"
#include "shared/unicode.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

#include <iterator>
#include <utility>

namespace concordia::knowledge_search {

namespace {

constexpr int kAnswerTimeoutMs = 120'000;
constexpr std::int64_t kAnswerWaitMs = 10 * 60'000;
constexpr int kTagTimeoutMs = 60'000;
constexpr std::size_t kTagsPerTick = 3;
constexpr std::size_t kErrorMax = 300;

//生成できなかったときに見せる出典の一覧
std::string source_list(const std::vector<CorpusDoc>& ranked, const std::function<std::string(const std::string&)>& escape) {
	std::vector<std::string> lines;
	for (std::size_t i = 0; i < ranked.size(); ++i) {
		auto line = std::to_string(i + 1) + ". " + escape(ranked[i].doc.title);
		//Slack のリンクの書き方。URL の形でなければ出さない
		if (const auto url = lapilli::url::parse(ranked[i].doc.url.value_or("")); url && url->special && url->href().find('|') == std::string::npos) line += " <" + *ranked[i].doc.url + ">";
		lines.push_back(std::move(line));
	}
	return lapilli::text::js_join(lines, "\n");
}

std::string clip_error(const std::string& message) {
	const auto text = lapilli::text::js_trim(message);
	return shared::from_code_points(std::u32string_view(shared::to_code_points(text.empty() ? "runner_failed" : text)).substr(0, kErrorMax));
}

bool unavailable(const thinking::Reply& reply) { return reply.blocked() || reply.reason == "stopping"; }

} // namespace

//返信の失敗は記録するだけで、送り直さない
void Service::post(std::int64_t id, const ReplyPort& reply, const std::string& text, std::optional<std::int64_t> trial) const {
	try {
		reply.post(text, trial);
	} catch (const std::exception& failure) {
		ports_.log("knowledge search reply failed id=" + std::to_string(id) + ": " + failure.what());
	}
}

void Service::finish(std::int64_t id, const std::string& state, std::size_t hits, const std::optional<std::string>& error) { finish_request(store_, id, state, hits, error, now_sec()); }

void Service::search(const SearchInput& input, const ReplyPort& reply, const SearchDone& done) {
	const auto& query = input.command.query;
	const auto told = [&done](const SearchOutcome& outcome) {
		if (done) done(outcome);
	};
	const auto claimed = claim_request(store_, {input.request_key, input.channel, input.thread, input.user_id, query}, now_sec());
	if (!claimed) return told({"duplicate", {}});
	const auto id = *claimed;
	const auto name = "ナレッジ検索 #" + std::to_string(id);
	const auto shown = ports_.escape(query);
	const auto end = [&](const std::string& state, const std::optional<std::string>& error, const std::string& text) {
		finish(id, state, 0, error);
		post(id, reply, text);
		told({state, text});
	};
	if (input.command.kind == Command::Kind::usage) return end("usage", std::nullopt, kUsage);
	post(id, reply, name + " を受け付けました。「" + shown + "」を Notion とローカルのナレッジベースから探しています。");
	Pending pending{id, query, name, {}, reply, done, {}};
	try {
		auto docs = tagged_corpus(store_);
		std::vector<SearchDoc> targets;
		for (const auto& doc : docs) targets.push_back(doc.doc);
		for (const auto i : rank_documents(query, targets)) pending.ranked.push_back(std::move(docs[i]));
	} catch (const std::exception& error) {
		return end("failed", clip_error(error.what()), name + ": 検索に失敗しました。");
	}
	if (pending.ranked.empty()) return end("no_hits", std::nullopt, name + ": 「" + shown + "」に当たる資料は見つかりませんでした。");
	pending.work.feature = "knowledge-search";
	pending.work.key = std::to_string(id);
	pending.work.role = "sonnet";
	pending.work.prompt = answer_prompt(query, pending.ranked);
	pending.work.schema = answer_schema();
	pending.work.timeout_ms = kAnswerTimeoutMs;
	pending.work.wait_ms = kAnswerWaitMs;
	const std::lock_guard lock(pending_mutex_);
	pending_.push_back(std::move(pending));
}

SearchOutcome Service::answered(const Pending& pending, const thinking::Reply& result) {
	const auto& [id, query, name, ranked, reply, done, work] = pending;
	const auto answer = result.ok() ? parse_answer(result.text, ranked) : std::nullopt;
	if (!answer) {
		const auto text = name + ": まとめの生成に失敗しました。" + result.notice() + "見つかった資料:\n" + source_list(ranked, ports_.escape);
		finish(id, "failed", ranked.size(), result.ok() ? "invalid_answer" : clip_error(result.reason));
		post(id, reply, text);
		return {"failed", text};
	}
	//ボタンを付けて返す前に、押されたときに渡す資料を残す
	save_trial_context(store_, id, trial_context(id, query, *answer, ranked));
	const auto text = "*" + name + ": " + ports_.escape(query) + "*\n" + ports_.escape(answer->summary) + "\n役職別の技術スキル・技術内容と出典 (" + std::to_string(answer->sources.size()) + " 件) は添付の HTML にあります。";
	finish(id, "answered", ranked.size(), std::nullopt);
	post(id, reply, text, id);
	try {
		reply.attach_html("knowledge-search-" + std::to_string(id) + ".html", render_html(query, id, shared::format_iso_ms(now_sec() * 1000), *answer), name);
	} catch (const std::exception& failure) {
		ports_.log("knowledge search attachment failed id=" + std::to_string(id) + ": " + failure.what());
	}
	return {"answered", text};
}

int Service::advance() {
	const std::lock_guard lock(advance_mutex_);
	advance_searches();
	return advance_tags();
}

void Service::advance_searches() {
	std::deque<Pending> waiting;
	{
		const std::lock_guard lock(pending_mutex_);
		waiting.swap(pending_);
	}
	std::deque<Pending> still;
	for (auto& pending : waiting) {
		const auto result = ports_.ask(pending.work);
		if (!result) {
			still.push_back(std::move(pending));
			continue;
		}
		SearchOutcome outcome{"failed", pending.name + ": 検索に失敗しました。"};
		try {
			outcome = answered(pending, *result);
		} catch (const std::exception& error) {
			ports_.log("knowledge search failed id=" + std::to_string(pending.id) + ": " + error.what());
		}
		if (!pending.done) continue;
		//1 件の知らせの失敗で、ほかの検索を落とさない
		try {
			pending.done(outcome);
		} catch (const std::exception& error) {
			ports_.log("knowledge search answer failed id=" + std::to_string(pending.id) + ": " + error.what());
		}
	}
	const std::lock_guard lock(pending_mutex_);
	pending_.insert(pending_.begin(), std::make_move_iterator(still.begin()), std::make_move_iterator(still.end()));
}

void Service::start_tagging() {
	const std::lock_guard lock(advance_mutex_);
	if (!tagging_.empty()) return;
	for (auto& doc : untagged_documents(store_, kTagsPerTick)) tagging_.push_back(std::move(doc));
}

int Service::advance_tags() {
	int tagged = 0;
	while (!tagging_.empty()) {
		const auto& next = tagging_.front();
		thinking::Work work;
		work.feature = "knowledge-search-tag";
		work.key = next.doc.key + ":" + next.body_hash;
		work.role = "haiku";
		work.prompt = tagging_prompt(next);
		work.schema = okf_schema();
		work.timeout_ms = kTagTimeoutMs;
		work.max_tokens = 4000;
		const auto result = ports_.ask(work);
		if (!result) break;
		if (unavailable(*result)) {
			//使えないだけなので、文書の失敗には数えない
			if (!std::exchange(tagging_paused_, true)) ports_.log("knowledge search tagging is waiting: " + result->notice());
			tagging_.clear();
			break;
		}
		tagging_paused_ = false;
		const auto doc = std::move(tagging_.front());
		tagging_.pop_front();
		if (const auto okf = result->ok() ? parse_llm_okf(result->text, doc.doc.title) : std::nullopt) {
			put_tags(store_, doc, *okf, now_sec());
			++tagged;
		} else {
			fail_tags(store_, doc, now_sec());
			ports_.log("knowledge search tagging failed doc=" + doc.doc.key);
		}
	}
	return tagged;
}

std::string Service::trial(std::int64_t request_id, bool authorized) {
	if (!authorized) return "このユーザーにはセッション起動権限がありません。";
	const auto name = "ナレッジ検索 #" + std::to_string(request_id);
	const auto context = trial_context_of(store_, request_id);
	if (!context) return name + " の結果が見つからないため起動できません。";
	try {
		return name + " のナレッジを渡して、連合のタスク台帳に積みました (" + ports_.submit_trial(trial_prompt(*context)) + ")。受け取った Nexus がセッションを起動します。";
	} catch (const std::exception& error) {
		return std::string("セッションの起動に失敗しました: ") + error.what();
	}
}

} // namespace concordia::knowledge_search
