// Domain: github-issue-workflow
// GitHub の Issue と PR に出す文、ランナーへ渡す依頼の文、保存する本文の形 (TS 版 src/github/text.ts と dispatch.ts の本文の置き方、
// src/delegation/parttimer-prompts.ts の GITHUB_ISSUE_FIX_PROMPT)。
// GitHub に出す自由な文は、資格情報・手元のパス・内部の宛先を必ず伏せる。
// Thread-safety: thread-safe
#pragma once
#include "github_issues/domain.hpp"

#include <string>

namespace concordia::github_issues {

std::string public_text(const std::string& value);

std::string awaiting_approval_comment(const Run& run);
std::string approval_rejected_comment(const std::string& reason);
std::string accepted_comment(const Run& run);
std::string published_comment(const std::string& pr_url, const std::string& summary);
std::string skipped_comment(const std::string& reason);
std::string failed_comment(const std::string& reason);

std::string pull_request_title(const Run& run);
std::string pull_request_body(const Run& run, const std::string& summary, const std::string& review_note);

//Issue の本文を置くファイルの中身と、そこから本文だけを戻す口 (承認した本文をそのまま使うため)
std::string stored_body_file(const Run& run, const std::string& body);
std::string body_of_file(const std::string& content);

//台帳に積む依頼。題名と本文は、使い捨ての番号で囲んだ資料として入れる
std::string fix_brief(const Run& run, const std::string& body, const std::string& nonce);

} // namespace concordia::github_issues
