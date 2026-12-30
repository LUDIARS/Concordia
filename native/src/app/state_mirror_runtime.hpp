// Domain: state-mirror
// 管制の側の組み立て: 子から来た状態の封筒を、写しの DB に置く (spec/feature/state-mirror.md)。既定は切。
//   CONCORDIA_STATE_MIRROR_DB_PATH   写しの DB の絶対パス。書いた時だけ受ける。写しは作り直せるので、本体の DB とは分ける
#pragma once
#include "config/env.hpp"
#include "session_runs/answers.hpp"
#include "state_mirror/mirror.hpp"

#include <functional>
#include <memory>
#include <string>

namespace concordia::app {

//Thread-safety: thread-safe
class StateMirrorRuntime {
public:
	//書いていなければ nullptr。形が違う・開けないなら throw
	static std::unique_ptr<StateMirrorRuntime> open(const config::Env& env, const std::function<std::int64_t()>& now_ms);
	StateMirrorRuntime(const std::string& path, const std::function<std::int64_t()>& now_ms);

	//worker は、接続で確かめた子の名前
	session_runs::CallAnswer take(const std::string& worker, const std::string& body);
	state_mirror::Mirror& mirror() { return mirror_; }

private:
	state_mirror::Mirror mirror_;
};

} // namespace concordia::app
