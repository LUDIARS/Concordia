// Domain: session-runs
// 台帳の世代と、DB の外の控え (spec/feature/session-runs.md 第 6 章)。DB だけを前の控えに戻すと、ここの番号と合わなくなる。
// Thread-safety: 呼ぶ側 (Ledger) が DB の書き込みの取引の中で呼ぶ。別々の取引が同時に書くことは無い
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace concordia::session_runs {

struct LedgerMark {
	std::int64_t counter = 0;	//世代の通し番号
	std::string epoch;	//"e<通し番号>-<16 進 16 桁>"。同じかどうかだけを見る
	std::int64_t sequence = 0;	//起動を左右する書き込みの通し番号
	bool operator==(const LedgerMark&) const = default;
};

//前の通し番号より大きい、新しい世代
LedgerMark next_epoch(std::int64_t after, const std::string& random_hex);

class EpochFile {
public:
	//path は絶対パス。違えば std::invalid_argument
	explicit EpochFile(std::filesystem::path path);
	//無ければ nullopt。読めない・形が違うときは std::runtime_error (無いことにすると、戻された DB を見逃す)
	[[nodiscard]] std::optional<LedgerMark> read() const;
	//全部書けたときだけ置き換える。書けなければ throw
	void write(const LedgerMark& mark) const;

private:
	std::filesystem::path path_;
};

} // namespace concordia::session_runs
