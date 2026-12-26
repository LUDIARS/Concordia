// Domain: discord-relay-health
// P9-16: Discord の配達の点検の判定・集計・知らせが TS 版 (native/parity/tools/relay-health.mjs) と同じか。
// 台帳から読む所と、REST の呼び出しのどれを送信と見るかは C++ 版だけの物なので、手で書いた場合で見る。
#include "app/relay_health_runtime.hpp"
#include "bounty/store.hpp"
#include "daily_goals/store.hpp"
#include "discussion/store.hpp"
#include "http/relay_health_routes.hpp"
#include "management/breaker.hpp"
#include "management/service.hpp"
#include "notify/review_report_receipts.hpp"
#include "private_rooms/reports.hpp"
#include "settings_support.hpp"
#include "sprints/ledger.hpp"

#include <lapilli/test/check.hpp>

using namespace concordia;
using namespace concordia::test;
using relay_health::ExpectedMessage;
using relay_health::Feature;

namespace {

const Json& fixture() {
	static const Json loaded = load_fixture("relay-health.json");
	return loaded;
}

std::optional<std::int64_t> number_of(const Json& value) { return value.is_null() ? std::nullopt : std::optional(value.get<std::int64_t>()); }

relay_health::Surface surface_of(const Json& row) {
	relay_health::Surface out;
	out.id = row.at("sessionId").get<std::string>();
	out.channel_id = row.at("channelId").get<std::string>();
	out.judged.state = row.at("state").get<std::string>();
	out.judged.undelivered = row.at("undelivered").get<std::int64_t>();
	out.judged.oldest_ts = number_of(row.at("oldestUndeliveredTs"));
	out.reasons = row.at("likelyReasons").get<std::vector<std::string>>();
	return out;
}

//TS 版の文は、チャンネルの後にセッションの短い ID が付く
std::string without_short_id(std::string text) {
	constexpr std::string_view mark = " (channel:)";
	for (auto at = text.find(mark); at != std::string::npos; at = text.find(mark)) text.erase(at, mark.size());
	return text;
}

Json without_labels(Json snapshot) {
	for (auto& row : snapshot.at("sessions")) row.erase("label");
	return snapshot;
}

const std::string kChannel = "100000000000000001";
const std::string kMessage = "200000000000000001";

struct World {
	std::int64_t now = 1'800'000'000'000;
	TempDb files;
	std::shared_ptr<relay_health::SendLog> sends = std::make_shared<relay_health::SendLog>([this] { return now; });
	std::vector<std::string> posts;
	std::unique_ptr<app::RelayHealth> health;

	void open(std::set<Feature> active) {
		auto ledgers = std::make_unique<relay_health::Ledgers>(files.open(), std::move(active));
		health = std::make_unique<app::RelayHealth>(app::RelayHealthDeps{sends, std::move(ledgers),
			[this](const std::string& text) { posts.push_back(text); return true; }, [this] { return now; }, {}});
	}
	void sql(const std::string& text) { files.open().exec(text); }
	//id の送り先の 1 行。無ければ null
	Json row(const std::string& id) {
		const auto snapshot = health->snapshot();
		for (const auto& row : snapshot.at("sessions")) {
			if (row.at("sessionId") == id) return row;
		}
		return nullptr;
	}
};

} // namespace

LAPILLI_TEST("滞りの判定が TS 版と同じ") {
	for (const auto& item : fixture().at("judge")) {
		std::vector<ExpectedMessage> expected;
		for (const auto& m : item.at("expected")) expected.push_back({m.at("id").get<std::int64_t>(), m.at("ts").get<std::int64_t>(), number_of(m.at("deliveredTs"))});
		const auto got = relay_health::judge(item.at("nowSec").get<std::int64_t>(), expected, number_of(item.at("lastDeliveredTs")));
		const Json actual{{"state", got.state}, {"undelivered", got.undelivered}, {"oldestUndeliveredId", got.oldest_id ? Json(*got.oldest_id) : Json(nullptr)},
			{"oldestUndeliveredTs", got.oldest_ts ? Json(*got.oldest_ts) : Json(nullptr)}, {"skippedBeforeDelivery", got.skipped}};
		LAPILLI_CHECK(same(actual, item.at("result"), item.dump()));
	}
}

LAPILLI_TEST("知らせの文と、繰り返し知らせない記録が TS 版と同じ") {
	for (const auto& item : fixture().at("notices")) {
		std::vector<relay_health::Surface> surfaces;
		for (const auto& row : item.at("sessions")) surfaces.push_back(surface_of(row));
		LAPILLI_CHECK_EQ(relay_health::notice_text(surfaces, item.at("nowSec").get<std::int64_t>()), without_short_id(item.at("text").get<std::string>()));
	}
	relay_health::NoticeLedger ledger;
	for (const auto& step : fixture().at("ledger")) {
		const auto selected = ledger.select(step.at("stalled").get<std::vector<std::string>>());
		LAPILLI_CHECK(same(Json(selected), step.at("selected"), "selected"));
		ledger.settle(selected, step.at("posted").get<bool>());
	}
}

LAPILLI_TEST("送信の成否から作る応答・知らせ・ログが TS 版と同じ") {
	std::int64_t now = 0;
	bool post_ok = true;
	std::vector<std::string> logged;
	std::vector<std::string> posts;
	const auto sends = std::make_shared<relay_health::SendLog>([&] { return now; }, [&](const std::string& line) { logged.push_back(line); });
	app::RelayHealth health({sends, nullptr, [&](const std::string& text) { posts.push_back(text); return post_ok; }, [&] { return now; }, {}});
	for (const auto& step : fixture().at("flow")) {
		now = step.at("at").get<std::int64_t>();
		if (step.contains("send")) {
			const auto& send = step.at("send");
			sends->observe({"POST", "/channels/" + send.at("channel").get<std::string>() + "/messages", send.at("ok").get<bool>(), send.at("status").get<int>(), number_of(send.at("code"))});
		} else if (step.contains("get")) {
			LAPILLI_CHECK(same(without_labels(health.snapshot()), step.at("get"), "snapshot"));
		} else {
			const auto& tick = step.at("tick");
			post_ok = tick.at("postOk").get<bool>();
			posts.clear();
			const auto result = health.tick();
			LAPILLI_CHECK(same(Json{{"stalled", result.stalled}, {"notified", result.notified}}, tick.at("result"), "tick"));
			LAPILLI_CHECK_EQ(posts.size(), tick.at("posts").size());
			for (std::size_t i = 0; i < std::min(posts.size(), tick.at("posts").size()); ++i) LAPILLI_CHECK_EQ(posts[i], without_short_id(tick.at("posts")[i].get<std::string>()));
		}
	}
	const auto& expected = fixture().at("log");
	LAPILLI_CHECK_EQ(logged.size(), expected.size());
	for (std::size_t i = 0; i < std::min(logged.size(), expected.size()); ++i) {
		const auto line = expected[i].get<std::string>();
		const auto space = line.find(' ');
		LAPILLI_CHECK_EQ(logged[i], "relay-health: delivery dropped reason=send_failed channel=" + line.substr(0, space) + " detail=" + line.substr(space + 1));
	}
}

LAPILLI_TEST("チャンネルへの送信だけを見て、道に入ったトークンは残さない") {
	World world;
	world.open({});
	const auto call = [&](const std::string& method, const std::string& path, int status, std::optional<std::int64_t> code = std::nullopt) {
		world.sends->observe({method, path, status >= 200 && status < 300, status, code});
	};
	call("GET", "/channels/" + kChannel + "/messages?limit=50", 500);
	call("DELETE", "/channels/" + kChannel + "/messages/" + kMessage, 500);
	call("PATCH", "/channels/" + kChannel, 500);
	call("POST", "/webhooks/300000000000000001/interaction-token", 500);
	call("PATCH", "/webhooks/300000000000000001/interaction-token/messages/@original", 500);
	call("POST", "/interactions/300000000000000001/interaction-token/callback", 500);
	call("PATCH", "/channels/" + kChannel + "/messages/" + kMessage, 404, notify::kDiscordUnknownMessage);
	LAPILLI_CHECK(world.health->snapshot().at("sessions").empty());
	//同じ投稿の書き換えの失敗は何度でも 1 件。届けば消える
	for (int i = 0; i < 3; ++i) {
		call("PATCH", "/channels/" + kChannel + "/messages/" + kMessage, 500);
		world.now += 100'000;
	}
	auto row = world.row("channel:" + kChannel);
	LAPILLI_CHECK_EQ(row.at("undelivered").get<int>(), 1);
	LAPILLI_CHECK_EQ(row.at("state").get<std::string>(), std::string("stalled"));
	LAPILLI_CHECK_EQ(row.at("likelyReasons").dump(), std::string(R"(["edit_failed"])"));
	LAPILLI_CHECK_EQ(row.at("drops")[0].at("count").get<int>(), 3);
	call("PATCH", "/channels/" + kChannel + "/messages/" + kMessage, 200);
	LAPILLI_CHECK_EQ(world.row("channel:" + kChannel).at("undelivered").get<int>(), 0);
	call("POST", "/channels/" + kChannel + "/messages/" + kMessage + "/threads", 403, 50013);
	call("POST", "/channels/" + kChannel + "/threads", 0);
	const auto totals = world.health->snapshot().at("totals");	//多い順
	LAPILLI_CHECK_EQ(totals[0].at("reason").get<std::string>() + " " + std::to_string(totals[0].at("count").get<int>()), std::string("edit_failed 3"));
	LAPILLI_CHECK_EQ(totals[1].at("reason").get<std::string>() + " " + totals[1].at("lastDetail").get<std::string>(), std::string("send_failed no_response"));
	//長く失敗し続ける書き換えは、窓を過ぎても滞りのまま
	call("POST", "/channels/" + kChannel + "/messages", 200);
	call("PATCH", "/channels/" + kChannel + "/messages/" + kMessage, 500);
	world.now += (relay_health::kWindowSec + 60) * 1000;
	call("PATCH", "/channels/" + kChannel + "/messages/" + kMessage, 500);
	world.now += 200'000;
	LAPILLI_CHECK_EQ(world.row("channel:" + kChannel).at("state").get<std::string>(), std::string("stalled"));
}

LAPILLI_TEST("覚えるチャンネルの数に上限があり、古い物から忘れる") {
	std::int64_t now = 1'800'000'000'000;
	relay_health::SendLog sends([&] { return now; }, {}, 2);
	for (const char* id : {"100000000000000001", "100000000000000002", "100000000000000001", "100000000000000003"}) sends.observe({"POST", std::string("/channels/") + id + "/messages", false, 500, std::nullopt});
	const auto kept = sends.channels();
	LAPILLI_CHECK_EQ(kept.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(kept[0].id, std::string("100000000000000001"));
	LAPILLI_CHECK_EQ(kept[1].id, std::string("100000000000000003"));
	LAPILLI_CHECK(sends.drops("100000000000000002").empty());
}

LAPILLI_TEST("REST の呼び出しが終わるたびに成否が渡る") {
	std::vector<notify::DiscordCallNote> notes;
	notify::DiscordRest rest({"https://discord.test", "secret-token", [&](const notify::DiscordCallNote& note) { notes.push_back(note); }},
		[](const lapilli::http::ClientRequest&) {
			lapilli::http::ClientResponse response;
			response.status = 403;
			response.body = R"({"code":50001,"message":"Missing Access"})";
			return response;
		});
	LAPILLI_CHECK(!rest.send_message(kChannel, "本文").ok);
	LAPILLI_CHECK_EQ(notes.size(), std::size_t{1});
	LAPILLI_CHECK(notes[0].method == "POST" && !notes[0].ok && notes[0].status == 403 && notes[0].code == 50001);
}

LAPILLI_TEST("動いている機能の台帳だけを読み、時刻の無い行は最初に見た時から数える") {
	World world;
	{
		auto db = world.files.open();
		daily_goals::ensure_schema(db);
	}
	world.sql("INSERT INTO daily_goals (id,date,project,repo_path,goal_text,acceptance,actio_task_ids,permissions,confirmed_by,confirmed_at,status,created_at,updated_at) VALUES "
			  "('g1','2026-12-24','Cc','/w','x','[]','[]','{}','{}',0,'running',0,0),('g2','2026-12-20','Cc','/w','x','[]','[]','{}','{}',0,'done',0,0);"
			  "INSERT INTO daily_goal_cards (id,kind,ref_id,revision,delivered_revision,channel_id,delivery_status) VALUES "
			  "('c1','goal','g1',2,1,'" + kChannel + "','pending'),('c2','goal','g2',2,1,NULL,'unknown'),('c3','goal','g1',1,1,NULL,'delivered');"
			  "INSERT INTO daily_goal_alerts (id,goal_id,at,kind,verdict,text,mention_user_id,status) VALUES ('a1','g1'," + std::to_string(world.now - 400'000) + ",'k','v','秘密の本文','1','unknown')");
	world.open({Feature::management});
	LAPILLI_CHECK(world.health->snapshot().at("sessions").empty());	//止めている機能・表の無い機能は出さない

	world.open({Feature::daily_goals});
	auto cards = world.row("daily-goal-cards");
	LAPILLI_CHECK_EQ(cards.at("state").get<std::string>(), std::string("pending"));
	LAPILLI_CHECK_EQ(cards.at("undelivered").get<int>(), 1);	//終わって久しいゴールの行は数えない
	LAPILLI_CHECK_EQ(cards.at("channelId").get<std::string>(), kChannel);
	LAPILLI_CHECK_EQ(cards.at("label").get<std::string>(), std::string("デイリーゴールのカード"));
	auto alerts = world.row("daily-goal-alerts");
	LAPILLI_CHECK_EQ(alerts.at("state").get<std::string>(), std::string("stalled"));
	LAPILLI_CHECK_EQ(alerts.at("likelyReasons").dump(), std::string(R"(["result_unknown"])"));

	//同じチャンネルへの失敗は台帳の側にまとめ、理由だけを借りる
	world.sends->observe({"PATCH", "/channels/" + kChannel + "/messages/" + kMessage, false, 500, std::nullopt});
	world.now += 181'000;
	cards = world.row("daily-goal-cards");
	LAPILLI_CHECK_EQ(cards.at("state").get<std::string>(), std::string("stalled"));
	LAPILLI_CHECK_EQ(cards.at("likelyReasons").dump(), std::string(R"(["edit_failed"])"));
	LAPILLI_CHECK(world.row("channel:" + kChannel).is_null());
	LAPILLI_CHECK_EQ(world.health->tick().notified, std::size_t{2});
	LAPILLI_CHECK_EQ(world.posts.at(0), "⚠️ Discord への配達が止まっています (2 件)\n- デイリーゴールの確認の知らせ: 未配達 1 件、最古は 9 分前。理由の分類: result_unknown\n"
		"- デイリーゴールのカード (<#" + kChannel + ">): 未配達 1 件、最古は 3 分前。理由の分類: edit_failed\n確認: GET /v1/discord/relay-health");
	LAPILLI_CHECK_EQ(world.health->tick().notified, std::size_t{0});

	world.sql("UPDATE daily_goal_cards SET delivered_revision=2, delivery_status='delivered' WHERE id='c1'; UPDATE daily_goal_alerts SET status='sent'");
	LAPILLI_CHECK_EQ(world.row("daily-goal-cards").at("state").get<std::string>(), std::string("ok"));
	world.sql("UPDATE daily_goal_cards SET delivered_revision=1, delivery_status='failed' WHERE id='c1'");
	LAPILLI_CHECK_EQ(world.row("daily-goal-cards").at("state").get<std::string>(), std::string("pending"));	//もう一度止まったら数え直す
}

LAPILLI_TEST("どの台帳も今の表の形のまま読める") {
	World world;
	{
		auto db = world.files.open();
		org::ensure_schema(db);
		sprints::ensure_schema(db);
		daily_goals::ensure_schema(db);
		discussion::ensure_discussion_schema(db);
		bounty::ensure_schema(db);
		management::ensure_schema(db);
		management::breaker::ensure_schema(db);
		notify::ensure_review_report_schema(db);
		private_rooms::ensure_report_schema(db);
	}
	world.open({Feature::sprints, Feature::daily_goals, Feature::discussion, Feature::bounty, Feature::management, Feature::review_reports, Feature::private_rooms});
	const auto empty = world.health->snapshot();
	LAPILLI_CHECK_EQ(empty.at("sessions").size(), std::size_t{12});
	LAPILLI_CHECK_EQ(empty.at("summary").at("ok").get<int>(), 12);

	const auto at = std::to_string(world.now - 300'000);
	const auto post = std::to_string((world.now - 300'000 - 1420070400000) << 22);
	const auto old_post = std::to_string((world.now - 86'400'000 - 1420070400000) << 22);
	const auto channel = "'" + kChannel + "'";
	world.sql("INSERT INTO teams (id,name,slug,created_at,updated_at) VALUES ('t1','T','t',0,0);"
			  "INSERT INTO sprint_dialogues (id,dialogue_key,projection,thread_id,delivery_status) VALUES ('s1','k','{}'," + channel + ",'unknown');"
			  "INSERT INTO sprint_dialogue_notices (id,dialogue_id,projection,intent) VALUES ('n1','s1','{}',1);"
			  "INSERT INTO sprint_dialogue_events (id,dialogue_id,event,acknowledgement) VALUES ('e1','s1','{}','{}'),('e2','s1','{}',NULL);"
			  "INSERT INTO team_discussion_facilitation (guild_id,team_id,channel_id,surface_id,attempt_through,state) VALUES ('g','t1'," + channel + ",'f','" + post + "','unknown'),"
			  "('g','t1','c2','f','" + old_post + "','unknown'),('g','t1','c3','f','" + post + "','failed');"
			  "INSERT INTO team_discussion_answer_receipts (message_id,channel_id,team_id,attempted_at,reply_id) VALUES ('m1'," + channel + ",'t1'," + at + ",NULL),('m2','c','t1',NULL,NULL);"
			  "INSERT INTO team_discussion_daily_parts (guild_id,team_id,channel_id,day,part,notice_id,generation,started_at) VALUES ('g','t1'," + channel + ",'2026-12-24',1,'n',0," + at + ");"
			  "INSERT INTO bounty_reports (id,reporter_kind,what_happened,intake_platform,intake_key,intake_ref_json,status,received_at,updated_at) VALUES "
			  "('b1','person','x','discord','k1','{\"channel_id\":\"" + kChannel + "\"}','accepted',0,0),('b2','person','x','cocoiru','k2','{}','accepted',0,0);"
			  "INSERT INTO bounty_report_events (report_id,kind,to_value,actor_kind,created_at) VALUES ('b1','notified','triage_failed','system'," + at + "),('b2','notified','triage_failed','system'," + at + ");"
			  "INSERT INTO management_requests (id,mission_id,request_key,kind,project_code,target_key,purpose,completion_criteria,evidence_seqs,rationale,state,created_at,updated_at) VALUES "
			  "('r1','m','k','x','Cc','t','p','c','[]','r','awaiting_human'," + at + "," + at + ");"
			  "INSERT INTO autonomous_loop_breaker_events (epoch,kind,created_at) VALUES (0,'trip'," + at + ");"
			  "INSERT INTO discord_review_report_receipts (thread_id,report_key,state,attempted_at) VALUES (" + channel + ",'r','pending'," + at + ");"
			  "INSERT INTO private_channels (id,name,viewer_user_ids,status,created_at,updated_at) VALUES ('p1','n','[]','failed'," + at + "," + at + ")");
	const auto count = [&](const std::string& id) { return world.row(id).at("undelivered").get<int>(); };
	for (const char* id : {"sprint-cards", "discussion-summaries", "discussion-answers", "discussion-daily", "bounty-replies", "management-cards", "management-breaker", "review-reports", "private-channels"}) {
		LAPILLI_CHECK_EQ(id + std::string(" ") + std::to_string(count(id)), id + std::string(" 1"));
	}
	LAPILLI_CHECK_EQ(count("sprint-notices"), 2);
	for (const char* id : {"sprint-cards", "sprint-notices", "discussion-summaries", "discussion-answers", "discussion-daily", "bounty-replies", "review-reports"}) LAPILLI_CHECK_EQ(world.row(id).at("channelId").dump(), "\"" + kChannel + "\"");
	//やり直さない知らせは、後の物が届けば滞りではない
	LAPILLI_CHECK_EQ(world.row("bounty-replies").at("state").get<std::string>(), std::string("stalled"));
	world.sql("INSERT INTO bounty_report_events (report_id,kind,to_value,actor_kind,created_at) VALUES ('b1','notified','deployed_delivered','system'," + std::to_string(world.now) + ")");
	LAPILLI_CHECK_EQ(world.row("bounty-replies").at("state").get<std::string>(), std::string("ok"));
	LAPILLI_CHECK_EQ(world.row("bounty-replies").at("skippedBeforeDelivery").get<int>(), 1);
}

LAPILLI_TEST("口は管理者か手元だけが読め、読むだけ") {
	World world;
	world.open({});
	const http::RelayHealthRouteDeps deps{[&] { return world.health->snapshot(); }};
	lapilli::http::ServerRequest request;
	request.method = "GET";
	request.path = "/v1/discord/relay-health";
	request.remote_address = "127.0.0.1";
	http::RequestContext context;
	const auto ok = http::handle_relay_health(deps, request, context).value();
	LAPILLI_CHECK_EQ(ok.status, 200);
	LAPILLI_CHECK_EQ(lapilli::http::header_value(ok.headers, "cache-control").value_or(""), std::string("no-store"));
	context.public_side = true;
	LAPILLI_CHECK_EQ(http::handle_relay_health(deps, request, context)->status, 403);
	context.public_side = false;
	LAPILLI_CHECK_EQ(http::handle_relay_health({}, request, context)->status, 503);
	request.method = "POST";
	LAPILLI_CHECK_EQ(http::handle_relay_health(deps, request, context)->status, 405);
	request.path = "/v1/discord/relay-healthy";
	LAPILLI_CHECK(!http::handle_relay_health(deps, request, context));
}
