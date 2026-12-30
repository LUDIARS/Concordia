// Domain: governance
// PR の一覧の入力の正規化 (TS 版 src/pr/normalize.ts の isOwnerRepo・prUrlFor の写し。normalizeRepoOrigin は
// shared/repo_origin.hpp にある)。
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::pr {

//owner/repo の形か (gh --repo に渡せる形。JS の /^[\w.-]+\/[\w.-]+$/ と同じく \w は ASCII の英数字と _)
bool is_owner_repo(std::string_view text);
//owner/repo と番号から GitHub の PR の URL (owner/repo でなければ nullopt)
std::optional<std::string> pr_url_for(std::string_view repo_origin, std::int64_t number);

} // namespace concordia::pr
