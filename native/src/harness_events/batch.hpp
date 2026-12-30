// Domain: execution-worker
// 開発ツールの判定の記録 (harness.event) を運ぶ 1 束の形 (spec/feature/execution-worker.md 第 6 章)。
// 判定した側 (同じ PC の Nexus) が控えを持ち、管制が受けたと答えた番号の後ろを送り直す。ワーカーは控えず、形を確かめて取り次ぐ。
// 知らない欄・知らない語・鍵の形をした文は断る。生のコマンド・引数・パス・例外の文には欄が無い。
// Thread-safety: 純関数だけ
#pragma once
#include "nexus/report_body.hpp"

#include <lapilli/json.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace concordia::harness_events {

using lapilli::json::Json;

inline constexpr std::size_t kMaxBatch = std::size_t{256} * 1024;
inline constexpr std::size_t kMaxEvents = 500;

//束の 3 種類:
//  events  判定の記録。1 つの試行の、続いた番号の分だけを 1 束に入れる
//  gap     送れなくなった番号の範囲と、決まった理由の語
//  close   試行の最後の番号
struct Batch {
	std::string kind;
	std::string worker_id;
	Json body;	//確かめた後の本文
};
nexus::Parsed<Batch> parse_batch(std::string_view text);

} // namespace concordia::harness_events
