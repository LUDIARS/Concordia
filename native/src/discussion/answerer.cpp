// Domain: team-discussion-conversation
// @spec チーム相談のファシリテーション / Notion の資料を参照する返信
#include "discussion/answerer.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::discussion {

namespace {

constexpr std::chrono::milliseconds kAskEvery{1000};	//頼んだ答えを見に行く間隔

} // namespace

void Answerer::warn(const Item& item, const std::string& stage) const { ports_.warn("team discussion Notion reply " + stage + " failed for message " + item.post.id); }

bool Answerer::still_eligible(const Item& item) const {
	return !stopping_ && ports_.owns_team(item.post.team_id) && ports_.sources_for_team(item.post.team_id) == item.sources;
}

void Answerer::receive(const QuestionPost& post, AnswerDelivery delivery) {
	if (stopping_ || lapilli::text::js_trim(post.text).empty() || !ports_.owns_team(post.team_id)) return;
	auto sources = ports_.sources_for_team(post.team_id);
	if (!sources) return;
	const auto item = std::make_shared<Item>();
	item->post = post;
	item->delivery = std::move(delivery);
	item->sources = std::move(*sources);
	{
		const std::lock_guard lock(mutex_);
		channels_[post.channel_id].push_back(item);
	}
	if (enqueue(item)) return;
	settle(*item, Item::State::done);
	warn(*item, "admission");
}

void Answerer::settle(Item& item, Item::State state) {
	{
		const std::lock_guard lock(mutex_);
		item.state = state;
		if (item.polled && state == Item::State::asking) return;
	}
	ports_.wake();
}

bool Answerer::enqueue(const std::shared_ptr<Item>& item) {
	return ports_.post([this, item] {
		std::string stage;
		auto state = Item::State::done;
		try {
			state = prepare(*item, stage);
		} catch (const std::exception&) {
			if (!stopping_) warn(*item, stage);
		}
		settle(*item, state);
	});
}

bool Answerer::resume_asking() {
	std::vector<std::shared_ptr<Item>> asking;
	bool waiting = false;
	{
		const std::lock_guard lock(mutex_);
		for (const auto& [name, queue] : channels_) {
			for (const auto& item : queue) {
				waiting = waiting || (item->polled && item->state == Item::State::working);
				if (item->state != Item::State::asking) continue;
				item->state = Item::State::working;
				item->polled = true;
				asking.push_back(item);
			}
		}
	}
	for (const auto& item : asking) {
		if (!enqueue(item)) settle(*item, Item::State::asking);
	}
	return waiting || !asking.empty();
}

Answerer::Item::State Answerer::prepare(Item& item, std::string& stage) {
	using State = Item::State;
	using Step = Item::Step;
	const auto& post = item.post;
	if (item.step == Step::admit) {
		stage = "admission";
		//同じ投稿を 2 度は受け付けない
		if (stopping_ || !store_.reserve_answer(post)) return State::done;
		item.prompt = question_prompt(post.text, post.mentions_bot);
		item.step = Step::classify;
	}
	if (item.step == Step::classify) {
		stage = "classification";
		const auto result = ports_.run("question:" + post.id, item.prompt, std::nullopt);
		if (!result) return State::asking;
		if (!still_eligible(item) || !gather(item, *result, stage)) return State::done;
		item.step = Step::generate;
	}
	stage = "generation";
	const auto result = ports_.run("answer:" + post.id, item.prompt, answer_schema());
	if (!result) return State::asking;
	if (still_eligible(item)) compose(item, *result, stage);
	return item.content.empty() ? State::done : State::ready;
}

bool Answerer::gather(Item& item, const RunResult& result, std::string& stage) {
	const auto& post = item.post;
	const auto question = parse_question(result.text, result.ok);
	if (question.kind != Question::Kind::ask) {
		if (question.kind == Question::Kind::invalid) warn(item, stage);
		return false;
	}
	stage = "Notion read";
	item.material = ports_.read_notion(item.sources, post.text, [&] { return still_eligible(item); });
	if (!still_eligible(item)) return false;
	if (!item.sources.local_notion_root_page_ids.empty() || item.sources.include_knowledge_flow) {
		try {
			for (auto& page : ports_.read_local(item.sources, post.text)) item.material.push_back(std::move(page));
		} catch (const std::exception&) {
			warn(item, "local knowledge read");
		}
	}
	item.audience = question.audience;
	item.prompt = answer_prompt(post.text, item.material, item.audience);
	return true;
}

void Answerer::compose(Item& item, const RunResult& result, const std::string& stage) {
	const auto answer = result.ok ? compose_answer(result.text, item.material, item.audience) : Answer{};
	if (answer.kind == Answer::Kind::invalid) warn(item, stage);
	if (answer.kind != Answer::Kind::reply) return;
	try {
		item.delivery.react("🤖");
	} catch (const std::exception&) {
		warn(item, "reaction");
	}
	item.content = answer.content;
}

std::int64_t Answerer::send(Item& item) {
	const auto& post = item.post;
	std::string stage = "send cooldown";
	try {
		while (still_eligible(item)) {
			stage = "send cooldown";
			if (const auto delay = store_.send_delay(post.channel_id, ports_.now()); delay > 0) return delay;
			stage = "source verification";
			if (!item.delivery.recheck() || !still_eligible(item)) return 0;
			stage = "send reservation";
			if (!store_.begin_send(post, ports_.now())) {
				if (store_.send_delay(post.channel_id, ports_.now()) > 0) continue;
				return 0;
			}
			stage = "delivery or receipt (outcome unknown)";
			store_.confirm_answer(post.id, item.delivery.reply(item.content));
			return 0;
		}
	} catch (const std::exception&) {
		if (!stopping_ || stage.starts_with("delivery")) warn(item, stage);
	}
	return 0;
}

std::optional<std::chrono::milliseconds> Answerer::pump() {
	std::optional<std::chrono::milliseconds> next;
	if (!stopping_ && resume_asking()) next = kAskEvery;
	std::vector<std::string> names;
	{
		const std::lock_guard lock(mutex_);
		for (const auto& [name, queue] : channels_) names.push_back(name);
	}
	for (const auto& name : names) {
		while (!stopping_) {
			std::shared_ptr<Item> item;
			{
				const std::lock_guard lock(mutex_);
				auto& queue = channels_[name];
				while (!queue.empty() && queue.front()->state == Item::State::done) queue.pop_front();
				if (queue.empty()) channels_.erase(name);
				else if (queue.front()->state == Item::State::ready) item = queue.front();
			}
			if (!item) break;
			if (const auto delay = send(*item); delay > 0) {
				const std::chrono::milliseconds wait(delay);
				next = next ? std::min(*next, wait) : wait;
				break;
			}
			const std::lock_guard lock(mutex_);
			item->state = Item::State::done;
		}
	}
	return next;
}

} // namespace concordia::discussion
