// Domain: nexus-intake
// Nexus の設定ファイルが許している事の一覧 (計画の決定 90、spec/feature/nexus-cc-settings.md)。1 つずつの許しと、比べ方と、人に見せる文。
//   - 送られるのは、今の設定が許している事の全部。Cc が前に認めた分との差を自分で出す
//   - 人に見せる文は Cc が書く。値は省かず、見えない文字は番号にして出す (見た物と認めた物を食い違わせない)
// Thread-safety: 状態を持たない関数だけ。
#pragma once
#include "nexus/report_body.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::nexus {

struct Grant {
	std::string key;	//auto_loop.enabled など。決まった 11 個だけ
	lapilli::json::Json value;	//欄の順をそろえた値

	[[nodiscard]] lapilli::json::Json to_json() const { return {{"key", key}, {"value", value}}; }
};
//中身の文字列 → 許し。同じ許しは 1 つ
using Grants = std::map<std::string, Grant>;

//POST /v1/nexus/settings の本文
Parsed<Grants> parse_settings_report(std::string_view text);
//DB に残した一覧。読めなければ空 (何も認められていない側)
Grants stored_grants(std::string_view text);
lapilli::json::Json grants_json(const Grants& grants);

//締める: 届いた一覧に無い物を、認めた分から外す。モデルだけは、足す物が混ざっているうちは前の物を残す
Grants tightened(const Grants& approved, const Grants& received);
//緩める: 届いた一覧のうち、人が認めないと効かない物
Grants loosening(const Grants& approved, const Grants& received);
//認めると、前の分から消える物 (丸ごと入れ替わるモデル)
Grants replaced_models(const Grants& approved, const Grants& received);

inline constexpr std::string_view kLoopEnabled = "auto_loop.enabled";
bool allows(const Grants& grants, std::string_view key);	//true の値を持つ許しがあるか

//人に見せる 1 行ずつの文。大事な順
std::vector<std::string> describe(const Grants& grants);

} // namespace concordia::nexus
