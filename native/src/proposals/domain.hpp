// Domain: governance
// 起動の提案 (launch_proposals) の決まりごと (TS 版 src/launch-proposals/{proposal-domain,commander-prompt}.ts。計画の決定 70、P9-8)。
// 入力の検査・工程・司令塔・実行先・状態の移り方と、司令塔への依頼文。提案は表の列の順の JSON で持つ (selected_stages は配列)。
#pragma once
#include "org/store.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace concordia::proposals {

using lapilli::json::Json;

inline constexpr std::string_view kProposalUnavailable = "launch_proposal_unavailable";
inline constexpr std::string_view kTicketUnavailable = "owner_ticket_unavailable";
inline constexpr std::string_view kLocalTarget = "hq-pc";
inline constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;

//断るときの status と本文。TS 版の error の種類ごとの応答と同じ
class ProposalError : public std::runtime_error {
public:
	ProposalError(int status, Json body) : std::runtime_error(body.value("message", body.value("error", std::string()))), status_(status), body_(std::move(body)) {}
	[[nodiscard]] int status() const noexcept { return status_; }
	[[nodiscard]] const Json& body() const noexcept { return body_; }

private:
	int status_;
	Json body_;
};

ProposalError invalid_input(const std::string& message);
ProposalError not_found();
ProposalError state_conflict(const std::string& state);

const std::vector<std::string>& kinds();
const std::vector<std::string>& states();
const std::vector<std::string>& stages();	//既定でもある
const std::vector<std::string>& commanders();
bool contains(const std::vector<std::string>& values, std::string_view value);

//以下は本文の生の値を受ける。無い鍵 (undefined) は nullptr。だめなら ProposalError (400)
std::vector<std::string> validate_stages(const Json* raw);
std::string validate_commander(const Json* raw);
std::string validate_target(const Json* raw);
std::optional<std::string> normalize_text(const char* name, const Json* raw, std::size_t max);
//site:<id> なら id
std::optional<std::string> site_of_target(std::string_view target);

//設定の値から有効期限の日数 (1〜90、だめなら 7)
std::int64_t expire_days(const std::optional<std::string>& raw);

struct Draft {
	std::string kind;
	std::string source_key;
	std::optional<std::string> project;
	std::string title;
	std::string body;
	std::optional<std::string> task_reference;
	std::optional<std::string> preferred_target;
	std::optional<std::string> origin_ref;
	std::optional<std::string> issuer;
};
//前後の空白を落とし、長さと制御文字を確かめる
Draft normalize_draft(Draft draft);

struct RunRequest {
	std::vector<std::string> stages;
	std::string commander;
	std::string target;
	std::optional<std::string> note;
	std::optional<std::string> request_id;
};
//{ stages?, commander, target?, note?, request_id? }
RunRequest normalize_run(const Json& body);

enum class RunTransition { launch, replay, conflict };
RunTransition run_transition(std::string_view state);

std::string commander_prompt(const std::vector<std::string>& stages, const Json& proposal);

//制御文字 (U+0000〜001F と 007F) を含むか
bool has_control_char(std::string_view text);

} // namespace concordia::proposals
