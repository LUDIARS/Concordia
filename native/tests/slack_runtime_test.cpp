// Domain: chat-platforms
// Slack: Socket Mode の封筒の扱い・slash・催促の写し (slack_test の続き)
#include "slack_kit.hpp"

using namespace concordia::test::slack_kit;
using namespace concordia;
using namespace concordia::slack;
using lapilli::Json;
using lapilli::http::ClientRequest;
using lapilli::http::ClientResponse;
using namespace std::chrono_literals;

LAPILLI_TEST("Socket Mode: hello、slash_commands は受け手へ、ほかの envelope はすぐ ack") {
	SocketModeSession session;
	LAPILLI_CHECK(session.on_text(R"({"type":"hello","num_connections":1})").hello);
	LAPILLI_CHECK(session.got_hello());
	const auto slash = session.on_text(R"({"envelope_id":"e1","type":"slash_commands","accepts_response_payload":true,
		"payload":{"command":"/concordia","text":"stat","team_id":"T1","channel_id":"C1","user_id":"U1","response_url":"https://hooks.slack.com/x"}})");
	LAPILLI_CHECK(slash.send.empty());
	LAPILLI_CHECK(slash.slash.size() == 1u);
	LAPILLI_CHECK(slash.slash[0].envelope_id == "e1" && slash.slash[0].command == "/concordia" && slash.slash[0].text == "stat");
	LAPILLI_CHECK(slash.slash[0].team_id == "T1" && slash.slash[0].channel_id == "C1" && slash.slash[0].user_id == "U1");
	const auto event = session.on_text(R"({"envelope_id":"e2","type":"events_api","payload":{}})");
	LAPILLI_CHECK(event.send.size() == 1u && lapilli::json::parse(event.send[0]) == (Json{{"envelope_id", "e2"}}));
	LAPILLI_CHECK(session.on_text("{").send.empty());
	LAPILLI_CHECK(session.on_text(R"({"type":"something"})").send.empty());
	LAPILLI_CHECK_EQ(lapilli::json::parse(ack_frame("e3", Json{{"text", "x"}})), (Json{{"envelope_id", "e3"}, {"payload", Json{{"text", "x"}}}}));
}

LAPILLI_TEST("Socket Mode: disconnect はすぐ繋ぎ直し、link_disabled は止まる、閉じられたら待って繋ぎ直す") {
	SocketModeSession session;
	const auto refresh = session.on_text(R"({"type":"disconnect","reason":"refresh_requested"})");
	LAPILLI_CHECK(refresh.reconnect && refresh.immediate && !refresh.fatal);
	LAPILLI_CHECK(contains(refresh.reason, "refresh_requested"));
	const auto disabled = session.on_text(R"({"type":"disconnect","reason":"link_disabled"})");
	LAPILLI_CHECK(disabled.fatal && !disabled.reconnect);
	const auto odd = session.on_text(R"({"type":"disconnect","reason":"<odd reason>"})");
	LAPILLI_CHECK(odd.reconnect && contains(odd.reason, "unknown"));
	const auto closed = session.on_closed(1006);
	LAPILLI_CHECK(closed.reconnect && !closed.immediate);
	LAPILLI_CHECK(!session.got_hello());
}

//---- slash の答え ----

LAPILLI_TEST("slash: stat は Hub のサービスと共有の開いたカード、名前の呼び出しは無効にする") {
	const auto text = decide_slash(slash_deps(), envelope("stat"));
	LAPILLI_CHECK(contains(text, "*Concordia の状態*"));
	LAPILLI_CHECK(contains(text, "動作: solo"));
	LAPILLI_CHECK(contains(text, "Hub: 2 サービス (届かない 1・観測が古い 0・要注意 2)"));
	LAPILLI_CHECK(contains(text, "• Memoria: 届かない (要注意 2)"));
	LAPILLI_CHECK(contains(text, "開いている管制カード: 3 件"));
	LAPILLI_CHECK(!contains(text, "<!channel>") && !contains(text, "<"));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("", "/co-stat")), text);
	auto no_db = slash_deps();
	no_db.read_stat = [] {
		auto inputs = stat_inputs();
		inputs.open_cards.reset();
		return inputs;
	};
	LAPILLI_CHECK(contains(decide_slash(no_db, envelope("STAT")), "開いている管制カード: (DB なし)"));
}

LAPILLI_TEST("slash: help・prs (read_prs の有無)・セッションのコマンド (C++ 版に無い)・知らないサブコマンド") {
	const auto help = decide_slash(slash_deps(), envelope(""));
	LAPILLI_CHECK(contains(help, "/concordia stat") && contains(help, "/concordia prs") && contains(help, "/concordia help"));
	LAPILLI_CHECK(!contains(help, "spawn"));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("help")), help);
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("prs")), std::string(kSlashPrsUnavailable));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("pr")), std::string(kSlashPrsUnavailable));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("", "/co-prs")), std::string(kSlashPrsUnavailable));
	//read_prs があればその答え (neutralize を通る)。中身の文は pr_test が TS 版と突き合わせる
	auto with_prs = slash_deps();
	with_prs.read_prs = [] { return std::string("## PR Queue\n- active 0 件"); };
	LAPILLI_CHECK_EQ(decide_slash(with_prs, envelope("prs")), std::string("## PR Queue\n- active 0 件"));
	LAPILLI_CHECK_EQ(decide_slash(with_prs, envelope("pr extra")), std::string("## PR Queue\n- active 0 件"));
	LAPILLI_CHECK_EQ(decide_slash(with_prs, envelope("", "/co-prs")), std::string("## PR Queue\n- active 0 件"));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("spawn claude")), std::string(kSlashUnknownCommand));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("end ab12cd34")), std::string(kSlashUnknownCommand));
	LAPILLI_CHECK_EQ(decide_slash(slash_deps(), envelope("claude", "/co-spawn")), std::string(kSlashUnknownCommand));
	const auto unknown = decide_slash(slash_deps(), envelope("zap <!here> `x`"));
	LAPILLI_CHECK(contains(unknown, "未知のサブコマンド: `zap"));
	LAPILLI_CHECK(!contains(unknown, "<!here>") && !contains(unknown, "`x`"));
	LAPILLI_CHECK(contains(unknown, "/concordia stat"));
}

LAPILLI_TEST("slash: Bot のワークスペースの外・分からないとき・Hub のチャンネルの外は断り、読む前に止める") {
	int reads = 0;
	auto deps = slash_deps();
	deps.read_stat = [&reads] {
		++reads;
		return stat_inputs();
	};
	auto other_team = envelope("stat");
	other_team.team_id = "T0OTHER001";
	LAPILLI_CHECK_EQ(decide_slash(deps, other_team), std::string(kSlashOutsideTeam));
	auto unknown_team = slash_deps(std::nullopt);
	unknown_team.read_stat = deps.read_stat;
	LAPILLI_CHECK_EQ(decide_slash(unknown_team, envelope("stat")), std::string(kSlashOutsideTeam));
	auto other_channel = envelope("stat");
	other_channel.channel_id = "C0ELSE0001";
	LAPILLI_CHECK(contains(decide_slash(deps, other_channel), "このチャンネルではこの操作は利用できません"));
	LAPILLI_CHECK_EQ(reads, 0);
	auto failing = slash_deps();
	failing.read_stat = []() -> notify::StatInputs { throw std::runtime_error("db"); };
	LAPILLI_CHECK_EQ(decide_slash(failing, envelope("stat")), std::string(kSlashFailed));
	const auto payload = slash_payload("x");
	LAPILLI_CHECK(payload["response_type"] == "ephemeral" && payload["text"] == "x");
}

//---- 催促の写し ----

LAPILLI_TEST("催促の写し: Runtime は持ち主の付いたカードを出さず、本文の呼び出しを無効にして Hub へ送る") {
	std::vector<ClientRequest> seen;
	RuntimeOptions options;
	options.config.api_base = "http://127.0.0.1:12980/api";
	options.config.bot_token = "xoxb-secret";
	options.config.channel_id = kHub;
	options.config.loopback = true;
	std::vector<std::string> logs;
	options.log = [&logs](const std::string& m) { logs.push_back(m); };
	bool ok = true;
	options.fetch = [&](const ClientRequest& r) {
		seen.push_back(r);
		return json_response(200, ok ? R"({"ok":true})" : R"({"ok":false,"error":"not_in_channel"})");
	};
	Runtime runtime(std::move(options));
	const std::string text = "⏰ 管制カードの催促\n<!channel> を見て";
	LAPILLI_CHECK(!runtime.post_reminder(control_cards::ReminderInput{card("own", std::string("owner-1")), text, std::nullopt}));
	LAPILLI_CHECK(seen.empty());
	LAPILLI_CHECK(runtime.post_reminder(control_cards::ReminderInput{card(), text, std::nullopt}));
	const auto body = lapilli::json::parse(seen.at(0).body);
	LAPILLI_CHECK(body["channel"] == kHub);
	LAPILLI_CHECK_EQ(body["text"].get<std::string>(), std::string("⏰ 管制カードの催促\n@channel を見て"));
	ok = false;
	LAPILLI_CHECK(!runtime.post_reminder(control_cards::ReminderInput{card(), text, std::nullopt}));
	LAPILLI_CHECK(logs.size() == 1u && contains(logs[0], "not_in_channel") && !contains(logs[0], "xoxb") && !contains(logs[0], "見て"));
}

LAPILLI_TEST("催促の写し: Discord を点けているときは記録は Discord のまま、Slack は同じ予定に 1 回だけ") {
	int discord_calls = 0;
	std::vector<std::string> slacked;
	std::vector<std::string> pushed;
	web_push::ReminderFanout fanout;
	fanout.discord = [&](const control_cards::ReminderInput&) -> std::optional<std::string> {
		++discord_calls;
		return std::nullopt;
	};
	fanout.slack = [&](const control_cards::ReminderInput& input) {
		slacked.push_back(input.card.id);
		return true;
	};
	fanout.push = [&](const web_push::Notification& n) {
		pushed.push_back(n.card_id);
		return web_push::DeliveryReport{1, 1, 0, 0};
	};
	const auto deliver = web_push::make_reminder_delivery(std::move(fanout));
	auto c = card();
	const std::string text = "⏰ 催促\n本文";
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	LAPILLI_CHECK_EQ(discord_calls, 2);
	LAPILLI_CHECK_EQ(slacked.size(), std::size_t{1});
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t{1});
	c.remind_at = 2000;
	deliver(control_cards::ReminderInput{c, text, std::nullopt});
	LAPILLI_CHECK_EQ(slacked.size(), std::size_t{2});
}

LAPILLI_TEST("催促の写し: Discord が無ければ Slack が記録を決め (送れなければ送り直す)、Web Push は 1 回だけ") {
	bool slack_ok = false;
	int slack_calls = 0;
	std::vector<std::string> pushed;
	web_push::ReminderFanout fanout;
	fanout.slack = [&](const control_cards::ReminderInput& input) {
		++slack_calls;
		return slack_ok && !input.card.owner_user_id;
	};
	fanout.push = [&](const web_push::Notification& n) {
		pushed.push_back(n.card_id);
		return web_push::DeliveryReport{1, 1, 0, 0};
	};
	const auto deliver = web_push::make_reminder_delivery(std::move(fanout));
	const auto c = card();
	const std::string text = "⏰ 催促\n本文";
	LAPILLI_CHECK(!deliver(control_cards::ReminderInput{c, text, std::nullopt}));
	slack_ok = true;
	LAPILLI_CHECK(deliver(control_cards::ReminderInput{c, text, std::nullopt}) == std::optional<std::string>("slack"));
	LAPILLI_CHECK_EQ(slack_calls, 2);
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t{1});
	const auto owned = card("own", std::string("owner-1"));
	//持ち主のカードは Slack に渡さず、本人の購読 (Web Push) だけに出してその結果で記録する (計画の決定 55)
	LAPILLI_CHECK(deliver(control_cards::ReminderInput{owned, text, std::nullopt}) == std::optional<std::string>("web-push"));
	LAPILLI_CHECK_EQ(slack_calls, 2);
	LAPILLI_CHECK_EQ(pushed.size(), std::size_t{2});
}

LAPILLI_TEST("催促の写し: run_reminders で Slack だけのときは送れた回だけ slack で記録する") {
	lapilli::sqlite::OpenOptions db_options;
	db_options.create = true;
	auto db = lapilli::sqlite::Database::open(":memory:", db_options);
	control_cards::ensure_schema(db);
	control_cards::ControlCardRepository cards(std::move(db));
	control_cards::CardSourceItem item;
	item.source_kind = "test:slack";
	item.source_key = "k";
	item.summary = "見てほしい";
	item.raised_at = 0;
	const auto opened = cards.open("card-s", item, 0);
	bool ok = false;
	web_push::ReminderFanout fanout;
	fanout.slack = [&ok](const control_cards::ReminderInput&) { return ok; };
	const auto deliver = web_push::make_reminder_delivery(std::move(fanout));
	std::int64_t now = opened.remind_at.value_or(0) + 1;
	control_cards::ReminderPorts ports{cards, deliver, [&now] { return now; }, [](std::int64_t) { return false; }, [](const std::string&) {}};
	LAPILLI_CHECK(control_cards::run_reminders(ports).empty());
	LAPILLI_CHECK_EQ(cards.reminder_count("card-s"), std::size_t{0});
	ok = true;
	now += 60'000;
	LAPILLI_CHECK_EQ(control_cards::run_reminders(ports).size(), std::size_t{1});
	LAPILLI_CHECK_EQ(cards.reminder_count("card-s"), std::size_t{1});
}
