// Domain: execution-worker
// 同じ PC の Revisor を、登録も鍵も要らない読み取りの口で読む (Revisor の spec/interface/local-pr.md「同じ PC だけの口」)。
// ワーカーは管制が出すトークンで管制につなぎ、Cernere に登録しないので、サービス間の接続の資格を持たない。
// Thread-safety: thread-safe
#pragma once
#include "state_mirror/revisor_reporter.hpp"

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace concordia::worker {

using AskRevisor = decltype(state_mirror::RevisorReporter::Ports::revisor);

//同じ PC の、道の付かない http の URL だけ。ほかは nullopt
std::optional<std::string> parse_revisor_url(std::string_view url);
//base は parse_revisor_url の物。stopping が真になると、待っている読み取りもすぐ終わる
AskRevisor revisor_reader(std::string base, std::shared_ptr<const std::atomic<bool>> stopping);

} // namespace concordia::worker
