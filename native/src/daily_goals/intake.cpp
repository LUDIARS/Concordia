// Domain: daily-goal-run
// 投稿を読んで、登録・下書き・目標なしにする (TS 版 src/daily-goal-run/post-intake.ts)。
#include "daily_goals/service.hpp"

#include "daily_goals/texts.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/text.hpp>

#include <algorithm>

namespace concordia::daily_goals {

namespace {

using lapilli::text::js_trim;

std::string reading_key(const std::string& draft_id, const std::string& text) { return draft_id + ":" + lapilli::crypto::sha256_hex(text); }

//投稿から決まる ID。同じ投稿なら同じ
std::string post_key(const std::string& prefix, const std::string& guild_id, const std::string& suffix) {
	return lapilli::crypto::sha256_hex(prefix + ":" + guild_id + ":" + suffix).substr(0, 24);
}

IntakeResult reply(std::string text) {
	IntakeResult out;
	out.kind = IntakeResult::Kind::reply;
	out.reply = std::move(text);
	return out;
}

} // namespace

IntakeResult Service::post(const std::string& text, const std::string& message_id, const Actor& actor, std::int64_t now) {
	const std::lock_guard lock(intake_mutex_);
	if (actor.is_bot || actor.is_webhook || js_trim(text).empty() || drafts.by_source(message_id)) return {};
	if (const auto refused = refuse_confirmer(actor, {})) return reply(*refused);
	const auto date = business_date_of(now, ports_.config().boundary);
	if (is_no_goal_post(text)) return reply(days.record_no_goal(date, actor.user_id, now) ? no_goal_reply(date) : date + " は既に「目標なし」として記録済みです。");
	days.ensure(date, now);
	Draft draft;
	draft.id = post_key("draft", actor.guild_id, message_id);
	draft.business_date = date;
	draft.source_message_id = message_id;
	draft.author_user_id = actor.user_id;
	draft.guild_id = actor.guild_id;
	draft.channel_id = actor.channel_id;
	draft.text_parts = {text};
	draft.created_at = now;
	draft = drafts.create(draft);
	return read(draft, draft.text_parts, actor, now);
}

IntakeResult Service::thread_reply(const std::string& thread_id, const std::string& text, const Actor& actor, std::int64_t now) {
	const std::lock_guard lock(intake_mutex_);
	const auto draft = drafts.by_thread(thread_id);
	//元の投稿者の返信だけを補足として読む
	if (!draft || draft->status != "open" || draft->author_user_id != actor.user_id || js_trim(text).empty()) return {};
	auto parts = draft->text_parts;
	parts.push_back(text);
	return read(*draft, parts, actor, now);
}

IntakeResult Service::edited(const std::string& text, const std::string& message_id, const Actor& actor, std::int64_t now) {
	const std::lock_guard lock(intake_mutex_);
	const auto draft = drafts.by_source(message_id);
	//登録したゴールは書き換えない
	if (!draft || draft->status != "open" || draft->author_user_id != actor.user_id) return {};
	auto parts = draft->text_parts;
	if (parts.empty()) parts.emplace_back();
	if (parts.front() == text) return {};
	parts.front() = text;
	return read(*draft, parts, actor, now);
}

//書式で足りない項目があり、自由な文も混じるときだけ、全文を AI に読ませる
std::optional<ExtractionResult> Service::extract(const Draft& draft, const std::vector<std::string>& parts, const std::string& text) {
	if (is_structured_post(text)) {
		auto structured = parse_structured_post(text);
		const bool complete = structured.project && structured.goal_text && !structured.acceptance.empty();
		if (complete || std::all_of(parts.begin(), parts.end(), is_structured_post)) return ExtractionResult{std::move(structured), ""};
	}
	return ports_.extract(reading_key(draft.id, text), text);
}

IntakeResult Service::resume(const Reading& reading) {
	const std::lock_guard lock(intake_mutex_);
	//委託しているときは、待つ間に締切が過ぎることがある
	return read(reading.draft, reading.parts, reading.actor, ports_.delegate ? clock_.now_ms() : reading.now);
}

void Service::abandon(const Reading& reading) {
	if (ports_.delegate) ports_.delegate->cancel(kReadingFeature, reading_key(reading.draft.id, lapilli::text::js_join(reading.parts, "\n\n")));
}

std::string Service::waiting_reply(const Reading& reading) {
	const auto key = reading_key(reading.draft.id, lapilli::text::js_join(reading.parts, "\n\n"));
	return reading_wait_reply(ports_.delegate ? ports_.delegate->waiting_notice(kReadingFeature, key) : "");
}

IntakeResult Service::read(const Draft& draft, const std::vector<std::string>& parts, const Actor& actor, std::int64_t now) {
	const auto boundary = ports_.config().boundary;
	const auto thread = [&draft](std::string text, std::optional<std::string> goal_id = std::nullopt) {
		return IntakeResult{IntakeResult::Kind::thread, std::move(text), draft.id, draft.thread_id, std::move(goal_id), std::nullopt};
	};
	const auto text = lapilli::text::js_join(parts, "\n\n");
	if (is_past_deadline(draft.business_date, now, boundary)) {
		if (ports_.delegate) ports_.delegate->cancel(kReadingFeature, reading_key(draft.id, text));
		drafts.expire_on(draft.business_date, now);
		return thread(draft.business_date + " の締切を過ぎたため、この下書きは登録しません。新しく投稿してください。");
	}
	const auto extraction = extract(draft, parts, text);
	if (!extraction) {
		//待つ間に届いた補足が、ここまでの本文に続けて読めるようにする
		auto kept = draft;
		if (ports_.delegate && kept.text_parts != parts) {
			drafts.save_parts(draft.id, parts, now);
			kept.text_parts = parts;
		}
		IntakeResult waiting;
		waiting.kind = IntakeResult::Kind::waiting;
		waiting.draft_id = draft.id;
		waiting.thread_id = draft.thread_id;
		waiting.reading = Reading{std::move(kept), parts, actor, now};
		return waiting;
	}
	if (!extraction->extracted) {
		const std::vector<std::string> all = {"project", "goal", "acceptance"};
		drafts.save_reading(draft.id, parts, std::nullopt, all, now);
		return thread(draft_reply({std::nullopt, std::nullopt, all, extraction->error}));
	}
	const auto extracted = guard_extraction(text, *extraction->extracted).extracted;
	const auto resolved = extracted.project ? ports_.project(*extracted.project) : std::nullopt;
	const auto decision = evaluate_draft(extracted, resolved);
	drafts.save_reading(draft.id, parts, extracted, decision.missing, now);
	if (!decision.goal) return thread(draft_reply({extracted, resolved ? std::optional(resolved->project) : std::nullopt, decision.missing, std::nullopt}));
	const auto capped = cap_permissions(actor, decision.goal->permissions);
	if (const auto refused = refuse_confirmer(actor, capped.permissions)) return thread(*refused);
	const auto goal = register_goal(*decision.goal, capped.permissions, draft, actor, now);
	drafts.mark_registered(draft.id, goal.id, now);
	return thread(registered_reply(goal, capped.dropped, describe_deadline(goal.date, boundary), is_near_deadline(goal.date, now, boundary)), goal.id);
}

Goal Service::register_goal(const CompleteGoal& source, const Permissions& permissions, const Draft& draft, const Actor& actor, std::int64_t now) {
	Goal goal;
	goal.id = post_key("discord", actor.guild_id, "post:" + draft.source_message_id);
	goal.date = draft.business_date;
	goal.project = source.project;
	goal.repo_path = source.repo_path;
	goal.goal_text = source.goal_text;
	goal.acceptance = source.acceptance;
	goal.task_ids = source.task_ids;
	goal.permissions = permissions;
	goal.confirmed_by = {actor.user_id, actor.guild_id, actor.channel_id, draft.source_message_id};
	goal.confirmed_at = now;
	goal.source_message_id = draft.source_message_id;
	goal.created_at = now;
	auto [saved, created] = goals.create(goal);
	if (created) touch(saved.id, "<@" + actor.user_id + "> の投稿でゴールを登録しました。1 時間ごとに進み具合を確認します");
	return std::move(saved);
}

} // namespace concordia::daily_goals
