// Domain: ana-engine
// 運営の口の答え: 応答の本文か、断る理由。HTTP の形にするのは routes だけ。
#pragma once
#include "ana/contract/primitives.hpp"

#include <algorithm>
#include <expected>
#include <string>
#include <utility>
#include <vector>

namespace concordia::ana::surface {

struct Refusal {
	int status = 500;
	std::string error;
	std::string message;
	std::vector<ContractError> problems;	//ワークフローのどこが合わないか。画面がその段に出す
};
template <class T>
using Allowed = std::expected<T, Refusal>;
using Outcome = Allowed<Json>;

//エンジンと契約の名前は - で区切る。Cc の応答の error は _ に揃える
inline std::unexpected<Refusal> refuse(int status, std::string error, std::string message, std::vector<ContractError> problems = {}) {
	std::ranges::replace(error, '-', '_');
	return std::unexpected(Refusal{status, std::move(error), std::move(message), std::move(problems)});
}
inline std::unexpected<Refusal> invalid(const ContractError& error) { return refuse(422, "invalid_input", error.text()); }

} // namespace concordia::ana::surface
