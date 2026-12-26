// Domain: revisor-credentials
// Revisor の連携の設定の状態と解決 (TS 版 revisor-config.ts の写し)。説明は revisor_config.hpp。
#include "pr/revisor_config.hpp"

#include <lapilli/text.hpp>

namespace concordia::pr {

RevisorTokenResolution resolve_revisor_workflow_token(const std::optional<std::string>& stored, const shared::SecretBox* box) {
	RevisorTokenResolution out;
	if (!stored || stored->empty()) return out;
	if (!shared::is_encrypted(*stored)) {
		out.token = lapilli::text::js_trim(*stored);
		return out;
	}
	if (!box) {
		out.key_unavailable = true;
		return out;
	}
	if (const auto plain = box->decrypt(*stored)) out.token = lapilli::text::js_trim(*plain);
	return out;
}

lapilli::Json revisor_config_status_json(const RevisorTokenResolution& resolution) {
	lapilli::Json out = lapilli::Json::object();
	const bool set = !resolution.token.empty();
	out["workflow_token_set"] = set;
	out["source"] = set ? "db" : "none";
	return out;
}

} // namespace concordia::pr
