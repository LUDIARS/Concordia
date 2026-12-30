// Domain: federation
// 連合のフレーム (TS 版 protocol.test.ts のタスク配布の場合と、hello / 版 / 未知の type)
#include "federation/protocol.hpp"

#include <lapilli/json.hpp>
#include <lapilli/test/check.hpp>

using namespace concordia::federation;
using lapilli::Json;

namespace {

Json assignment() {
	return Json::parse(R"({"assignment_id":"as-1","task_id":"t1","lease_expires_at":10,"contract":"org-key","stage":"review",
		"project":"concordia","provider":"claude","data_class":"internal","untrusted_input":false,"brief":"依頼の写し"})");
}

Json claim(const std::string& contract) {
	Json caps{{"runner_kind", "personal"}, {"providers", Json::array()}, {"projects", Json::array()}, {"contracts", Json::array({contract})},
		{"data_class_max", "public"}};
	return {{"v", 1}, {"type", "task-claim"}, {"request_id", "q1"}, {"capacity", 1}, {"capabilities", caps}};
}

Json assign_with(const Json& a) { return {{"v", 1}, {"type", "task-assign"}, {"request_id", "q1"}, {"assignments", Json::array({a})}}; }

bool ok(const Json& j) { return parse_frame(j.dump()).frame.has_value(); }

} // namespace

LAPILLI_TEST("タスクのフレームはすべて書いて読み戻せる") {
	TaskClaimFrame claim_frame{"q1", 2, {RunnerKind::Personal, {"claude"}, {"concordia"}, {TaskContract::Subscription, TaskContract::OrgKey}, TaskDataClass::Internal}};
	TaskAssignment a{"as-1", "t1", 10, TaskContract::Subscription, TaskStage::Review, "concordia", "claude", TaskDataClass::Internal, false, "依頼の写し"};
	const std::vector<Frame> frames{
		claim_frame,
		TaskAssignFrame{"q1", {a}},
		TaskHeartbeatFrame{{"as-1"}},
		TaskLeaseFrame{{{"as-1", 20}, {"as-2", std::nullopt}}},
		TaskVerdictFrame{"as-1", TaskVerdict::Proceed, "未着手"},
		TaskResultFrame{"as-1", TaskOutcome::Done, "済", std::string("https://example.com/pr/1"), TaskUsage{1, 2}},
		TaskResultAckFrame{"as-1", true, std::string("duplicate")},
		HelloFrame{"site-a", "tok", std::string("1.0"), std::nullopt},
		WelcomeFrame{"cc-native", 0},
		ErrorFrame{ErrorCode::AuthFailed, "no"},
	};
	for (const auto& frame : frames) {
		const auto text = serialize_frame(frame);
		const auto parsed = parse_frame(text);
		LAPILLI_CHECK(parsed.frame.has_value());
		LAPILLI_CHECK_EQ(std::string(frame_type(*parsed.frame)), std::string(frame_type(frame)));
		LAPILLI_CHECK_EQ(serialize_frame(*parsed.frame), text);
	}
	const auto lease = std::get<TaskLeaseFrame>(*parse_frame(serialize_frame(frames[3])).frame);
	LAPILLI_CHECK(!lease.leases[1].lease_expires_at);
}

LAPILLI_TEST("契約は org-key と subscription だけ。それ以外を名乗る貸出・申告はフレームの段で弾く (CC-TASK-INV-02、決定 24)") {
	for (const std::string contract : {"personal", "org_key", "Subscription", ""}) {
		auto a = assignment();
		a["contract"] = contract;
		LAPILLI_CHECK(!ok(assign_with(a)));
		LAPILLI_CHECK(!ok(claim(contract)));
	}
	for (const std::string contract : {"org-key", "subscription"}) {
		auto a = assignment();
		a["contract"] = contract;
		LAPILLI_CHECK(ok(assign_with(a)));
		LAPILLI_CHECK(ok(claim(contract)));
	}
}

LAPILLI_TEST("貸出の表に無い項目と長すぎる本文は弾く") {
	for (const auto& [key, value] : std::vector<std::pair<std::string, std::string>>{{"api_key", "sk-x"}, {"token", "t"}, {"cwd", "/tmp"}}) {
		auto a = assignment();
		a[key] = value;
		LAPILLI_CHECK(!ok(assign_with(a)));
	}
	auto big = assignment();
	big["brief"] = std::string(8001, 'x');
	LAPILLI_CHECK(!ok(assign_with(big)));
	big["brief"] = std::string(8000, 'x');
	LAPILLI_CHECK(ok(assign_with(big)));
}

LAPILLI_TEST("承認の印は、あるときだけ書き、5 つの項目だけを読む") {
	TaskAssignment a{"as-1", "t1", 10, TaskContract::Subscription, TaskStage::Work, "concordia", "claude", TaskDataClass::Internal, false, "依頼"};
	LAPILLI_CHECK(serialize_frame(TaskAssignFrame{"q1", {a}}).find("approval") == std::string::npos);
	a.approval = TaskApproval{"card-1", ApprovalScope::Data, "承認: 控えを取ってから", "owner-1", 20};
	const auto text = serialize_frame(TaskAssignFrame{"q1", {a}});
	LAPILLI_CHECK(text.find(R"("approval":{"card_id":"card-1","scope":"data","answer":"承認: 控えを取ってから","approved_by":"owner-1","approved_at":20})") != std::string::npos);
	const auto read = std::get<TaskAssignFrame>(parse_frame(text).frame.value());
	LAPILLI_CHECK(read.assignments.at(0).approval == a.approval);

	const Json good{{"card_id", "c"}, {"scope", "irreversible"}, {"answer", "承認"}, {"approved_by", "admin-token"}, {"approved_at", 1}};
	const auto with = [&](const std::string& key, const Json& value) {
		auto one = assignment();
		one["approval"] = good;
		one["approval"][key] = value;
		return assign_with(one);
	};
	LAPILLI_CHECK(ok(with("answer", std::string(2000, 'x'))));
	LAPILLI_CHECK(!ok(with("answer", std::string(2001, 'x'))));
	LAPILLI_CHECK(!ok(with("answer", "")) && !ok(with("card_id", "")) && !ok(with("approved_at", -1)) && !ok(with("approved_by", nullptr)) && !ok(with("extra", 1)));
	for (const auto& [key, value] : good.items()) {
		auto one = assignment();
		one["approval"] = good;
		one["approval"].erase(key);
		LAPILLI_CHECK(!ok(assign_with(one)));
	}
	//知らない範囲は other と同じに扱う
	const auto unknown = std::get<TaskAssignFrame>(parse_frame(with("scope", "legal").dump()).frame.value());
	LAPILLI_CHECK(unknown.assignments.at(0).approval->scope == ApprovalScope::Other);
}

LAPILLI_TEST("申告の能力に余分な項目があれば弾く (キーそのものは送らない)") {
	auto j = claim("org-key");
	j["capabilities"]["org_key"] = "sk-x";
	LAPILLI_CHECK(!ok(j));
}

LAPILLI_TEST("JSON でない・type が無い・版が違う・未知の type を見分ける") {
	LAPILLI_CHECK(parse_frame("{").reason == ParseFailure::InvalidFrame);
	LAPILLI_CHECK(parse_frame(R"({"v":1})").reason == ParseFailure::InvalidFrame);
	const auto v2 = parse_frame(R"({"v":2,"type":"hello"})");
	LAPILLI_CHECK(v2.reason == ParseFailure::UnsupportedVersion);
	LAPILLI_CHECK_EQ(v2.detail, std::string("v=2"));
	LAPILLI_CHECK(parse_frame(R"({"type":"hello"})").reason == ParseFailure::UnsupportedVersion);
	for (const std::string type : {"ingress", "constructor", "__proto__", "spawn"}) {
		const auto parsed = parse_frame(R"({"v":1,"type":")" + type + "\"}");
		LAPILLI_CHECK(parsed.reason == ParseFailure::UnknownType);
		LAPILLI_CHECK_EQ(parsed.detail, type);
	}
	LAPILLI_CHECK(parse_frame(R"({"v":1.0,"type":"task-heartbeat","assignment_ids":["a"]})").frame.has_value());
}

LAPILLI_TEST("hello は拠点 ID の形と token の長さを確かめ、余分な項目は読み捨てる") {
	LAPILLI_CHECK(ok(Json::parse(R"({"v":1,"type":"hello","site_id":"site-a","token":"t","owner_ids":[],"extra":1})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"hello","site_id":"Site","token":"t"})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"hello","site_id":"-ab","token":"t"})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"hello","site_id":"site-a","token":""})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"hello","site_id":"site-a","token":"t","platform":"linux"})")));
}

LAPILLI_TEST("廃止の usage-report は本文を読まずに受ける") {
	const auto parsed = parse_frame(R"({"v":1,"type":"usage-report","weekly":{"anything":true}})");
	LAPILLI_CHECK(parsed.frame.has_value());
	LAPILLI_CHECK_EQ(serialize_frame(*parsed.frame), std::string(R"({"v":1,"type":"usage-report"})"));
}

LAPILLI_TEST("結果の URL・使用量の形を確かめる") {
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"task-result","assignment_id":"a","outcome":"done","summary":"","result_url":"not a url"})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"task-result","assignment_id":"a","outcome":"done","summary":"","usage":{"input_tokens":1,"output_tokens":-1}})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"task-result","assignment_id":"a","outcome":"done","summary":"","usage":{"input_tokens":1,"output_tokens":1,"cost":3}})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"task-verdict","assignment_id":"a","verdict":"maybe","reason":""})")));
	LAPILLI_CHECK(!ok(Json::parse(R"({"v":1,"type":"task-claim","request_id":"q","capacity":33,"capabilities":{"runner_kind":"personal","providers":[],"projects":[],"contracts":[],"data_class_max":"public"}})")));
}

// ---- セッションの会話 (nexus-cc-intake.md 第 9 章、決定 83) ----

LAPILLI_TEST("会話: Cc から出すフレームは約束の形のまま") {
	LAPILLI_CHECK_EQ(serialize_frame(ChatWatchFrame{"cw-1", "run-1", "user-a", 100}),
		std::string(R"({"v":1,"type":"chat-watch","request_id":"cw-1","run_id":"run-1","user_id":"user-a","limit":100})"));
	LAPILLI_CHECK_EQ(serialize_frame(ChatUnwatchFrame{"run-1"}), std::string(R"({"v":1,"type":"chat-unwatch","run_id":"run-1"})"));
	LAPILLI_CHECK_EQ(serialize_frame(ChatSendFrame{"cs-1", "run-1", "user-a", "テストも足して", 1798765432000}),
		std::string(R"({"v":1,"type":"chat-send","request_id":"cs-1","run_id":"run-1","user_id":"user-a","text":"テストも足して","sent_at":1798765432000})"));
	LAPILLI_CHECK_EQ(serialize_frame(ChatReplyFrame{"cr-1", "run-1", "user-a", "q-1", {0, 2}, std::nullopt, 5}),
		std::string(R"({"v":1,"type":"chat-reply","request_id":"cr-1","run_id":"run-1","user_id":"user-a","prompt_id":"q-1","choices":[0,2],"text":null,"sent_at":5})"));
	LAPILLI_CHECK_EQ(serialize_frame(ChatControlFrame{"cc-1", "run-1", "user-a", "interrupt", 5}),
		std::string(R"({"v":1,"type":"chat-control","request_id":"cc-1","run_id":"run-1","user_id":"user-a","action":"interrupt","sent_at":5})"));
}

LAPILLI_TEST("会話: 約束の例を読める。v が無くても、知らない鍵があってもよい") {
	const auto parsed = parse_frame(R"({"type":"chat-snapshot","request_id":"cw-1","run_id":"run-1","state":"active","more":false,"truncated":true,"new_key":{"a":1},
		"messages":[{"id":"m-1","rev":1,"seq":42,"role":"tool","text":"x","created_at":1798765432000,"later":true,
			"tool":{"name":"Bash","ok":false,"summary":"ctest","error":"1 failed"},"prompt":{"id":"q-1","options":["はい"]}},
			{"id":"m-2","rev":0,"seq":43,"role":"question","text":"どちら","created_at":1,"prompt":{"id":"q-1","options":["はい","いいえ"],"multiple":false,"answered":false}}]})");
	LAPILLI_CHECK(parsed.frame.has_value());
	const auto& f = std::get<ChatSnapshotFrame>(*parsed.frame);
	LAPILLI_CHECK(f.truncated && !f.more && f.state == "active" && f.messages.size() == 2);
	//tool は tool だけ、prompt は question と permission だけ
	LAPILLI_CHECK(f.messages[0].tool && f.messages[0].tool->ok == false && !f.messages[0].prompt);
	LAPILLI_CHECK_EQ(lapilli::json::stringify(chat_message_json(f.messages[0])),
		std::string(R"({"id":"m-1","rev":1,"seq":42,"role":"tool","text":"x","created_at":1798765432000,"tool":{"name":"Bash","ok":false,"summary":"ctest","error":"1 failed"}})"));
	LAPILLI_CHECK(f.messages[1].prompt && f.messages[1].prompt->options.size() == 2);
	const auto closed = parse_frame(R"({"v":1,"type":"chat-closed","run_id":"run-1","reason":"ended"})");
	LAPILLI_CHECK_EQ(std::get<ChatClosedFrame>(*closed.frame).reason, std::string("ended"));
	const auto ack = parse_frame(R"({"type":"chat-ack","request_id":"cs-1","result":"rejected","reason":"busy"})");
	LAPILLI_CHECK_EQ(std::get<ChatAckFrame>(*ack.frame).reason.value_or("?"), std::string("busy"));
	LAPILLI_CHECK(parse_frame(R"({"v":2,"type":"chat-ack","request_id":"cs-1","result":"accepted"})").reason == ParseFailure::UnsupportedVersion);
}

LAPILLI_TEST("会話: 形の違う文は 1 件だけ除いて数え、誤りの文に本文を入れない") {
	const auto parsed = parse_frame(R"({"type":"chat-messages","run_id":"r","state":"dreaming","messages":[
		{"id":"ok","rev":0,"seq":1,"role":"assistant","text":"a","created_at":1},
		{"id":"no-seq","rev":0,"role":"assistant","text":"a","created_at":1},
		{"id":"","rev":0,"seq":1,"role":"assistant","text":"a","created_at":1},
		{"id":"minus","rev":-1,"seq":1,"role":"assistant","text":"a","created_at":1},
		{"id":"new-role","rev":0,"seq":2,"role":"narrator","text":"b","created_at":1}, 7]})");
	const auto& f = std::get<ChatMessagesFrame>(*parsed.frame);
	LAPILLI_CHECK_EQ(f.messages.size(), std::size_t{2});
	LAPILLI_CHECK_EQ(f.skipped, std::size_t{4});
	LAPILLI_CHECK_EQ(f.messages[1].role, std::string("system"));
	LAPILLI_CHECK(f.state == "unknown");
	Json many = Json::parse(R"({"type":"chat-messages","run_id":"r","messages":[]})");
	for (int i = 0; i < 201; ++i) many["messages"].push_back(Json{{"id", std::to_string(i)}, {"rev", 0}, {"seq", i}, {"role", "user"}, {"text", "ひみつの話"}, {"created_at", 1}});
	const auto refused = parse_frame(lapilli::json::stringify(many));
	LAPILLI_CHECK(!refused.frame && refused.reason == ParseFailure::InvalidFrame && refused.type == "chat-messages");
	LAPILLI_CHECK_EQ(refused.detail, std::string("messages: array size out of range"));
	LAPILLI_CHECK(!parse_frame(R"({"type":"chat-ack","request_id":"x","result":"ひみつの話"})").frame);
	//決まった語でない理由は流さない
	const auto closed = parse_frame(R"({"type":"chat-closed","run_id":"r","reason":"ひみつの話"})");
	LAPILLI_CHECK_EQ(std::get<ChatClosedFrame>(*closed.frame).reason, std::string("unknown"));
	//Cc から出す種類は、拠点からは受けない
	LAPILLI_CHECK(parse_frame(R"({"v":1,"type":"chat-send","text":"x"})").reason == ParseFailure::UnknownType);
}
