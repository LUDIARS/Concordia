// Domain: gen5-flow
// Gen5 の送り手が呼ぶ Conflux の潮流と提案口 (TS 版 src/gen5-flow/adapters/conflux-client.ts と
// src/conflux/config.ts の hook の読み取りの写し、CC-GEN5-DRIVE-05)。
//   - 潮流一覧: GET /api/projects/:code/tides
//   - 潮流を開く: POST /api/projects/:code/tides {slug, title, concept} (409 duplicate_tide は既にあるので ok)
//   - 提案: POST /api/hooks/proposals (201 新規 / 200 再送 / 409 variant_capacity_reached / 409 tide_closed)
//   - 潮流を閉じる: POST /api/projects/:code/tides/:slug/close {reason, origin, closedBy} (冪等)
// 宛先: CONFLUX_URL と CONFLUX_HOOK_TOKEN が揃えばそれ。組織モード (org) でトークンが無ければ起動を止める。
// ソロモード (solo) でトークンが無ければ個人運用: CONFLUX_URL (無ければ http://127.0.0.1:4350) へトークン無しで送る
// (loopback の http に限る)。応答の本文・トークンはログと理由に出さない (理由は Conflux の error code まで)。
// C++ 版でこれを呼ぶのは提案のジョブ (Calliope、LLM) で、それは写していない (計画の決定 21)。
// 起動時の宛先の確かめと、口そのもの (テストで確かめる) だけがある。
#pragma once
#include <lapilli/http/client.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace concordia::gen5 {

inline constexpr const char* kPersonalConfluxBase = "http://127.0.0.1:4350";

struct ConfluxHook {
	std::string base;
	std::string token;
};

struct ConfluxTarget {
	std::string base;
	std::optional<std::string> token;	//nullopt は個人運用 (トークン無し)
};

using RawEnv = std::function<std::optional<std::string>(const char* name)>;

//TS 版 readConfluxConfig(env).hook。CONFLUX_URL の形が違えば std::invalid_argument("Invalid CONFLUX_URL")
std::optional<ConfluxHook> read_conflux_hook(const RawEnv& env);
//TS 版 parseGen5Mode (CONCORDIA_GEN5_MODE、既定 org)。"solo" / "org"
std::string parse_gen5_mode(const std::optional<std::string>& value);
//TS 版 gen5ConfluxTarget。宛先が決まらなければ std::invalid_argument (TS 版と同じ文)
ConfluxTarget gen5_conflux_target(const RawEnv& env, const std::optional<ConfluxHook>& hook, const std::string& mode);

struct TideView {
	std::string slug;
	std::optional<std::string> title;
	std::optional<std::string> state;
};

//潮流一覧の応答 (配列か {tides|items: [...]}) を Cc の形へ。slug の無い行は捨てる。形が違えば "Invalid Conflux tide list"
std::vector<TideView> parse_conflux_tides(const lapilli::Json& body);

struct ProposeResult {
	std::string kind;	//created / resent / capacity_reached / tide_closed / rejected
	std::optional<std::string> message;
};
//提案口の応答 → 結果。5xx は "Conflux returned HTTP <status>" を投げる
ProposeResult propose_result(int status, const lapilli::Json& body);

struct ConfluxWriteResult {
	bool ok = false;
	std::optional<std::string> message;
};

struct ProposeInput {
	std::string proposal_id;
	std::string project_code;
	std::string title;
	std::string summary;
	std::vector<std::string> evidence;
	std::string target_tide;
};

struct OpenTideInput {
	std::string slug;
	std::string title;
	std::string concept_text;	//JSON の concept (C++20 では concept が予約語)
};

using ConfluxFetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;

class HttpConflux {
public:
	explicit HttpConflux(ConfluxTarget target, ConfluxFetch fetch = {});

	std::vector<TideView> tides(const std::string& conflux_project) const;
	ConfluxWriteResult open_tide(const std::string& conflux_project, const OpenTideInput& input) const;
	ProposeResult propose(const ProposeInput& input) const;
	ConfluxWriteResult close_tide(const std::string& conflux_project, const std::string& slug, const std::string& reason) const;

private:
	struct Answer {
		int status = 0;
		lapilli::Json body;
	};
	Answer send(const std::string& method, const std::string& path, const std::optional<lapilli::Json>& payload) const;

	ConfluxTarget target_;
	ConfluxFetch fetch_;
};

} // namespace concordia::gen5
