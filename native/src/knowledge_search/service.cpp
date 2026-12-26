// Domain: knowledge-search
#include "knowledge_search/service.hpp"

#include "shared/iso_time.hpp"
#include "shared/unicode.hpp"

#include <lapilli/text.hpp>
#include <lapilli/url.hpp>

namespace concordia::knowledge_search {

namespace {

constexpr int kAnswerTimeoutMs = 120'000;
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

bool unavailable(const ai::Reply& reply) { return reply.outcome == ai::Outcome::NoKey || reply.outcome == ai::Outcome::BudgetRefused || reply.reason == "stopping"; }

} // namespace

SearchOutcome Service::search(const SearchInput& input, const ReplyPort& reply) {
	const auto& query = input.command.query;
	const auto claimed = claim_request(store_, {input.request_key, input.channel, input.thread, input.user_id, query}, now_sec());
	if (!claimed) return {"duplicate", {}};
	const auto id = *claimed;
	const auto name = "ナレッジ検索 #" + std::to_string(id);
	const auto shown = ports_.escape(query);
	const auto done = [&](const std::string& state, std::size_t hits, const std::optional<std::string>& error, std::string text, std::optional<std::int64_t> trial = std::nullopt) -> SearchOutcome {
		finish_request(store_, id, state, hits, error, now_sec());
		try {
			reply.post(text, trial);
		} catch (const std::exception& failure) {
			ports_.log("knowledge search reply failed id=" + std::to_string(id) + ": " + failure.what());
		}
		return {state, std::move(text)};
	};
	if (input.command.kind == Command::Kind::usage) return done("usage", 0, std::nullopt, kUsage);
	try {
		reply.post(name + " を受け付けました。「" + shown + "」を Notion とローカルのナレッジベースから探しています。", std::nullopt);
	} catch (const std::exception& failure) {
		ports_.log("knowledge search reply failed id=" + std::to_string(id) + ": " + failure.what());
	}
	std::vector<CorpusDoc> ranked;
	try {
		auto docs = tagged_corpus(store_);
		std::vector<SearchDoc> targets;
		for (const auto& doc : docs) targets.push_back(doc.doc);
		for (const auto i : rank_documents(query, targets)) ranked.push_back(std::move(docs[i]));
	} catch (const std::exception& error) {
		return done("failed", 0, clip_error(error.what()), name + ": 検索に失敗しました。");
	}
	if (ranked.empty()) return done("no_hits", 0, std::nullopt, name + ": 「" + shown + "」に当たる資料は見つかりませんでした。");

	ai::Request request;
	request.feature = "knowledge-search";
	request.role = "sonnet";
	request.prompt = answer_prompt(query, ranked);
	request.schema = answer_schema();
	request.timeout_ms = kAnswerTimeoutMs;
	const auto result = ports_.ask(request);
	const auto answer = result.ok() ? parse_answer(result.text, ranked) : std::nullopt;
	if (!answer) {
		return done("failed", ranked.size(), result.ok() ? "invalid_answer" : clip_error(result.reason),
			name + ": まとめの生成に失敗しました。" + result.notice() + "見つかった資料:\n" + source_list(ranked, ports_.escape));
	}
	//ボタンを付けて返す前に、押されたときに渡す資料を残す
	save_trial_context(store_, id, trial_context(id, query, *answer, ranked));
	auto out = done("answered", ranked.size(), std::nullopt,
		"*" + name + ": " + shown + "*\n" + ports_.escape(answer->summary) + "\n役職別の技術スキル・技術内容と出典 (" + std::to_string(answer->sources.size()) + " 件) は添付の HTML にあります。", id);
	try {
		reply.attach_html("knowledge-search-" + std::to_string(id) + ".html", render_html(query, id, shared::format_iso_ms(now_sec() * 1000), *answer), name);
	} catch (const std::exception& failure) {
		ports_.log("knowledge search attachment failed id=" + std::to_string(id) + ": " + failure.what());
	}
	return out;
}

int Service::tag_next() {
	if (tagging_.exchange(true)) return 0;
	struct Guard {
		std::atomic<bool>& flag;
		~Guard() { flag = false; }
	} guard{tagging_};
	int tagged = 0;
	for (const auto& doc : untagged_documents(store_, kTagsPerTick)) {
		ai::Request request;
		request.feature = "knowledge-search-tag";
		request.role = "haiku";
		request.prompt = tagging_prompt(doc);
		request.schema = okf_schema();
		request.timeout_ms = kTagTimeoutMs;
		request.max_tokens = 4000;
		const auto result = ports_.ask(request);
		if (unavailable(result)) {
			//使えないだけなので、文書の失敗には数えない
			if (!tagging_paused_.exchange(true)) ports_.log("knowledge search tagging is waiting: " + result.notice());
			break;
		}
		tagging_paused_ = false;
		if (const auto okf = result.ok() ? parse_llm_okf(result.text, doc.doc.title) : std::nullopt) {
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
