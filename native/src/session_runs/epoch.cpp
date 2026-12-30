// Domain: session-runs
// @spec クラウドのセッションで 1 回だけ動かす台帳 (C++ 版) / 6. 台帳の世代
#include "session_runs/epoch.hpp"

#include "nexus/report_body.hpp"

#include <lapilli/fs.hpp>

#include <limits>
#include <stdexcept>
#include <utility>

namespace concordia::session_runs {

namespace {

constexpr std::size_t kMaxFile = 1024;

} // namespace

LedgerMark next_epoch(std::int64_t after, const std::string& random_hex) { return {after + 1, "e" + std::to_string(after + 1) + "-" + random_hex, 1}; }

EpochFile::EpochFile(std::filesystem::path path) : path_(std::move(path)) {
	if (!path_.is_absolute()) throw std::invalid_argument("the session run epoch file must be an absolute path");
}

std::optional<LedgerMark> EpochFile::read() const {
	const auto file = lapilli::fs::read_file(path_, kMaxFile);
	if (file.status == lapilli::fs::ReadStatus::missing) return std::nullopt;
	if (file.status != lapilli::fs::ReadStatus::ok) throw std::runtime_error("the session run epoch file cannot be read: " + file.error);
	namespace body = nexus::body;
	try {
		const auto root = body::parse(file.bytes, kMaxFile);
		body::strict(root, "file", {"schemaVersion", "counter", "epoch", "sequence"});
		body::schema_version(root, "file");
		constexpr auto kMax = std::numeric_limits<std::int64_t>::max() - 1;
		return LedgerMark{body::count(root, "file", "counter", kMax), body::token(root, "file", "epoch", 64), body::count(root, "file", "sequence", kMax)};
	} catch (const body::Invalid& invalid) {
		throw std::runtime_error("the session run epoch file is damaged: " + invalid.message);
	}
}

void EpochFile::write(const LedgerMark& mark) const {
	const lapilli::json::Json root{{"schemaVersion", 1}, {"counter", mark.counter}, {"epoch", mark.epoch}, {"sequence", mark.sequence}};
	lapilli::fs::write_file_atomic(path_, lapilli::json::stringify(root) + "\n");
}

} // namespace concordia::session_runs
