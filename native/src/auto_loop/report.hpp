// Domain: auto-loop
// 各自の Nexus がオートループについて送る本文の読み取り (計画の決定 87、spec/feature/auto-loop-cc.md)。
//   状況    POST /v1/nexus/loop            スイッチ・止まっている理由・対象・件数・枠・いま持っている作業
//   取る    POST /v1/nexus/loop/claims     作業を始める前の届け出
//   結果    POST /v1/nexus/loop/results    届け出た作業の終わり方
// 作業の題・本文・会話・フォルダの場所の欄は無い (送ると報告ごと断る)。
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "nexus/report_body.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::auto_loop {

//Nexus が写している「人の権限が要る言葉」の版。これより古い版で点検した作業は受けない
inline constexpr std::int64_t kCheckRulesVersion = 1;

struct LoopCounts {
	std::int64_t waiting = 0;
	std::int64_t processing = 0;
	std::int64_t human_reply = 0;
	std::int64_t implemented_review = 0;
	std::int64_t failed = 0;
	std::int64_t timed_out = 0;

	[[nodiscard]] lapilli::json::Json to_json() const;
};

struct ScopeLine {
	std::string name;	//プロジェクトのコードか、カテゴリのラベル
	bool enabled = false;
	LoopCounts counts;
};

struct LoopReport {
	bool switched_on = false;
	bool running = false;
	bool stampede = false;
	std::string scope;	//all-enabled / owner-personal-only
	std::vector<std::string> stop_reasons;	//決まった語
	std::vector<ScopeLine> projects;
	std::vector<ScopeLine> categories;
	LoopCounts totals;
	std::int64_t slots_used = 0;
	std::int64_t slots_limit = 0;
	std::string tasks_state;	//loading / ready / stale
	std::vector<std::string> claims;	//いま持っている作業の届け出 ID の全部
};
nexus::Parsed<LoopReport> parse_loop_report(std::string_view text);

struct ClaimRequest {
	std::string claim_id;
	std::string reference;	//Actio の参照
	std::string project;	//プロジェクトのコード
	std::string task_version;	//題・本文・優先度の要約値
	std::optional<std::string> card_id;	//人が承認したときの Nexus のカードの ID。無ければ「人の権限は要らない」と点検した作業
};
nexus::Parsed<ClaimRequest> parse_claim(std::string_view text);

enum class Outcome { Completed, AlreadyDone, Failed, TimedOut, Returned };
std::string_view name_of(Outcome value);

struct ClaimResult {
	std::string claim_id;
	Outcome outcome = Outcome::Completed;
};
nexus::Parsed<std::vector<ClaimResult>> parse_results(std::string_view text);

} // namespace concordia::auto_loop
