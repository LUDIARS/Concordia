// POST /v1/github/webhook — GitHub からの知らせの受け口 (TS 版 src/api/github.ts の webhook、計画の決定 67)。
// 署名 (X-Hub-Signature-256) だけで認める。リポジトリごとの secret で通った pull_request を渡す先へ渡し、ほかの知らせは
// ignored を付けて 200 を返す。Issue から作業を始める流れ (決定 36 の C9) はここには無い。
// GitHub の再送は捨てない。渡す先が同じ PR の同じ head を 1 度だけ積む。
// Thread-safety: thread-safe
#pragma once
#include "config/env.hpp"
#include "settings/config_tables.hpp"

#include <lapilli/http/server.hpp>
#include <lapilli/json.hpp>

#include <functional>
#include <optional>
#include <string>

namespace concordia::http {

struct GithubWebhookDeps {
	settings::ConfigTables* tables = nullptr;	//secret の置き場
	const config::Env* env = nullptr;
	//無ければこの受け口は無い
	std::function<void(const std::string& repo, const lapilli::Json& payload)> on_pull_request;
	std::function<void(const std::string&)> log;
};

bool is_github_webhook(const lapilli::http::ServerRequest& request);
std::optional<lapilli::http::ServerResponse> handle_github_webhook(const GithubWebhookDeps& deps, const lapilli::http::ServerRequest& request);

} // namespace concordia::http
