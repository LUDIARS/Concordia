// Domain: team-discussion-conversation
// @spec チーム相談のファシリテーション / Notion の資料を参照する返信
#include "discussion/answerer.hpp"

#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::discussion {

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
	const auto finish = [this, item](Item::State state) {
		{
			const std::lock_guard lock(mutex_);
			item->state = state;
		}
		ports_.wake();
	};
	const bool queued = ports_.post([this, item, finish] {
		prepare(*item);
		finish(item->content.empty() ? Item::State::done : Item::State::ready);
	});
	if (queued) return;
	finish(Item::State::done);
	warn(*item, "admission");
}

void Answerer::prepare(Item& item) {
	const auto& post = item.post;
	std::string stage = "admission";
	try {
		//同じ投稿を 2 度は受け付けない
		if (stopping_ || !store_.reserve_answer(post)) return;
		stage = "classification";
		const auto classified = ports_.run(question_prompt(post.text, post.mentions_bot), std::nullopt);
		if (!still_eligible(item)) return;
		const auto question = parse_question(classified.text, classified.ok);
		if (question.kind != Question::Kind::ask) {
			if (question.kind == Question::Kind::invalid) warn(item, stage);
			return;
		}
		stage = "Notion read";
		auto material = ports_.read_notion(item.sources, post.text, [&] { return still_eligible(item); });
		if (!still_eligible(item)) return;
		if (!item.sources.local_notion_root_page_ids.empty() || item.sources.include_knowledge_flow) {
			try {
				for (auto& page : ports_.read_local(item.sources, post.text)) material.push_back(std::move(page));
			} catch (const std::exception&) {
				warn(item, "local knowledge read");
			}
		}
		stage = "generation";
		const auto generated = ports_.run(answer_prompt(post.text, material, question.audience), answer_schema());
		if (!still_eligible(item)) return;
		const auto answer = generated.ok ? compose_answer(generated.text, material, question.audience) : Answer{};
		if (answer.kind == Answer::Kind::invalid) warn(item, stage);
		if (answer.kind != Answer::Kind::reply) return;
		try {
			item.delivery.react("🤖");
		} catch (const std::exception&) {
			warn(item, "reaction");
		}
		item.content = answer.content;
	} catch (const std::exception&) {
		if (!stopping_) warn(item, stage);
	}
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
