// Domain: nexus-intake
// 会話の中継のテスト (session_chat・session_chat_link) で使う道具: フレームと要求の作り方。
#pragma once
#include "federation/protocol.hpp"
#include "nexus/intake.hpp"
#include "nexus_inbound_support.hpp"

#include <string>
#include <utility>
#include <vector>

namespace concordia::test {

inline Json chat_message(const std::string& id, std::int64_t rev, std::int64_t seq, const std::string& text, const std::string& role = "assistant") {
	return Json{{"id", id}, {"rev", rev}, {"seq", seq}, {"role", role}, {"text", text}, {"created_at", 1'798'765'432'000 + seq}};
}
//messages は Json で受けない。{要素 1 つ} を、GCC は 1 要素の配列、MSVC はその要素そのものと読む
inline Json snapshot_frame(const std::string& run, const std::vector<Json>& messages, bool more = false, bool truncated = false) {
	return Json{{"type", "chat-snapshot"}, {"request_id", "cw"}, {"run_id", run}, {"state", "active"}, {"messages", Json(messages)}, {"more", more}, {"truncated", truncated}};
}
inline Json messages_frame(const std::string& run, const std::vector<Json>& messages, const std::string& state = "active") {
	return Json{{"type", "chat-messages"}, {"run_id", run}, {"state", state}, {"messages", Json(messages)}};
}
inline Json ack_frame(const std::string& id, const std::string& result, Json reason = nullptr) {
	return Json{{"type", "chat-ack"}, {"request_id", id}, {"result", result}, {"reason", std::move(reason)}};
}

inline nexus::ObservationReport observed(const std::vector<std::pair<std::string, std::string>>& runs) {
	nexus::ObservationReport report;
	report.complete = true;
	for (const auto& [run, state] : runs) {
		nexus::Observation o;
		o.provider = "claude";
		o.environment = "pc";
		o.native_session_id = run;
		o.observed_at = "2026-12-24T00:00:00Z";
		o.state = state;
		o.project_key = "Concordia";
		report.observations.push_back(std::move(o));
	}
	return report;
}

//同じオリジンの画面からの書き込み
inline lapilli::http::ServerRequest web_post(const std::string& target, const Json& body) {
	auto out = InboundSites::request("POST", target, body.dump());
	out.headers.emplace_back("host", "cc.example.test");
	out.headers.emplace_back("origin", "https://cc.example.test");
	out.headers.emplace_back("sec-fetch-site", "same-origin");
	out.headers.emplace_back("content-type", "application/json");
	return out;
}

} // namespace concordia::test
