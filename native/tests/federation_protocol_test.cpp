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
