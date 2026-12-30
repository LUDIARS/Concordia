// Domain: parttimer-review-scheduling
// 定時ジョブの材料の読み取り (TS 版 src/scheduler/agent-job-sources/*.ts の写し)。読むだけで、書くのはメールの取り込みの 1 回だけ。
//   git は決まった引数だけで、シェルを通さず、10 秒まで。コード・本文・メールの中身は読んでも渡さない
// Thread-safety: 純関数と、呼んだ糸で動く読み取りだけ
#pragma once
#include "cron/jobs.hpp"
#include "org/store.hpp"

#include <lapilli/http/client.hpp>

namespace concordia::cron {

using GitRead = std::function<std::optional<std::string>(const std::string& repo_path, const std::vector<std::string>& args)>;
std::optional<std::string> git_read(const std::string& repo_path, const std::vector<std::string>& args);

struct MapRepo {
	std::string name;
	std::optional<std::string> code;
	bool daily_review = false;
};
std::vector<MapRepo> parse_service_map(const Json& raw);	//形が違えば投げる
std::vector<MapRepo> read_service_map(const std::string& root);
std::vector<Json> parse_articles(const Json& raw);
std::vector<Json> read_articles(const std::string& root);
Json parse_numstat(const std::string& text);
std::vector<Json> read_review_targets(const std::string& root, const std::vector<MapRepo>& repos, const GitRead& git);
std::optional<std::string> github_url(const std::string& origin, const std::string& org);	//org の github.com のリポだけ
std::optional<Json> parse_declarations(const std::string& manifest, const std::string& text);
std::vector<Json> read_dependency_repos(const std::string& root, const std::vector<MapRepo>& repos, const std::string& org, const GitRead& git);

//前日の失敗・停滞の件数。元の行や自由な文は出さない
Json kaizen_facts(org::Tx& tx, const KaizenDay& day);

//Quaestor のメールの取り込み。port は 1 回だけ聞く。失敗は投げず、状態にして返す
using MailFetch = std::function<lapilli::http::ClientResponse(const lapilli::http::ClientRequest&)>;
Json sweep_mail(const std::function<std::optional<int>()>& port, const MailFetch& fetch);
Json project_mail_sweep(const Json& payload);	//形が違えば null
Json project_mail_crawler(const Json& payload);

} // namespace concordia::cron
