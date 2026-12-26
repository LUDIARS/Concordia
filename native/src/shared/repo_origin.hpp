// Domain: persistence
// リポジトリの origin を owner/repo に寄せる (TS 版 src/pr/normalize.ts normalizeRepoOrigin の写し)。
#pragma once
#include <string>
#include <string_view>

namespace concordia::shared {

//git@host:owner/repo(.git) と https://host/owner/repo(.git)(/) は owner/repo に。それ以外は前後の空白を落としたまま
std::string normalize_repo_origin(std::string_view raw);

} // namespace concordia::shared
