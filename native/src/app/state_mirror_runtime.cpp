// Domain: state-mirror
// @spec 子から受けた状態の写し
#include "app/state_mirror_runtime.hpp"

#include <lapilli/fs.hpp>

#include <stdexcept>

namespace concordia::app {

namespace {

constexpr std::int64_t kGeneration = 1;	//子の身元は接続の鍵で決まる。古い鍵の子は、ここまで来ない

lapilli::sqlite::OpenOptions options() {
	lapilli::sqlite::OpenOptions out;
	out.create = true;
	return out;
}

} // namespace

std::unique_ptr<StateMirrorRuntime> StateMirrorRuntime::open(const config::Env& env, const std::function<std::int64_t()>& now_ms) {
	const auto path = env.get("CONCORDIA_STATE_MIRROR_DB_PATH").value_or("");
	if (path.empty()) return nullptr;
	if (!lapilli::fs::from_utf8(path).is_absolute()) throw std::runtime_error("CONCORDIA_STATE_MIRROR_DB_PATH must be an absolute path");
	if (path == env.get("CONCORDIA_DB_PATH").value_or("")) throw std::runtime_error("CONCORDIA_STATE_MIRROR_DB_PATH must not be CONCORDIA_DB_PATH");
	return std::make_unique<StateMirrorRuntime>(path, now_ms);
}

StateMirrorRuntime::StateMirrorRuntime(const std::string& path, const std::function<std::int64_t()>& now_ms) : mirror_(lapilli::sqlite::Database::open(path, options()), now_ms) {}

session_runs::CallAnswer StateMirrorRuntime::take(const std::string& worker, const std::string& body) {
	return {200, mirror_.receive({worker, worker, kGeneration}, body)};
}

} // namespace concordia::app
