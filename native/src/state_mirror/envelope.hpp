// Domain: state-mirror
// 本社の子 (concordia-worker) から管制へ送る状態の封筒 (spec/feature/state-mirror.md 第 3 章)。
// 形が違えば、場所を付けた英語の 1 行を返す。知らない欄は断る。中身の項目は、種類ごとに決めた物だけを通す。
// Thread-safety: 値と純関数だけ。
#pragma once
#include "nexus/report_body.hpp"

#include <lapilli/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::state_mirror {

using lapilli::json::Json;

inline constexpr std::size_t kMaxItems = 200;	//1 つの封筒の件数
inline constexpr std::size_t kMaxEnvelope = std::size_t{256} * 1024;	//子と管制の間の、本文 1 つの上限と同じ
inline constexpr const char* kRevisorSource = "revisor";
inline constexpr const char* kWorkerSource = "worker";	//子が自分について言う: 様子と、同じ PC の Nexus が申告した能力

enum class EnvelopeKind { Snapshot, Change, Confirmed };

struct Item {
	std::string subject;	//種類と ID ("local-pr/<ID>"・"worker/<名前>"・"capability/<番号>")
	std::optional<std::string> subject_version;	//PR なら審査した head
	std::string revision;	//正本の側の版。文字の順が新しさの順
	bool removed = false;
	Json body;	//removed なら null
};

struct Envelope {
	std::string environment_id;
	std::string worker_id;
	std::int64_t generation = 0;
	std::string source;
	std::string epoch;
	std::int64_t sequence = 0;
	EnvelopeKind kind = EnvelopeKind::Confirmed;
	std::int64_t observed_at = 0;	//子が正本から答えを受けた時刻
	std::vector<Item> items;
	std::int64_t part = 0;	//snapshot だけ。1 から
	bool last = false;
	std::int64_t unreadable = 0;	//正本にはあるが、決めた形にできず送れなかった件数
};

nexus::Parsed<Envelope> parse_envelope(std::string_view text);
//1 件が受けられる形でない理由。受けられるなら空。子が送る前に見る
std::string item_error(const Json& item, std::string_view source = kRevisorSource);

} // namespace concordia::state_mirror
