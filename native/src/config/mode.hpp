// Domain: configuration
// 動作モード (solo / org) の判定。spec/plan/2026-12-14-operating-modes.md §3 の不変条件を守る。
//   CC-MODE-INV-01 CONCORDIA_MODE は既定値なし。solo / org 以外は起動を拒む
//   CC-MODE-INV-02 CONCORDIA_GEN5_MODE があるなら CONCORDIA_MODE と同じ値であること
//   CC-MODE-INV-03 solo では組織の機能の env を拒む
//   CC-MODE-INV-04 solo では持ち主 (CONCORDIA_OWNER_CR_USER_ID) が要る
#pragma once
#include "config/env.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace concordia::config {

enum class Mode { solo, org };

const char* mode_name(Mode mode) noexcept;

struct ModeDecision {
	Mode mode = Mode::solo;
	//solo のときだけ値が入る
	std::optional<std::string> owner_cernere_user_id;
};

enum class ModeErrorCode { mode_missing, mode_invalid, gen5_mode_mismatch, solo_org_env, solo_owner_missing };

const char* mode_error_code_name(ModeErrorCode code) noexcept;

class ModeError : public std::runtime_error {
public:
	ModeError(ModeErrorCode code, const std::string& what) : std::runtime_error(what), code_(code) {}
	[[nodiscard]] ModeErrorCode code() const noexcept { return code_; }
private:
	ModeErrorCode code_;
};

//solo で拒む env の前置き
const std::vector<std::string>& org_only_env_prefixes();

//env から動作モードを決める。守れないときは ModeError
ModeDecision resolve_mode(const Env& env);

} // namespace concordia::config
