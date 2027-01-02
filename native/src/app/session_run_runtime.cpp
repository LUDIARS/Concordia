// Domain: runtime-orchestration
#include "app/session_run_runtime.hpp"

#include <lapilli/crypto.hpp>
#include <lapilli/fs.hpp>

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace concordia::app {

namespace {

constexpr std::chrono::milliseconds kSweepEvery{30'000};
constexpr const char* kSecretEnv = "CONCORDIA_SESSION_RUN_SECRET";
constexpr const char* kEpochEnv = "CONCORDIA_SESSION_RUN_EPOCH_PATH";

//file が folder の中 (下のフォルダも含む) にあるか。リンクと .. は解いて比べる
bool inside(const std::filesystem::path& file, const std::filesystem::path& folder) {
	return std::mismatch(folder.begin(), folder.end(), file.begin(), file.end()).first == folder.end();
}

} // namespace

std::optional<SessionRunConfig> read_session_run_config(const config::Env& env, const std::function<std::optional<std::string>(std::string_view)>& take_secret,
	const std::optional<std::string>& db_path) {
	const auto flag = env.get("CONCORDIA_SESSION_RUNS");
	auto secret = take_secret(kSecretEnv);	//切でも環境に残さない
	if (!flag || *flag == "0") return std::nullopt;
	//auto は既定有効化の形: 前提 (DB・32 バイト以上の秘密・世代の控え) が全部そろったときだけ開き、
	//欠ければ起動を止めずに閉じたままにする。1 は明示の有効化で、欠ければ起動しない (今までどおり)
	const bool automatic = *flag == "auto";
	if (!automatic && *flag != "1") throw std::invalid_argument("CONCORDIA_SESSION_RUNS must be 1, 0 or auto");
	const auto epoch = env.get(kEpochEnv);
	if (!db_path || !secret || secret->size() < 32 || !epoch) {
		if (automatic) return std::nullopt;
		throw std::runtime_error("CONCORDIA_SESSION_RUNS=1 needs CONCORDIA_DB_PATH, CONCORDIA_SESSION_RUN_SECRET and CONCORDIA_SESSION_RUN_EPOCH_PATH");
	}
	SessionRunConfig out{.secret = std::move(*secret), .epoch_file = lapilli::fs::from_utf8(*epoch)};
	if (!out.epoch_file.is_absolute()) {
		if (automatic) return std::nullopt;
		throw std::runtime_error("CONCORDIA_SESSION_RUN_EPOCH_PATH must be an absolute path");
	}
	//DB と一緒に戻されると、戻されたことに気づけない
	const auto database = std::filesystem::weakly_canonical(std::filesystem::absolute(lapilli::fs::from_utf8(*db_path)));
	if (inside(std::filesystem::weakly_canonical(out.epoch_file), database.parent_path())) {
		if (automatic) return std::nullopt;	//DB と一緒に戻される場所では、既定では開かない
		throw std::runtime_error("CONCORDIA_SESSION_RUN_EPOCH_PATH must not be in the folder of CONCORDIA_DB_PATH");
	}
	return out;
}

SessionRunRuntime::SessionRunRuntime(lapilli::sqlite::Database db, SessionRunConfig config, org::Clock clock, std::function<void(const std::string&)> log)
	: log_(std::move(log)), ledger_(std::move(db), {std::move(clock), lapilli::crypto::random_bytes, std::move(config.secret), std::move(config.epoch_file)}),
	  sweeper_("session run sweep", kSweepEvery, [this] { ledger_.sweep(); }, log_, true) {}

void SessionRunRuntime::connect(http::RouteDeps& deps) {
	deps.session_runs = {&ledger_, deps.nexus.sites, {}, log_};
	const auto status = ledger_.status();
	log_("session runs on (epoch " + status.epoch + (status.halted ? "; halted: the ledger was restored and waits for a person" : "") + "; Cc starts no cloud session by itself" +
		(deps.nexus.sites ? "" : "; the launcher needs CONCORDIA_FEDERATION_LISTEN=1") + ")");
}

} // namespace concordia::app
