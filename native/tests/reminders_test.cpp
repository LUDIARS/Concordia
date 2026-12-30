// Domain: control-cards
// 管制カードの催促 (TS 版 policies.test.ts / use-cases.test.ts の催促の場合) と Discord の REST の送り手 (計画の決定 28)
#include "control_cards/reminder.hpp"
#include "control_cards/schema.hpp"
#include "notify/discord_rest.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

#include <map>
#include <stdexcept>

using namespace concordia;
using namespace concordia::control_cards;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using lapilli::json::Json;

namespace {

constexpr std::int64_t kNow = 1765700000000;
constexpr const char* kUserId = "123456789012345678";
constexpr const char* kChannel = "234567890123456789";

ControlCardRepository fresh_repo() {
	lapilli::sqlite::OpenOptions options;
	options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", options);
	ensure_schema(db);
	return ControlCardRepository(std::move(db));
}

ControlCard card(std::optional<std::int64_t> remind_at = kNow - 1) {
	ControlCard c;
	c.id = "a";
	c.summary = "要約";
	c.state = CardState::open;
	c.remind_at = remind_at;
	c.raised_at = kNow;
	return c;
}

CardSourceItem item(const std::string& key, std::optional<std::string> owner = std::nullopt) {
	CardSourceItem i;
	i.source_kind = "hub:actio";
	i.source_key = key;
	i.summary = "見てほしい";
	i.raised_at = kNow;
	i.owner_user_id = std::move(owner);
	return i;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

} // namespace

LAPILLI_TEST("催促の判定: 期限を過ぎたら出し、30 分あけ、深夜帯は出さない (TS 版と同じ)") {
	const auto due = card();
	LAPILLI_CHECK(decide_reminder(due, std::nullopt, kNow, false) == ReminderDecision::send);
	LAPILLI_CHECK(decide_reminder(due, kNow - kReminderMinIntervalMs + 1, kNow, false) == ReminderDecision::too_soon);
	LAPILLI_CHECK(decide_reminder(due, kNow - kReminderMinIntervalMs, kNow, false) == ReminderDecision::send);
	LAPILLI_CHECK(decide_reminder(due, std::nullopt, kNow, true) == ReminderDecision::quiet_hours);
	LAPILLI_CHECK(decide_reminder(card(kNow + 1), std::nullopt, kNow, false) == ReminderDecision::not_due);
	//起動の提案を写したカードは個別に催促しない (TS 版 0c80000d3。閉じたカードは closed が先)
	for (const auto* kind : {"owner-task", "kaizen-proposal", "agent-proposal"}) {
		auto proposal = due;
		proposal.source_kind = kind;
		LAPILLI_CHECK(decide_reminder(proposal, std::nullopt, kNow, false) == ReminderDecision::proposal_card);
		LAPILLI_CHECK_EQ(std::string(reminder_decision_name(decide_reminder(proposal, std::nullopt, kNow, true))), std::string("proposal_card"));
	}
	LAPILLI_CHECK(!is_proposal_card_source("human-command"));
	LAPILLI_CHECK(decide_reminder(card(std::nullopt), std::nullopt, kNow, false) == ReminderDecision::not_due);
	auto closed = due;
	closed.state = CardState::closed;
	LAPILLI_CHECK(decide_reminder(closed, std::nullopt, kNow, false) == ReminderDecision::closed);
	LAPILLI_CHECK_EQ(next_remind_at(kNow), kNow + kDefaultRemindAfterMs);
}

LAPILLI_TEST("催促の文面: 担当者の ID だけをメンション先にし、本文のメンションは無効にする") {
	LAPILLI_CHECK_EQ(*reminder_mention(std::string(kUserId)), std::string(kUserId));
	LAPILLI_CHECK(!reminder_mention(std::string("neco")));
	LAPILLI_CHECK(!reminder_mention(std::nullopt));
	const auto neutral = neutralize_mentions("@everyone <@123> <@&456> <@!789> @HERE");
	LAPILLI_CHECK(!contains(neutral, "@everyone"));
	LAPILLI_CHECK(!contains(neutral, "<@123>"));
	LAPILLI_CHECK(!contains(neutral, "<@&456>"));
	LAPILLI_CHECK(!contains(neutral, "<@!789>"));
	LAPILLI_CHECK(!contains(neutral, "@HERE"));
	auto c = card();
	c.reminder_text = "@everyone 確認して <@999>";
	c.assignee = "neco";
	c.project = "LUD";
	c.link = "https://example.test/c";
	const auto text = render_reminder(c, kNow, kNow - 2 * 3'600'000);
	LAPILLI_CHECK(contains(text, "2 時間経過、LUD)"));
	LAPILLI_CHECK(contains(text, "担当: neco"));
	LAPILLI_CHECK(contains(text, "回答先: https://example.test/c"));
	LAPILLI_CHECK(!contains(text, "@everyone"));
	LAPILLI_CHECK(!contains(text, "<@999>"));
	c.assignee = kUserId;
	LAPILLI_CHECK(!contains(render_reminder(c, kNow, kNow), "担当:"));
}

LAPILLI_TEST("催促を回す: 送れたら記録して 24 時間後に入れ直し、送れなければ記録しない") {
	auto repo = fresh_repo();
	repo.open("card-1", item("k1"), kNow);
	repo.open("card-2", item("k2", std::string("user-a")), kNow);
	std::int64_t now = kNow + kDefaultRemindAfterMs;
	std::vector<std::string> delivered;
	bool fail = false;
	std::vector<std::string> warnings;
	const ReminderPorts ports{repo,
		[&](const ReminderInput& input) -> std::optional<std::string> {
			if (fail) throw std::runtime_error("boom");
			if (input.card.owner_user_id) return std::nullopt;
			delivered.push_back(input.card.id);
			return std::string("control-channel");
		},
		[&now] { return now; }, [](std::int64_t) { return false; }, [&warnings](const std::string& m) { warnings.push_back(m); }};
	const auto sent = run_reminders(ports);
	LAPILLI_CHECK_EQ(sent.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(delivered.at(0), std::string("card-1"));
	LAPILLI_CHECK_EQ(repo.reminder_count("card-1"), std::size_t{1});
	LAPILLI_CHECK_EQ(*repo.find("card-1")->remind_at, now + kDefaultRemindAfterMs);
	//持ち主付きのカードは届け先が断ったので、記録も予定の入れ直しもしない
	LAPILLI_CHECK_EQ(repo.reminder_count("card-2"), std::size_t{0});
	LAPILLI_CHECK_EQ(*repo.find("card-2")->remind_at, kNow + kDefaultRemindAfterMs);
	//予定前はもう出さない
	LAPILLI_CHECK(run_reminders(ports).empty());
	//例外は捕まえて記録しない
	now += kDefaultRemindAfterMs;
	fail = true;
	LAPILLI_CHECK(run_reminders(ports).empty());
	LAPILLI_CHECK_EQ(warnings.size(), std::size_t{2});	//2 枚とも届け先で失敗した
	LAPILLI_CHECK_EQ(repo.reminder_count("card-1"), std::size_t{1});
	//深夜帯は出さない
	fail = false;
	const ReminderPorts quiet{repo, ports.deliver, ports.now, [](std::int64_t) { return true; }, ports.warn};
	LAPILLI_CHECK(run_reminders(quiet).empty());
	LAPILLI_CHECK_EQ(run_reminders(ports).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(*repo.last_reminder_at("card-1"), now);
}

LAPILLI_TEST("Discord の送り手: トークンはヘッダーだけ、メンションは指定した 1 人だけ") {
	std::vector<ClientRequest> requests;
	notify::DiscordRest rest({"https://discord.test/api/v10", "secret-token"}, [&requests](const ClientRequest& r) {
		requests.push_back(r);
		ClientResponse response;
		response.status = 200;
		response.body = "{}";
		return response;
	});
	const auto sent = rest.send_message(kChannel, "@everyone 見て\n2 行目");
	LAPILLI_CHECK(sent.ok);
	LAPILLI_CHECK_EQ(requests.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(requests[0].url, std::string("https://discord.test/api/v10/channels/") + kChannel + "/messages");
	LAPILLI_CHECK_EQ(*lapilli::http::header_value(requests[0].headers, "authorization"), std::string("Bot secret-token"));
	const auto body = lapilli::json::parse(requests[0].body);
	LAPILLI_CHECK(body["allowed_mentions"]["parse"].empty());
	LAPILLI_CHECK(!body["allowed_mentions"].contains("users"));
	LAPILLI_CHECK_EQ(body["content"].get<std::string>(), std::string("@everyone 見て\n2 行目"));
	LAPILLI_CHECK(!contains(requests[0].body, "secret-token"));
	rest.send_message(kChannel, "x", std::string(kUserId));
	const auto mention = lapilli::json::parse(requests[1].body);
	LAPILLI_CHECK_EQ(mention["allowed_mentions"]["users"][0].get<std::string>(), std::string(kUserId));
	LAPILLI_CHECK_EQ(mention["content"].get<std::string>(), std::string("<@") + kUserId + "> x");
	//2000 文字に詰める
	rest.send_message(kChannel, std::string(2100, 'a'));
	const auto clipped = lapilli::json::parse(requests[2].body)["content"].get<std::string>();
	LAPILLI_CHECK_EQ(clipped.size(), std::size_t{1999 + 3});
	//形の違う ID・トークン無しは送らない
	LAPILLI_CHECK(!rest.send_message("general", "x").ok);
	LAPILLI_CHECK(!rest.send_message(kChannel, "x", std::string("neco")).ok);
	LAPILLI_CHECK_EQ(requests.size(), std::size_t{3});
	notify::DiscordRest no_token({"https://discord.test/api/v10", ""});
	LAPILLI_CHECK(!no_token.send_message(kChannel, "x").ok);
}

LAPILLI_TEST("Discord の送り手: 429 は短ければ 1 回だけ待って送り直し、それ以外の失敗は理由を返す") {
	int calls = 0;
	std::vector<std::int64_t> slept;
	std::vector<int> statuses = {429, 200};
	notify::DiscordRest rest({"https://discord.test/api/v10", "t"},
		[&](const ClientRequest&) {
			ClientResponse r;
			r.status = statuses.at(static_cast<std::size_t>(calls++));
			r.body = r.status == 429 ? R"({"retry_after":0.25})" : "{}";
			return r;
		},
		[&slept](std::chrono::milliseconds d) { slept.push_back(d.count()); });
	LAPILLI_CHECK(rest.send_message(kChannel, "x").ok);
	LAPILLI_CHECK_EQ(slept.at(0), std::int64_t{250});
	calls = 0;
	statuses = {429};
	notify::DiscordRest long_wait({"https://discord.test/api/v10", "t"},
		[&](const ClientRequest&) {
			ClientResponse r;
			r.status = 429;
			r.body = R"({"retry_after":30})";
			++calls;
			return r;
		},
		[&slept](std::chrono::milliseconds d) { slept.push_back(d.count()); });
	const auto refused = long_wait.send_message(kChannel, "x");
	LAPILLI_CHECK(!refused.ok);
	LAPILLI_CHECK_EQ(refused.status, 429);
	LAPILLI_CHECK_EQ(calls, 1);
	notify::DiscordRest forbidden({"https://discord.test/api/v10", "t"}, [](const ClientRequest&) {
		ClientResponse r;
		r.status = 403;
		r.body = R"({"message":"Missing Access"})";
		return r;
	});
	const auto denied = forbidden.send_message(kChannel, "x");
	LAPILLI_CHECK_EQ(denied.error, std::string("discord responded 403"));
	notify::DiscordRest unreachable({"https://discord.test/api/v10", "t"}, [](const ClientRequest&) -> ClientResponse {
		throw lapilli::http::FetchError(lapilli::http::FetchErrorKind::connect, "x");
	});
	LAPILLI_CHECK(contains(unreachable.send_message(kChannel, "x").error, "connect"));
}

LAPILLI_TEST("Discord の設定: 1 のときだけ読み、トークンと管制チャンネルが要る") {
	std::map<std::string, std::string> values;
	const auto env = [&values](const char* name) -> std::optional<std::string> {
		const auto it = values.find(name);
		return it == values.end() ? std::nullopt : std::optional<std::string>(it->second);
	};
	LAPILLI_CHECK(!notify::read_discord_notify_env(env));
	values["CONCORDIA_DISCORD_ENABLED"] = "1";
	bool threw = false;
	try {
		notify::read_discord_notify_env(env);
	} catch (const std::invalid_argument&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	values["CONCORDIA_DISCORD_TOKEN"] = " tok ";
	values["CONCORDIA_DISCORD_CONTROL_CHANNEL_ID"] = kChannel;
	const auto config = notify::read_discord_notify_env(env);
	LAPILLI_CHECK_EQ(config->rest.token, std::string("tok"));
	LAPILLI_CHECK_EQ(config->rest.api_base, std::string("https://discord.com/api/v10"));
	values["CONCORDIA_DISCORD_API_BASE"] = "http://evil.test";
	threw = false;
	try {
		notify::read_discord_notify_env(env);
	} catch (const std::invalid_argument&) {
		threw = true;
	}
	LAPILLI_CHECK(threw);
	values["CONCORDIA_DISCORD_API_BASE"] = "http://127.0.0.1:9999/api/v10/";
	LAPILLI_CHECK_EQ(notify::read_discord_notify_env(env)->rest.api_base, std::string("http://127.0.0.1:9999/api/v10"));
}
